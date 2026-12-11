#include "AudioHal.h"

#include <Arduino.h>
#include <ESP_I2S.h>

#include "board_pins.h"

namespace {
I2SClass s_i2s;
uint32_t s_rate = 0;
bool s_amp = false;
bool s_running = false;
} // namespace

namespace AudioHal {

void ampMuteEarly() {
#if AMP_EN >= 0
  pinMode(AMP_EN, OUTPUT);
  digitalWrite(AMP_EN, AMP_OFF_LEVEL);
#endif
  s_amp = false;
}

bool begin(uint32_t rate) {
  s_i2s.setPins(I2S_BCLK, I2S_LRCK, I2S_DOUT, I2S_DIN, I2S_MCLK);
  s_i2s.setTimeout(20);
  s_running = s_i2s.begin(I2S_MODE_STD, rate, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
  if (s_running) s_rate = rate;
  else log_e("i2s: begin(%u) failed", (unsigned)rate);
  return s_running;
}

bool setRate(uint32_t rate) {
  if (rate == s_rate && s_running) return true;
  if (s_running) s_i2s.end();
  s_running = false;
  return begin(rate);
}

uint32_t rate() { return s_rate; }

size_t writeFrames(const int16_t *stereo, size_t frames, uint32_t timeoutMs) {
  if (!s_running) return 0;
  (void)timeoutMs;
  size_t bytes = s_i2s.write(reinterpret_cast<const uint8_t *>(stereo), frames * 4);
  return bytes / 4;
}

size_t readFrames(int16_t *stereo, size_t frames) {
  if (!s_running) return 0;
  size_t bytes = s_i2s.readBytes(reinterpret_cast<char *>(stereo), frames * 4);
  return bytes / 4;
}

void ampEnable(bool on) {
#if AMP_EN >= 0
  digitalWrite(AMP_EN, on ? AMP_ON_LEVEL : AMP_OFF_LEVEL);
#endif
  s_amp = on;
}

bool ampOn() { return s_amp; }

} // namespace AudioHal
