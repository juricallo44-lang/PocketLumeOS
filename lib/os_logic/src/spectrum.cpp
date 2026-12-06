#include "os_logic/spectrum.h"

#include <math.h>

namespace oslogic {

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr float kLowHz = 50.0f;
constexpr float kHighHz = 16000.0f;
constexpr float kFloorDb = -60.0f; // maps to 0
constexpr int kFall = 8;           // per new frame
} // namespace

void Spectrum::begin(uint32_t sampleRate) {
  rate_ = sampleRate ? sampleRate : 44100;
  for (int i = 0; i < kN; ++i) win_[i] = 0.5f - 0.5f * cosf(2.0f * kPi * (float)i / (float)(kN - 1));
  for (int i = 0; i < kN / 2; ++i) {
    cos_[i] = cosf(2.0f * kPi * (float)i / (float)kN);
    sin_[i] = -sinf(2.0f * kPi * (float)i / (float)kN);
  }
  float top = kHighHz;
  if (top > (float)rate_ / 2.0f) top = (float)rate_ / 2.0f;
  for (int b = 0; b <= kSpecBands; ++b) edge_[b] = kLowHz * powf(top / kLowHz, (float)b / (float)kSpecBands);
  reset();
}

void Spectrum::reset() {
  fill_ = 0;
  for (int i = 0; i < kSpecBands; ++i) bands_[i] = 0;
}

int Spectrum::bandForHz(float hz) const {
  if (hz < edge_[0] || hz > edge_[kSpecBands]) return -1;
  for (int b = 0; b < kSpecBands; ++b)
    if (hz < edge_[b + 1]) return b;
  return kSpecBands - 1;
}

bool Spectrum::push(const int16_t *pcm, size_t frames, uint8_t channels) {
  if (!pcm || channels == 0) return false;
  bool ready = false;
  for (size_t f = 0; f < frames; ++f) {
    float v;
    if (channels >= 2) v = ((float)pcm[f * channels] + (float)pcm[f * channels + 1]) * 0.5f;
    else v = (float)pcm[f];
    in_[fill_++] = v;
    if (fill_ == kN) {
      compute();
      fill_ = 0;
      ready = true;
    }
  }
  return ready;
}

void Spectrum::compute() {
  // Windowed input in bit-reversed order
  for (int i = 0; i < kN; ++i) {
    int r = 0;
    for (int b = 1, x = i; b < kN; b <<= 1, x >>= 1) r = (r << 1) | (x & 1);
    re_[r] = in_[i] * win_[i] / 32768.0f;
    im_[r] = 0.0f;
  }
  // Iterative radix-2 FFT
  for (int len = 2; len <= kN; len <<= 1) {
    int half = len >> 1;
    int step = kN / len;
    for (int s = 0; s < kN; s += len) {
      for (int k = 0; k < half; ++k) {
        float wr = cos_[k * step], wi = sin_[k * step];
        int a = s + k, b = a + half;
        float tr = re_[b] * wr - im_[b] * wi;
        float ti = re_[b] * wi + im_[b] * wr;
        re_[b] = re_[a] - tr;
        im_[b] = im_[a] - ti;
        re_[a] += tr;
        im_[a] += ti;
      }
    }
  }
  // A full-scale sine through a Hann window peaks at kN / 4 in magnitude
  const float ref = (float)kN / 4.0f;
  const float binHz = (float)rate_ / (float)kN;
  for (int b = 0; b < kSpecBands; ++b) {
    int lo = (int)(edge_[b] / binHz);
    int hi = (int)(edge_[b + 1] / binHz);
    if (lo < 1) lo = 1;
    if (hi < lo) hi = lo;
    if (hi > kN / 2 - 1) hi = kN / 2 - 1;
    float m = 0.0f;
    for (int i = lo; i <= hi; ++i) {
      float mag = sqrtf(re_[i] * re_[i] + im_[i] * im_[i]);
      if (mag > m) m = mag;
    }
    int v = 0;
    if (m > 0.0f) {
      float db = 20.0f * log10f(m / ref);
      v = (int)lrintf((db - kFloorDb) * 255.0f / -kFloorDb);
      if (v < 0) v = 0;
      if (v > 255) v = 255;
    }
    int old = bands_[b];
    if (v < old - kFall) v = old - kFall;
    bands_[b] = (uint8_t)v;
  }
}

} // namespace oslogic
