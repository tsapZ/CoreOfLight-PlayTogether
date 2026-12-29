#include "video/h264.h"

namespace coop::video {

void FillTestPattern(int width, int height, uint32_t frame, std::vector<uint8_t>& nv12) {
  nv12.resize(size_t(width) * height * 3 / 2);
  uint8_t* y = nv12.data();
  const int bar = int(frame * 8 % uint32_t(width));
  for (int row = 0; row < height; ++row) {
    uint8_t* line = y + size_t(row) * width;
    for (int col = 0; col < width; ++col) {
      const bool in_bar = col >= bar && col < bar + 32;
      line[col] = in_bar ? 235 : uint8_t(16 + (col + row + int(frame)) % 200);
    }
  }
  uint8_t* uv = y + size_t(width) * height;
  for (int row = 0; row < height / 2; ++row) {
    uint8_t* line = uv + size_t(row) * width;
    for (int col = 0; col < width; col += 2) {
      line[col] = uint8_t(64 + (row + int(frame)) % 128);
      line[col + 1] = uint8_t(192 - col * 128 / width);
    }
  }
}

}  // namespace coop::video
