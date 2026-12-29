// The guest's picture window on Linux, through SDL (Wayland or X11, drawn with OpenGL, in software without it). The same
// behaviour as viewer.cpp's: its own thread owns the window, only the newest picture is shown, nothing waits for the
// screen's refresh, F11 and Alt+Enter full screen, Esc leaves it, F3 the line with the numbers. Beyond that: full screen
// from the start in a Steam Deck's Game Mode, and the line that says how to leave with the controller.
#include "video/viewer.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include "input/sdl_keys.h"
#include "platform/platform.h"
#include "platform/sdl_start.h"
#include "video/sdl_picture.h"

namespace coop::video {

struct Viewer::Impl {
  std::thread thread;
  std::atomic<bool> stop{false};
  std::atomic<bool> closed{false};
  std::atomic<bool> focus{false};
  std::atomic<bool> to_front{false}, to_hide{false};  // Activate and Hide, from another thread
  PresentedCallback on_presented;

  // The newest frame from the decoder.
  std::mutex mutex;
  std::condition_variable cv;
  std::vector<uint8_t> pending;
  int pending_bw = 0, pending_bh = 0, pending_w = 0, pending_h = 0;
  uint32_t pending_frame = 0;
  bool has_pending = false;

  // The viewer thread's.
  SDL_Window* window = nullptr;
  SDL_Renderer* renderer = nullptr;
  bool video = false;
  bool fullscreen = false;
  std::function<std::string()> stats;
  bool show_stats = false, redraw = false;
  std::chrono::steady_clock::time_point stats_next{};
  std::string stats_line;
  int last_w = 0, last_h = 0;  // the picture on the renderer (0: none yet)
  std::string notice;                                // SetNotice
  std::chrono::steady_clock::time_point notice_end{};  // of its first showing, set by the first picture
  bool notice_there = false;
  float hold_there = 0;
  std::atomic<float> hold{0};  // SayHold

  // The keys held, by their place, as the virtual key each was when it went down; `keys` is what KeyHeld reads.
  std::array<uint8_t, SDL_SCANCODE_COUNT> held{};
  std::array<std::atomic<bool>, 256> keys{};

  void SayKeys() {
    std::array<bool, 256> now{};
    for (const uint8_t vk : held) now[vk] = true;
    for (size_t vk = 1; vk < now.size(); ++vk) keys[vk] = now[vk];
  }

  void ToggleFullscreen() {
    fullscreen = !fullscreen;
    SDL_SetWindowFullscreen(window, fullscreen);  // borderless over the whole screen: no mode is set
  }

  void OnEvent(const SDL_Event& event) {
    switch (event.type) {
      case SDL_EVENT_QUIT:
      case SDL_EVENT_WINDOW_CLOSE_REQUESTED: closed = true; break;
      case SDL_EVENT_WINDOW_ENTER_FULLSCREEN: fullscreen = true; break;
      case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN: fullscreen = false; break;
      case SDL_EVENT_WINDOW_EXPOSED:
      case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: redraw = true; break;
      case SDL_EVENT_WINDOW_FOCUS_GAINED: focus = true; break;
      case SDL_EVENT_WINDOW_FOCUS_LOST:
        focus = false;
        held.fill(0);  // their "up" goes to another window
        SayKeys();
        break;
      case SDL_EVENT_KEY_DOWN:
      case SDL_EVENT_KEY_UP: {
        if (event.key.scancode > SDL_SCANCODE_UNKNOWN && event.key.scancode < SDL_SCANCODE_COUNT) {
          held[event.key.scancode] = event.key.down ? uint8_t(input::VirtualKey(event.key.key, event.key.scancode)) : uint8_t(0);
          SayKeys();
        }
        if (!event.key.down || event.key.repeat) break;
        const bool alt_enter = event.key.key == SDLK_RETURN && (event.key.mod & SDL_KMOD_ALT);
        if (event.key.key == SDLK_F11 || alt_enter || (event.key.key == SDLK_ESCAPE && fullscreen)) {
          ToggleFullscreen();
        } else if (event.key.key == SDLK_F3) {
          show_stats = !show_stats;
          stats_next = {};
          redraw = true;
        }
        break;
      }
      default: break;
    }
  }

  bool CreateWindowAndRenderer(const std::string& title, std::string& error) {
    {
      std::lock_guard lock(platform::SdlStartLock());
      SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");  // the launcher's "end" stays the system's own
      SDL_SetHint(SDL_HINT_APP_NAME, "Skylanders Coop");
      // Not in front of whatever the user is doing (Activate() later).
      SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");
      video = SDL_InitSubSystem(SDL_INIT_VIDEO);
    }
    if (!video) {
      error = std::string("the viewer window: ") + SDL_GetError();
      return false;
    }
    // In the middle of the main screen, 16:9, as large as fits in nine tenths of it (without the panels).
    SDL_Rect work{0, 0, 1280, 720};
    SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &work);
    int width = std::max(320, work.w * 9 / 10), height = width * 9 / 16;
    if (height > work.h * 9 / 10) {
      height = std::max(180, work.h * 9 / 10);
      width = height * 16 / 9;
    }
    // Game Mode shows a smaller window over the whole screen all the same, only blurred.
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (platform::GameMode()) {
      flags |= SDL_WINDOW_FULLSCREEN;
      fullscreen = true;
    }
    window = SDL_CreateWindow(title.c_str(), width, height, flags);
    if (!window) {
      error = std::string("the viewer window: ") + SDL_GetError();
      return false;
    }
    renderer = SDL_CreateRenderer(window, nullptr);
    if (!renderer) {
      error = std::string("drawing in the viewer window: ") + SDL_GetError();
      return false;
    }
    SDL_SetRenderVSync(renderer, 0);
    return true;
  }

  void Draw(SdlPicture& picture) {
    picture.Draw(last_w, last_h);
    if (show_stats && stats) {
      if (const auto now = std::chrono::steady_clock::now(); now >= stats_next) {
        stats_next = now + std::chrono::milliseconds(500);
        stats_line = stats();
      }
      picture.DrawLine(stats_line.c_str());
    }
    if (notice_there) picture.DrawNotice(notice.c_str(), hold_there);
    SDL_RenderPresent(renderer);
  }

  // Whether the notice shows now and how far its bar is; a change draws the last picture once more.
  void LookAtNotice() {
    const float part = hold;
    const bool there = !notice.empty() && (part > 0 || std::chrono::steady_clock::now() < notice_end);
    if (there != notice_there || part != hold_there) redraw = true;
    notice_there = there;
    hold_there = part;
  }

  void Loop() {
    SdlPicture picture(renderer);
    std::vector<uint8_t> frame;
    while (!stop) {
      for (SDL_Event event; SDL_PollEvent(&event);) OnEvent(event);
      if (closed) break;
      if (to_front.exchange(false)) {
        SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "1");
        SDL_ShowWindow(window);
        SDL_RaiseWindow(window);
      }
      if (to_hide.exchange(false)) SDL_HideWindow(window);
      int bw = 0, bh = 0, w = 0, h = 0;
      uint32_t number = 0;
      bool fresh = false;
      {
        std::unique_lock lock(mutex);
        // Wake for a frame, or every 10 ms for the window's messages.
        cv.wait_for(lock, std::chrono::milliseconds(10), [&] { return has_pending || stop.load(); });
        if (has_pending) {
          frame.swap(pending);
          bw = pending_bw;
          bh = pending_bh;
          w = pending_w;
          h = pending_h;
          number = pending_frame;
          has_pending = false;
          fresh = true;
        }
      }
      LookAtNotice();
      if (!fresh) {
        // The last one once more for the numbers (a stall shows as 0 FPS) or after a change of the window.
        const bool stale = show_stats && std::chrono::steady_clock::now() >= stats_next + std::chrono::milliseconds(100);
        if (last_w > 0 && (redraw || stale)) {
          redraw = false;
          Draw(picture);
        }
        continue;
      }
      redraw = false;
      last_w = 0;
      if (!picture.Update(frame, bw, bh)) continue;
      if (notice_end == std::chrono::steady_clock::time_point{}) {
        notice_end = std::chrono::steady_clock::now() + std::chrono::seconds(8);
        LookAtNotice();
      }
      last_w = w;
      last_h = h;
      Draw(picture);
      if (on_presented) on_presented(number);
    }
  }

  void Run(const std::string& title, std::promise<std::string>* started) {
    std::string error;
    if (CreateWindowAndRenderer(title, error)) {
      started->set_value("");
      Loop();
    } else {
      closed = true;
      started->set_value(error);  // Start and the promise may be gone from here on
    }
    if (renderer) SDL_DestroyRenderer(renderer);
    if (window) SDL_DestroyWindow(window);
    if (video) {
      std::lock_guard lock(platform::SdlStartLock());
      SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
    focus = false;
    held.fill(0);
    SayKeys();
  }
};

Viewer::Viewer() : impl_(std::make_unique<Impl>()) {}
Viewer::~Viewer() { Stop(); }

bool Viewer::Start(const std::string& title, PresentedCallback on_presented, std::string* error) {
  impl_->on_presented = std::move(on_presented);
  std::promise<std::string> started;
  auto result = started.get_future();
  impl_->thread = std::thread([this, title, &started] { impl_->Run(title, &started); });
  const std::string message = result.get();
  if (!message.empty()) {
    if (error) *error = message;
    Stop();
    return false;
  }
  return true;
}

void Viewer::SetStats(std::function<std::string()> text, bool visible) {
  impl_->stats = std::move(text);
  impl_->show_stats = visible;
}

void Viewer::SetNotice(std::string text) { impl_->notice = std::move(text); }
void Viewer::SayHold(float part) { impl_->hold = part; }

void Viewer::Activate() { impl_->to_front = true; }
void Viewer::Hide() { impl_->to_hide = true; }

void Viewer::Show(const std::vector<uint8_t>& nv12, int buffer_width, int buffer_height, int width, int height,
                  uint32_t frame) {
  if (buffer_width <= 0 || buffer_height <= 0 || nv12.size() < size_t(buffer_width) * buffer_height * 3 / 2) return;
  {
    std::lock_guard lock(impl_->mutex);
    impl_->pending.assign(nv12.begin(), nv12.end());
    impl_->pending_bw = buffer_width;
    impl_->pending_bh = buffer_height;
    impl_->pending_w = width;
    impl_->pending_h = height;
    impl_->pending_frame = frame;
    impl_->has_pending = true;
  }
  impl_->cv.notify_one();
}

IMFDXGIDeviceManager* Viewer::device_manager() const { return nullptr; }
void Viewer::ShowTexture(ID3D11Texture2D*, unsigned, int, int, uint32_t) {}

bool Viewer::closed() const { return impl_->closed; }
bool Viewer::focused() const { return impl_->focus; }
bool Viewer::KeyHeld(int vk) const { return vk > 0 && vk < 256 && impl_->keys[size_t(vk)]; }

void Viewer::Stop() {
  impl_->stop = true;
  impl_->cv.notify_one();
  if (impl_->thread.joinable()) impl_->thread.join();
}

}  // namespace coop::video
