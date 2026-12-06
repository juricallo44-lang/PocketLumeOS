// Spectrum analyser tests (os_logic/spectrum.h).
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <unity.h>

#include "os_logic/spectrum.h"

using oslogic::kSpecBands;
using oslogic::Spectrum;

namespace {
constexpr uint32_t kRate = 44100;

// Feeds `blocks` x 512 frames of a sine (channels 1 or 2); returns true if any push produced bands.
bool feedSine(Spectrum &s, float hz, float amp, int blocks, uint8_t channels, uint32_t &phase) {
  static int16_t buf[Spectrum::kN * 2];
  bool any = false;
  for (int b = 0; b < blocks; ++b) {
    for (int i = 0; i < Spectrum::kN; ++i) {
      float v = amp * sinf(2.0f * (float)M_PI * hz * (float)(phase++) / (float)kRate);
      int16_t x = (int16_t)lrintf(v);
      if (channels == 2) {
        buf[i * 2] = x;
        buf[i * 2 + 1] = x;
      } else {
        buf[i] = x;
      }
    }
    if (s.push(buf, Spectrum::kN, channels)) any = true;
  }
  return any;
}

int argmax(const uint8_t *b) {
  int best = 0;
  for (int i = 1; i < kSpecBands; ++i)
    if (b[i] > b[best]) best = i;
  return best;
}
} // namespace

static void test_spectrum_sine_band() {
  Spectrum s;
  s.begin(kRate);
  uint32_t ph = 0;
  TEST_ASSERT_TRUE(feedSine(s, 1000, 16000, 4, 1, ph));
  TEST_ASSERT_EQUAL_INT(s.bandForHz(1000), argmax(s.bands()));
  TEST_ASSERT_GREATER_OR_EQUAL_UINT8(180, s.bands()[s.bandForHz(1000)]);
}

static void test_spectrum_silence() {
  Spectrum s;
  s.begin(kRate);
  static int16_t z[Spectrum::kN] = {0};
  for (int i = 0; i < 8; ++i) s.push(z, Spectrum::kN, 1);
  for (int i = 0; i < kSpecBands; ++i) TEST_ASSERT_EQUAL_UINT8(0, s.bands()[i]);
}

static void test_spectrum_fullscale() {
  Spectrum s;
  s.begin(kRate);
  uint32_t ph = 0;
  feedSine(s, 3000, 32767, 4, 1, ph);
  TEST_ASSERT_GREATER_OR_EQUAL_UINT8(230, s.bands()[argmax(s.bands())]);
}

static void test_spectrum_decay() {
  Spectrum s;
  s.begin(kRate);
  uint32_t ph = 0;
  feedSine(s, 1000, 16000, 4, 1, ph);
  int band = s.bandForHz(1000);
  uint8_t before = s.bands()[band];
  static int16_t z[Spectrum::kN] = {0};
  s.push(z, Spectrum::kN, 1);
  TEST_ASSERT_GREATER_THAN_UINT8(0, s.bands()[band]);
  TEST_ASSERT_LESS_THAN_UINT8(before, s.bands()[band]);
}

static void test_spectrum_stereo_mix() {
  Spectrum m, st;
  m.begin(kRate);
  st.begin(kRate);
  uint32_t p1 = 0, p2 = 0;
  feedSine(m, 2500, 12000, 4, 1, p1);
  feedSine(st, 2500, 12000, 4, 2, p2);
  TEST_ASSERT_EQUAL_INT(argmax(m.bands()), argmax(st.bands()));
}

static void test_spectrum_band_edges() {
  Spectrum s;
  s.begin(kRate);
  TEST_ASSERT_EQUAL_INT(0, s.bandForHz(50));
  TEST_ASSERT_EQUAL_INT(kSpecBands - 1, s.bandForHz(15000));
  TEST_ASSERT_EQUAL_INT(-1, s.bandForHz(20));
}

void runSpectrumTests() {
  RUN_TEST(test_spectrum_sine_band);
  RUN_TEST(test_spectrum_silence);
  RUN_TEST(test_spectrum_fullscale);
  RUN_TEST(test_spectrum_decay);
  RUN_TEST(test_spectrum_stereo_mix);
  RUN_TEST(test_spectrum_band_edges);
}
