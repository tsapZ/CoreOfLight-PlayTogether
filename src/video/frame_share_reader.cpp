#include "video/frame_share_reader.h"

#include <d3d11_4.h>
#include <windows.h>
#include <wrl/client.h>

#include <atomic>
#include <mutex>
#include <thread>

using Microsoft::WRL::ComPtr;

namespace coop::video {

namespace {

constexpr uint32_t kMagic = 0x52584653;  // "RXFS"
constexpr uint32_t kVersion = 1;
constexpr uint32_t kPlaces = 3;  // programs at once, each with its own block and textures
constexpr uint32_t kSlots = 3;
constexpr uint32_t kNoSlot = UINT32_MAX;

// Same layout as the SDK's FrameShareBlock (rex/ui/d3d12/d3d12_frame_share.h); keep the two the same.
struct Block {
  // Written here.
  uint32_t magic;
  uint32_t version;
  uint64_t heartbeat_ms;
  uint32_t reader_slot;
  uint32_t interval_us;
  // Written by the game, `sequence` odd while it does.
  uint32_t sequence;
  uint32_t generation;
  uint32_t width;
  uint32_t height;
  uint32_t dxgi_format;
  uint32_t slot;
  uint64_t frame;
  int64_t time_qpc;
  uint64_t fence_handle;
  uint64_t texture_handles[kSlots];
};
static_assert(sizeof(Block) == 96);

struct Handle {
  HANDLE value = nullptr;
  ~Handle() { Close(); }
  void Close() {
    if (value) CloseHandle(value);
    value = nullptr;
  }
};

}  // namespace

struct FrameShareReader::Impl {
  Handle process, mapping, frame_event, done_event;
  Handle places[kPlaces];    // the mutexes: whoever has one reads at that place
  std::wstring names[kPlaces];  // the blocks'; the event and the mutex have it with an ending
  uint32_t interval_us = 0;  // between two pictures, at least
  Block* block = nullptr;
  ComPtr<ID3D11Device5> device;
  ComPtr<ID3D11DeviceContext4> context;
  ComPtr<ID3D11Fence> game_fence;  // the game's copies
  ComPtr<ID3D11Fence> own_fence;   // our copies
  uint64_t own_value = 0;
  ComPtr<ID3D11Texture2D> textures[kSlots];
  uint32_t generation = 0;   // of the textures above; the game's first one is 1
  bool unusable = false;     // the game's pictures can't be opened here: another graphics card
  Handler handler;
  std::thread thread;
  std::atomic<bool> stop{false};
  mutable std::mutex mutex;
  std::string problem;

  ~Impl() {
    stop = true;
    if (thread.joinable()) thread.join();
  }

  // On the reader's thread, which owns the place: the block the game looks for, once a second.
  bool MakeBlock(const std::wstring& name) {
    // The event first: the game wants both.
    frame_event.value = CreateEventW(nullptr, FALSE, FALSE, (name + L".frame").c_str());
    mapping.value = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Block), name.c_str());
    if (!frame_event.value || !mapping.value) return false;
    block = static_cast<Block*>(MapViewOfFile(mapping.value, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Block)));
    if (!block) return false;
    // The game may still hold the block of an earlier run of this add-on: its part is valid then and stays.
    HoldSlot(kNoSlot);
    Heartbeat();
    block->interval_us = interval_us;
    block->version = kVersion;
    InterlockedExchange(reinterpret_cast<volatile LONG*>(&block->magic), LONG(kMagic));
    return true;
  }

  // Without a fresh heartbeat the game stops copying within two seconds.
  void DropBlock() {
    if (block) {
      HoldSlot(kNoSlot);
      UnmapViewOfFile(block);
    }
    block = nullptr;
    mapping.Close();
    frame_event.Close();
  }

  void Heartbeat() { InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&block->heartbeat_ms), LONG64(GetTickCount64())); }

  // InterlockedExchange is a full barrier: the game sees the slot before this side looks at the newest picture again.
  void HoldSlot(uint32_t slot) { InterlockedExchange(reinterpret_cast<volatile LONG*>(&block->reader_slot), LONG(slot)); }

  // A copy of the game's part taken between two of its writes.
  bool Look(Block& out) const {
    const auto* sequence = reinterpret_cast<const volatile uint32_t*>(&block->sequence);
    for (int tries = 0; tries < 100; ++tries) {
      const uint32_t before = *sequence;
      MemoryBarrier();
      out = *const_cast<const Block*>(block);
      MemoryBarrier();
      if (!(before & 1) && before == *sequence) return out.frame != 0 && out.slot < kSlots;
      YieldProcessor();
    }
    return false;
  }

  bool Fail(const char* what, HRESULT hr) {
    char buf[120];
    std::snprintf(buf, sizeof buf, "%s (0x%08X)", what, unsigned(hr));
    std::lock_guard lock(mutex);
    problem = buf;
    return false;
  }

  // One of the game's handles as our own.
  bool Duplicate(uint64_t theirs, Handle& ours) {
    return DuplicateHandle(process.value, reinterpret_cast<HANDLE>(uintptr_t(theirs)), GetCurrentProcess(), &ours.value,
                           0, FALSE, DUPLICATE_SAME_ACCESS) != 0;
  }

  bool Open(const Block& now) {
    generation = 0;
    game_fence.Reset();
    for (auto& texture : textures) texture.Reset();
    Handle fence;
    // A handle that is gone: the game has made new textures in the meantime, tried again with its next picture.
    if (!Duplicate(now.fence_handle, fence)) return Fail("the game's fence handle", HRESULT_FROM_WIN32(GetLastError()));
    HRESULT hr = device->OpenSharedFence(fence.value, IID_PPV_ARGS(&game_fence));
    if (FAILED(hr)) {
      unusable = true;
      return Fail("the game's fence (another graphics card?)", hr);
    }
    for (uint32_t i = 0; i < kSlots; ++i) {
      Handle handle;
      if (!Duplicate(now.texture_handles[i], handle)) {
        return Fail("the game's picture handle", HRESULT_FROM_WIN32(GetLastError()));
      }
      hr = device->OpenSharedResource1(handle.value, IID_PPV_ARGS(&textures[i]));
      if (FAILED(hr)) {
        unusable = true;
        return Fail("the game's picture (another graphics card?)", hr);
      }
    }
    generation = now.generation;
    std::lock_guard lock(mutex);
    problem.clear();
    return true;
  }

  // Waits on the processor, with a limit: a wait on the graphics card would hold the encoder for good if the game ended
  // in the middle.
  bool WaitFor(ID3D11Fence* fence, uint64_t value) {
    const uint64_t until = GetTickCount64() + 200;
    while (fence->GetCompletedValue() < value) {
      const uint64_t now = GetTickCount64();
      ResetEvent(done_event.value);
      if (now >= until || FAILED(fence->SetEventOnCompletion(value, done_event.value))) return false;
      // Asked again after it: the event may come from an earlier wait that had run out of time.
      WaitForSingleObject(done_event.value, DWORD(until - now));
    }
    return true;
  }

  void Run() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    // One reader at a place: two would let go of each other's texture. One that died leaves its mutex abandoned.
    uint32_t place = kPlaces;
    while (place == kPlaces) {
      for (uint32_t i = 0; i < kPlaces && place == kPlaces; ++i) {
        const DWORD got = WaitForSingleObject(places[i].value, 0);
        if (got == WAIT_OBJECT_0 || got == WAIT_ABANDONED) place = i;
      }
      if (stop) break;
      if (place == kPlaces) Sleep(250);
    }
    if (place == kPlaces) return;
    if (MakeBlock(names[place])) {
      Read();
    } else {
      Fail("the block for the game's pictures", HRESULT_FROM_WIN32(GetLastError()));
    }
    DropBlock();
    ReleaseMutex(places[place].value);
  }

  void Read() {
    uint64_t seen = 0;
    while (!stop && !unusable) {
      Heartbeat();
      if (WaitForSingleObject(frame_event.value, 200) != WAIT_OBJECT_0) continue;
      Block now;
      if (!Look(now)) continue;
      // Hold the newest picture's texture, then look again: if a newer one came in between, the game may already be
      // writing into this one.
      bool held = false;
      for (int tries = 0; tries < 8 && !held; ++tries) {
        HoldSlot(now.slot);
        Block again;
        if (!Look(again)) break;
        held = again.frame == now.frame && again.generation == now.generation;
        now = again;
      }
      if (held && now.generation != generation) held = Open(now);
      if (held && now.frame != seen && WaitFor(game_fence.Get(), now.frame)) {
        seen = now.frame;
        handler(textures[now.slot].Get());
        // The texture stays held until our copy of it is done, however long a busy graphics card takes.
        if (SUCCEEDED(context->Signal(own_fence.Get(), ++own_value))) {
          context->Flush();
          while (!stop && !WaitFor(own_fence.Get(), own_value)) {
            Heartbeat();
            Sleep(1);
          }
        }
      }
      HoldSlot(kNoSlot);
    }
  }
};

FrameShareReader::FrameShareReader() = default;
FrameShareReader::~FrameShareReader() = default;

bool FrameShareReader::Start(uint32_t process_id, ID3D11Device* device, uint32_t interval_us, Handler handler) {
  auto impl = std::make_unique<Impl>();
  impl->handler = std::move(handler);
  impl->interval_us = interval_us;
  ComPtr<ID3D11DeviceContext> context;
  device->GetImmediateContext(&context);
  // Windows 10 1703 and later.
  if (FAILED(device->QueryInterface(IID_PPV_ARGS(&impl->device))) || FAILED(context.As(&impl->context)) ||
      FAILED(impl->device->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&impl->own_fence)))) {
    return false;
  }
  impl->process.value = OpenProcess(PROCESS_DUP_HANDLE, FALSE, process_id);
  impl->done_event.value = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!impl->process.value || !impl->done_event.value) return false;
  for (uint32_t i = 0; i < kPlaces; ++i) {
    impl->names[i] = L"Local\\ReXGlueFrameShare." + std::to_wstring(process_id) + L"." + std::to_wstring(i);
    impl->places[i].value = CreateMutexW(nullptr, FALSE, (impl->names[i] + L".reader").c_str());
    if (!impl->places[i].value) return false;
  }
  impl->thread = std::thread([raw = impl.get()] { raw->Run(); });
  impl_ = std::move(impl);
  return true;
}

void FrameShareReader::Stop() { impl_.reset(); }

std::string FrameShareReader::problem() const {
  if (!impl_) return {};
  std::lock_guard lock(impl_->mutex);
  return impl_->problem;
}

}  // namespace coop::video
