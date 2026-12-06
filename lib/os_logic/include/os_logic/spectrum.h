// Spectrum analyser for the music visualiser: a 512-point real FFT (Hann
// window) over the mono mix, folded into 32 logarithmic bands from 50 Hz to
// 16 kHz (or half the sample rate), dB-scaled to 0..255 with a fast attack and
// a slow fall. Pure C++17, no allocations (about 6 KB of state per object).
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace oslogic {

constexpr int kSpecBands = 32;

class Spectrum {
public:
  static constexpr int kN = 512;

  void begin(uint32_t sampleRate);
  void reset();
  // Interleaved int16 PCM, 1 or 2 channels (mixed to mono). True when a new
  // set of bands was computed (every kN frames).
  bool push(const int16_t *pcm, size_t frames, uint8_t channels);
  const uint8_t *bands() const { return bands_; }
  int bandForHz(float hz) const; // -1 outside 50 Hz .. top edge

private:
  void compute();

  uint32_t rate_ = 44100;
  float in_[kN] = {};
  int fill_ = 0;
  float re_[kN] = {};
  float im_[kN] = {};
  float win_[kN] = {};
  float cos_[kN / 2] = {};
  float sin_[kN / 2] = {};
  float edge_[kSpecBands + 1] = {}; // Hz
  uint8_t bands_[kSpecBands] = {};
};

} // namespace oslogic
