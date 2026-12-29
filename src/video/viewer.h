// The guest's picture: a window that shows the newest decoded NV12 frame through the D3D11 video
// processor (scaling with the aspect ratio kept, NV12 to the BGRA back buffer, no shaders), presented
// with a flip-model swap chain that doesn't wait for vertical sync. Its own thread owns the window.
#pragma once

#include <cstdint>

struct ID3D11Device;
struct IMFDXGIDeviceManager;
struct ID3D11Texture2D;
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace coop::video {

class Viewer {
 public:
  // Called on the viewer's thread right after a frame went to the screen (Present returned).
  using PresentedCallback = std::function<void(uint32_t frame)>;

  Viewer();
  ~Viewer();
  // Opens the window (behind whatever the user is doing) and starts its thread; false with the reason when D3D11 or
  // the window fails. F11 or Alt+Enter switch it to borderless fullscreen and back, Esc leaves fullscreen. In a Steam Deck's Game Mode it is
  // fullscreen from the start (platform::GameMode).
  bool Start(const std::string& title, PresentedCallback on_presented, std::string* error);
  // The line F3 shows and hides in the picture's corner (frames, Mbit/s, ping): `text` is asked twice a second, on the
  // viewer's thread, while the line is on. Before Start; `visible`: on from the start.
  void SetStats(std::function<std::string()> text, bool visible);
  // A line at the bottom, for the first eight seconds of the picture and while SayHold gives more than 0 (a bar in it then).
  // Before Start. Linux only (platform::kPadLeaves), nothing on Windows.
  void SetNotice(std::string text);
  // How far the buttons are held that leave (0 to 1). Any thread.
  void SayHold(float part);
  // Brings the window to the front with the focus (the guest, once connected: Core of Light, which started us, was
  // in front and read the same controller presses as the game).
  void Activate();
  // Takes the window off the screen for good: this session shows no picture (both players run their own copy).
  void Hide();
  // The newest picture (copied); an older one not shown yet is dropped. buffer_width x buffer_height is
  // the NV12 layout (a decoder pads 1080 to 1088 rows), width x height the part to show.
  void Show(const std::vector<uint8_t>& nv12, int buffer_width, int buffer_height, int width, int height,
            uint32_t frame);
  // The Media Foundation device manager of the viewer's D3D11 device (after Start; nullptr if it couldn't be made):
  // a decoder given it decodes on that device and hands its pictures over on the card with ShowTexture. The viewer
  // locks the device through it around its own work, as the decoder does.
  IMFDXGIDeviceManager* device_manager() const;
  // The newest picture as an NV12 texture subresource on the viewer's device: copied on the card before this returns
  // (the decoder may reuse its surface after that); width x height the part to show.
  void ShowTexture(ID3D11Texture2D* texture, unsigned subresource, int width, int height, uint32_t frame);
  bool closed() const;
  // Whether the window is in front: the keyboard plays only then. Any thread.
  bool focused() const;
  // Whether a key is held (Windows' virtual key codes, as input/keyboard_pad.h asks for them). Any thread.
  bool KeyHeld(int vk) const;
  void Stop();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace coop::video
