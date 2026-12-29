// Sharing a game isn't there on Linux yet (docs/linux.md): no encoder, no capture, no way for the game to take the
// guest's pad and figures. The program refuses it at the start (platform::kCanShareGame); what is left of the host is
// the connection itself, for the tests on one PC. In coop_probe, COOP_TEST_CLIP=<file> stands in for the encoder: a
// stream made on Windows (encode_clip), its pictures sent one after the other, again from the start at its end.
#include "audio/audio.h"
#include "input/network_figures_block.h"
#include "input/network_pad_block.h"
#include "video/capture.h"
#include "video/h264.h"

#include <cstdlib>
#include <fstream>
#include <iterator>

namespace coop::video {

struct H264Encoder::Impl {
  std::vector<std::vector<uint8_t>> pictures;  // the clip's access units, each from its delimiter on
  size_t next = 0;
};
H264Encoder::H264Encoder() : impl_(std::make_unique<Impl>()) {}
H264Encoder::~H264Encoder() = default;

bool H264Encoder::Open(const EncoderSettings& settings, std::string* error) {
  impl_->pictures.clear();
#ifndef COOP_PLAY
  if (const char* clip = std::getenv("COOP_TEST_CLIP")) {
    std::ifstream in(clip, std::ios::binary);
    const std::vector<uint8_t> data(std::istreambuf_iterator<char>(in), {});
    const uint8_t delimiter = settings.hevc ? 0x46 : 0x09;  // the first byte of an access unit delimiter
    size_t start = 0;
    for (size_t i = 0; i + 4 < data.size(); ++i) {
      const bool here = data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 0 && data[i + 3] == 1 && data[i + 4] == delimiter;
      if (!here || i == start) continue;
      impl_->pictures.emplace_back(data.begin() + ptrdiff_t(start), data.begin() + ptrdiff_t(i));
      start = i;
    }
    if (data.size() > 4 && data[4] == delimiter) impl_->pictures.emplace_back(data.begin() + ptrdiff_t(start), data.end());
    name_ = "a clip";
  }
#else
  (void)settings;
#endif
  if (impl_->pictures.empty() && error) *error = "no encoder on Linux yet";
  return !impl_->pictures.empty();
}
bool H264Encoder::Encode(const uint8_t*, int64_t time_100ns, std::vector<EncodedFrame>& out, std::string* error) {
  out.clear();
  if (impl_->pictures.empty()) {
    if (error) *error = "no encoder on Linux yet";
    return false;
  }
  const size_t n = impl_->next++ % impl_->pictures.size();
  out.push_back({impl_->pictures[n], time_100ns, n == 0});
  return true;
}
bool H264Encoder::EncodeTexture(ID3D11Texture2D*, int, int, int, int, int64_t, std::vector<EncodedFrame>&, std::string* error) {
  if (error) *error = "no encoder on Linux yet";
  return false;
}
ID3D11Device* H264Encoder::device() const { return nullptr; }
void H264Encoder::ForceKeyFrame() { impl_->next = 0; }  // the clip's one key frame is its first
bool H264Encoder::SetBitrate(int) { return false; }
std::string H264Encoder::refused() const { return {}; }

void* FindWindowByTitle(const std::string&) { return nullptr; }
bool WindowAlive(void*) { return false; }
void TextureSize(ID3D11Texture2D*, unsigned* width, unsigned* height) { *width = *height = 0; }
void ReleaseTexture(ID3D11Texture2D*) {}
void UseRealPixels() {}

struct WindowCapture::Impl {};
WindowCapture::WindowCapture() = default;
WindowCapture::~WindowCapture() = default;
bool WindowCapture::Start(void*, ID3D11Device*, std::string* error) {
  if (error) *error = "no window capture on Linux yet";
  return false;
}
ID3D11Texture2D* WindowCapture::TakeNewest(int*, int*, int*, int*, int64_t*) { return nullptr; }
void WindowCapture::Counts(uint64_t* arrived, uint64_t* replaced, int64_t* callback_max_us) {
  *arrived = *replaced = 0;
  *callback_max_us = 0;
}
void WindowCapture::SetMinUpdateInterval(int64_t) {}
bool WindowCapture::WaitFresh(int64_t) { return false; }
int64_t WindowCapture::DefaultMinUpdateIntervalUs() const { return -1; }
void WindowCapture::SetWindowsOnly(bool) {}
void WindowCapture::SetStreamFps(int) {}
bool WindowCapture::FromGame() const { return false; }
void WindowCapture::StopGamePictures() {}
std::string WindowCapture::GameProblem() const { return {}; }
void WindowCapture::Stop() {}

}  // namespace coop::video

namespace coop::audio {

uint32_t FindProcess(const std::string&) { return 0; }

struct ProcessLoopback::Impl {};
ProcessLoopback::ProcessLoopback() = default;
ProcessLoopback::~ProcessLoopback() = default;
bool ProcessLoopback::Start(uint32_t, Callback, std::string* error) {
  if (error) *error = "no game sound on Linux yet";
  return false;
}
void ProcessLoopback::Stop() {}

}  // namespace coop::audio

namespace coop::input {

NetworkPadWriter::NetworkPadWriter(int) {}
NetworkPadWriter::~NetworkPadWriter() = default;
void NetworkPadWriter::Write(const PadState&, bool) {}
bool NetworkPadWriter::Rumble(uint16_t&, uint16_t&) { return false; }

NetworkFiguresWriter::NetworkFiguresWriter(const wchar_t*) {}
NetworkFiguresWriter::~NetworkFiguresWriter() = default;
void NetworkFiguresWriter::Put(const uint8_t*) {}
bool NetworkFiguresWriter::TakeWritten(uint8_t*) { return false; }
void NetworkFiguresWriter::SetList(const NetworkFigureEntry*, size_t) {}
void NetworkFiguresWriter::SetMarks(uint32_t, const figures::GuestMarks&) {}
bool NetworkFiguresWriter::TakeAsked(uint32_t*) { return false; }
bool NetworkFiguresWriter::TakeChange(NetworkMarkChange*) { return false; }
void NetworkFiguresWriter::SetData(size_t, const uint8_t*) {}
bool NetworkFiguresWriter::TakePick(int32_t*) { return false; }

}  // namespace coop::input
