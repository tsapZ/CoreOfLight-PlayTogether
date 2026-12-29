// The guest's speakers through SDL (PipeWire, PulseAudio or ALSA, whichever the system has).
#include "audio/audio.h"

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>

#include "audio/play_queue.h"
#include "platform/sdl_start.h"

namespace coop::audio {

struct Player::Impl {
  PlayQueue queue;
  std::vector<int16_t> part;
  SDL_AudioStream* stream = nullptr;
  bool started = false;

  static void SDLCALL Fill(void* self, SDL_AudioStream* stream, int more, int) {
    auto& im = *static_cast<Impl*>(self);
    if (more <= 0) return;
    im.part.resize((size_t(more) + sizeof(int16_t) * kChannels - 1) / (sizeof(int16_t) * kChannels) * kChannels);
    im.queue.Take(im.part.data(), im.part.size());
    SDL_PutAudioStreamData(stream, im.part.data(), int(im.part.size() * sizeof(int16_t)));
  }
};

Player::Player() : impl_(std::make_unique<Impl>()) {}
Player::~Player() { Stop(); }

bool Player::Start(std::string* error) {
  std::lock_guard lock(platform::SdlStartLock());
  SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");  // the launcher's "end" stays the system's own
  SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "480");  // 10 ms at a time: SDL's own choice is 21 ms and more
  SDL_SetHint(SDL_HINT_AUDIO_DEVICE_STREAM_ROLE, "Game");
  impl_->started = SDL_InitSubSystem(SDL_INIT_AUDIO);
  const SDL_AudioSpec format{SDL_AUDIO_S16, kChannels, kRate};
  if (impl_->started) {
    impl_->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &format, Impl::Fill, impl_.get());
  }
  if (!impl_->stream || !SDL_ResumeAudioStreamDevice(impl_->stream)) {
    if (error) *error = std::string("the speakers: ") + SDL_GetError();
    return false;
  }
  return true;
}

void Player::Push(const int16_t* samples, int frames) { impl_->queue.Push(samples, frames); }

void Player::Stop() {
  std::lock_guard lock(platform::SdlStartLock());
  if (impl_->stream) SDL_DestroyAudioStream(impl_->stream);  // waits for a running Fill
  impl_->stream = nullptr;
  if (impl_->started) SDL_QuitSubSystem(SDL_INIT_AUDIO);
  impl_->started = false;
}

}  // namespace coop::audio
