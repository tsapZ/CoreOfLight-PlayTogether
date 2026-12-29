// Opus and the test tone, the same on every system (the speakers and the game's sound: audio_win.cpp, audio_sdl.cpp).
#include "audio/audio.h"

#include <opus.h>

#include <cmath>

namespace coop::audio {

OpusEncoder::~OpusEncoder() {
  if (enc_) opus_encoder_destroy(static_cast<::OpusEncoder*>(enc_));
}

bool OpusEncoder::Open(int bitrate, std::string* error) {
  int err = 0;
  // RESTRICTED_LOWDELAY: no speech-mode lookahead, the lowest delay Opus has (about 5 ms + the frame).
  auto* enc = opus_encoder_create(kRate, kChannels, OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err);
  if (!enc || err != OPUS_OK) {
    if (error) *error = "opus_encoder_create failed";
    return false;
  }
  opus_encoder_ctl(enc, OPUS_SET_BITRATE(bitrate));
  opus_encoder_ctl(enc, OPUS_SET_INBAND_FEC(1));
  opus_encoder_ctl(enc, OPUS_SET_PACKET_LOSS_PERC(5));
  enc_ = enc;
  return true;
}

bool OpusEncoder::Encode(const int16_t* frame, std::vector<uint8_t>& packet) {
  packet.resize(1500);
  const int n = opus_encode(static_cast<::OpusEncoder*>(enc_), frame, kFrameSamples, packet.data(),
                            opus_int32(packet.size()));
  if (n < 0) return false;
  packet.resize(size_t(n));
  return true;
}

OpusDecoder::~OpusDecoder() {
  if (dec_) opus_decoder_destroy(static_cast<::OpusDecoder*>(dec_));
}

bool OpusDecoder::Open(std::string* error) {
  int err = 0;
  auto* dec = opus_decoder_create(kRate, kChannels, &err);
  if (!dec || err != OPUS_OK) {
    if (error) *error = "opus_decoder_create failed";
    return false;
  }
  dec_ = dec;
  return true;
}

bool OpusDecoder::Decode(const uint8_t* packet, size_t size, std::vector<int16_t>& pcm) {
  pcm.resize(size_t(kFrameSamples) * 6 * kChannels);  // up to 60 ms
  const int n = opus_decode(static_cast<::OpusDecoder*>(dec_), size ? packet : nullptr, opus_int32(size), pcm.data(),
                            kFrameSamples * 6, 0);
  if (n < 0) return false;
  pcm.resize(size_t(n) * kChannels);
  return true;
}

void FillTone(uint64_t frame_index, std::vector<int16_t>& frame) {
  frame.resize(size_t(kFrameSamples) * kChannels);
  const double step = 2.0 * 3.14159265358979 * 440.0 / kRate;
  for (int i = 0; i < kFrameSamples; ++i) {
    const double t = double(frame_index * kFrameSamples + uint64_t(i));
    const auto v = int16_t(std::sin(t * step) * 6000.0);
    frame[size_t(i) * 2] = v;
    frame[size_t(i) * 2 + 1] = v;
  }
}

}  // namespace coop::audio
