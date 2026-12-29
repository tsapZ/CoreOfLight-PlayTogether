// The host's picture from a game window, as BGRA textures on the encoder's own D3D11 device, so the frame goes to the
// encoder without passing the CPU. Two sources: the game's own pictures when it hands them over
// (frame_share_reader.h), and Windows.Graphics.Capture until the first of them comes and whenever they stop, or for good
// with a game that doesn't: the window as it is on screen. The portal menu and overlays are in both.
#pragma once

#include <cstdint>
#include <memory>
#include <string>

struct ID3D11Device;
struct ID3D11Texture2D;

namespace coop::video {

// The first visible top-level window whose title contains `part`; nullptr if none.
void* FindWindowByTitle(const std::string& part);
// Whether the window is still there (the game not closed).
bool WindowAlive(void* hwnd);

// A captured picture's whole size, and letting go of one from WindowCapture::TakeNewest.
void TextureSize(ID3D11Texture2D* texture, unsigned* width, unsigned* height);
void ReleaseTexture(ID3D11Texture2D* texture);

// Windows gives this program window sizes in real pixels, not scaled ones. First thing in main.
void UseRealPixels();

class WindowCapture {
 public:
  WindowCapture();
  ~WindowCapture();
  // Starts capturing the window (an HWND) onto `device`.
  bool Start(void* hwnd, ID3D11Device* device, std::string* error);
  // The newest frame since the last call (AddRef'd, the caller releases it), the window's client area
  // in it (no title bar, no borders) and the time it arrived (steady clock, microseconds); nullptr
  // when no new one came.
  ID3D11Texture2D* TakeNewest(int* x, int* y, int* width, int* height, int64_t* arrived_us);
  // Since Start: the frames Windows delivered, those a newer one replaced before TakeNewest took them, and the
  // frame callback's longest run (microseconds).
  void Counts(uint64_t* arrived, uint64_t* replaced, int64_t* callback_max_us);
  // Before Start: the session's MinUpdateInterval (Windows 11 24H2 and later; -1 keeps Windows' default). After
  // Start: what the session had before it was set (-1: the property isn't there).
  void SetMinUpdateInterval(int64_t us);
  // Waits until a new frame came (true) or the steady clock reaches until_us (microseconds, as TakeNewest's
  // arrived_us; false).
  bool WaitFresh(int64_t until_us);
  int64_t DefaultMinUpdateIntervalUs() const;
  // Before Start: only Windows' capture, the game's own pictures not asked for (tests).
  void SetWindowsOnly(bool on);
  // Before Start: the stream's frame rate. A game running far faster then copies only what the stream can use.
  void SetStreamFps(int fps);
  // Whether the pictures come from the game itself; and why not although it offers them ("": no trouble).
  bool FromGame() const;
  // The game's own pictures end now (tests: as if its textures had failed).
  void StopGamePictures();
  std::string GameProblem() const;
  void Stop();

 private:
  struct Impl;
  std::shared_ptr<Impl> impl_;  // shared with a frame callback of Windows that is still running at the end
};

}  // namespace coop::video
