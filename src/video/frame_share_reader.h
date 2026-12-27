// The game's own pictures, handed over on the graphics card (the SDK's rex/ui/d3d12/d3d12_frame_share.h): a ring of
// shared textures the game copies its finished picture into, the portal menu included, when a reader asks for it.
// Windows.Graphics.Capture delivered only 33 of 60 frames a second for a full screen game in front (200 Hz screen).
// A game without it (an older version, the Vulkan renderer) or on another graphics card never delivers: the window
// capture goes on then.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

struct ID3D11Device;
struct ID3D11Texture2D;

namespace coop::video {

class FrameShareReader {
 public:
  // Called on the reader's thread for every new picture, which is complete; it has to record its copy of it on the
  // device's immediate context before it returns.
  using Handler = std::function<void(ID3D11Texture2D* picture)>;

  FrameShareReader();
  ~FrameShareReader();
  // Asks the game (its process id) for its pictures until Stop, at least interval_us apart (0: every one the game draws).
  // False: this PC can't (an old Windows). Three programs at once (one per guest) can take one game's pictures: a fourth waits.
  bool Start(uint32_t process_id, ID3D11Device* device, uint32_t interval_us, Handler handler);
  void Stop();
  // Why the game's pictures can't be used although it offers them ("": no trouble).
  std::string problem() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace coop::video
