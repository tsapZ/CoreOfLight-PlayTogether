// The newest picture on an SDL renderer: NV12 in BT.709 with the video range (what the host's encoder makes), as large
// as fits with its shape kept, black around it. Apart from the window (viewer_sdl.cpp), so a test can look at the result.
#pragma once

#include <SDL3/SDL_render.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace coop::video {

class SdlPicture {
 public:
  explicit SdlPicture(SDL_Renderer* renderer) : renderer_(renderer) {}
  ~SdlPicture() {
    if (texture_) SDL_DestroyTexture(texture_);
  }
  SdlPicture(const SdlPicture&) = delete;
  SdlPicture& operator=(const SdlPicture&) = delete;

  // buffer_width x buffer_height is the NV12 layout. False with SDL's reason in SDL_GetError.
  bool Update(const std::vector<uint8_t>& nv12, int buffer_width, int buffer_height) {
    if (!texture_ || buffer_width != width_ || buffer_height != height_) {
      if (texture_) SDL_DestroyTexture(texture_);
      const SDL_PropertiesID wanted = SDL_CreateProperties();
      SDL_SetNumberProperty(wanted, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, SDL_PIXELFORMAT_NV12);
      SDL_SetNumberProperty(wanted, SDL_PROP_TEXTURE_CREATE_COLORSPACE_NUMBER, SDL_COLORSPACE_BT709_LIMITED);
      SDL_SetNumberProperty(wanted, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STREAMING);
      SDL_SetNumberProperty(wanted, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, buffer_width);
      SDL_SetNumberProperty(wanted, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, buffer_height);
      texture_ = SDL_CreateTextureWithProperties(renderer_, wanted);
      SDL_DestroyProperties(wanted);
      width_ = buffer_width;
      height_ = buffer_height;
      if (!texture_) return false;
      SDL_SetTextureBlendMode(texture_, SDL_BLENDMODE_NONE);
    }
    return SDL_UpdateNVTexture(texture_, nullptr, nv12.data(), buffer_width, nv12.data() + size_t(buffer_width) * buffer_height,
                               buffer_width);
  }

  // The width x height part of it, onto a cleared renderer; nothing is presented here.
  void Draw(int width, int height) {
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);
    int out_w = 0, out_h = 0;
    if (!texture_ || width <= 0 || height <= 0 || !SDL_GetRenderOutputSize(renderer_, &out_w, &out_h)) return;
    int to_w = out_w, to_h = int(int64_t(out_w) * height / width);
    if (to_h > out_h) {
      to_h = out_h;
      to_w = int(int64_t(out_h) * width / height);
    }
    const SDL_FRect from{0, 0, float(width), float(height)};
    const SDL_FRect to{float((out_w - to_w) / 2), float((out_h - to_h) / 2), float(to_w), float(to_h)};
    SDL_RenderTexture(renderer_, texture_, &from, &to);
  }

  // One line of plain letters in the corner on a dark box.
  void DrawLine(const char* text) {
    int out_w = 0, out_h = 0;
    if (!*text || !SDL_GetRenderOutputSize(renderer_, &out_w, &out_h)) return;
    const float letter = SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE;
    const float scale = float(std::clamp(out_h / 45, 14, 48) / int(letter)), margin = float(std::max(4, out_h / 90));
    const SDL_FRect box{margin, margin, (float(SDL_strlen(text)) + 1) * letter * scale, 2 * letter * scale};
    SDL_SetRenderDrawColor(renderer_, 12, 20, 38, 255);
    SDL_RenderFillRect(renderer_, &box);
    SDL_SetRenderDrawColor(renderer_, 255, 255, 255, 255);
    SDL_SetRenderScale(renderer_, scale, scale);
    SDL_RenderDebugText(renderer_, margin / scale + letter / 2, margin / scale + letter / 2, text);
    SDL_SetRenderScale(renderer_, 1.0f, 1.0f);
  }

  // One line in the middle at the bottom; `part` (0 to 1) of its box is filled. UTF-8, English letters and the small German
  // umlauts: SDL 3.4's letters end before them (its font has them, but its DrawDebugCharacter takes every letter from 190
  // on for a missing one), so they are drawn as the plain letter with two dots.
  void DrawNotice(const char* utf8, float part) {
    std::string plain;
    std::vector<size_t> dotted;
    for (const char* at = utf8; const Uint32 c = SDL_StepUTF8(&at, nullptr);) {
      const char base = c == 0xE4 ? 'a' : c == 0xF6 ? 'o' : c == 0xFC ? 'u' : '\0';
      if (base) dotted.push_back(plain.size());
      plain += base ? base : c < 0x7F ? char(c) : '?';
    }
    const char* const text = plain.c_str();
    int out_w = 0, out_h = 0;
    if (!*text || !SDL_GetRenderOutputSize(renderer_, &out_w, &out_h)) return;
    const float letter = SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE, letters = float(plain.size());
    // As large as on a Deck's small screen can be read, and never wider than the window.
    const float most = float(out_w) / ((letters + 4) * letter);
    const float scale = std::max(1.0f, std::floor(std::min(float(out_h) / 360.0f, most)));
    const SDL_FRect box{(float(out_w) - (letters + 2) * letter * scale) / 2, float(out_h) - 4.5f * letter * scale,
                        (letters + 2) * letter * scale, 2.5f * letter * scale};
    SDL_SetRenderDrawColor(renderer_, 12, 20, 38, 255);
    SDL_RenderFillRect(renderer_, &box);
    if (part > 0) {
      const SDL_FRect filled{box.x, box.y, box.w * std::min(part, 1.0f), box.h};
      SDL_SetRenderDrawColor(renderer_, 46, 110, 190, 255);
      SDL_RenderFillRect(renderer_, &filled);
    }
    SDL_SetRenderDrawColor(renderer_, 255, 255, 255, 255);
    SDL_SetRenderScale(renderer_, scale, scale);
    const float x = box.x / scale + letter, y = box.y / scale + 0.75f * letter;
    SDL_RenderDebugText(renderer_, x, y, text);
    for (const size_t i : dotted) {  // in the letter's own free rows, above its two strokes
      const SDL_FRect dots[] = {{x + float(i) * letter, y, 2, 1}, {x + float(i) * letter + 4, y, 2, 1}};
      SDL_RenderFillRects(renderer_, dots, 2);
    }
    SDL_SetRenderScale(renderer_, 1.0f, 1.0f);
  }

 private:
  SDL_Renderer* renderer_;
  SDL_Texture* texture_ = nullptr;
  int width_ = 0, height_ = 0;
};

}  // namespace coop::video
