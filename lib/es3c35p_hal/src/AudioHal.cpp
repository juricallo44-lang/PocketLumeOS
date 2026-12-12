#include "AudioHal.h"

#include <Arduino.h>
#include <ESP_I2S.h>
#ifdef DEVTOOLS
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/portmacro.h>
#endif

#include "board_pins.h"

namespace {
I2SClass s_i2s;
uint32_t s_rate = 0;
bool s_amp = false;
bool s_running = false;

#ifdef DEVTOOLS
// 512 KB PSRAM ring buffer (262,144 int16 samples ~= 5.9 s @ 44.1 kHz mono, 3.0 s stereo)
constexpr size_t kTapCapSamples = 262144;
portMUX_TYPE s_tapMux = portMUX_INITIALIZER_UNLOCKED;
int16_t *s_tapBuf = nullptr;
size_t s_tapHead = 0;
size_t s_tapTail = 0;
size_t s_tapCount = 0;
uint32_t s_tapRate = 0;
uint8_t s_tapCh = 1;
bool s_tapOn = false;

void tapPushFrames(const int16_t *stereo, size_t frames) {
  if (!s_tapOn || !s_tapBuf || !stereo || !frames) return;
  portENTER_CRITICAL(&s_tapMux);
  if (!s_tapOn || !s_tapBuf) {
    portEXIT_CRITICAL(&s_tapMux);
    return;
  }
  if (s_tapRate != s_rate) {
    // Rate changed (e.g. 16 kHz chimes -> 22.05 kHz drums -> 44.1 kHz music): reset ring cleanly
    s_tapHead = s_tapTail = s_tapCount = 0;
    s_tapRate = s_rate;
  }
  const uint8_t ch = s_tapCh;
  const size_t nSamples = frames * ch;
  if (nSamples >= kTapCapSamples) {
    s_tapHead = s_tapTail = s_tapCount = 0;
  } else if (s_tapCount + nSamples > kTapCapSamples) {
    size_t drop = (s_tapCount + nSamples) - kTapCapSamples;
    // Keep stereo channel alignment when dropping oldest samples
    if (ch == 2 && (drop & 1u)) ++drop;
    s_tapTail = (s_tapTail + drop) % kTapCapSamples;
    s_tapCount = (drop >= s_tapCount) ? 0 : (s_tapCount - drop);
  }
  if (ch == 1) {
    for (size_t i = 0; i < frames; ++i) {
      int32_t m = ((int32_t)stereo[i * 2] + (int32_t)stereo[i * 2 + 1]) >> 1;
      s_tapBuf[s_tapHead] = (int16_t)m;
      if (++s_tapHead >= kTapCapSamples) s_tapHead = 0;
    }
    s_tapCount += frames;
  } else {
    for (size_t i = 0; i < frames * 2; ++i) {
      s_tapBuf[s_tapHead] = stereo[i];
      if (++s_tapHead >= kTapCapSamples) s_tapHead = 0;
    }
    s_tapCount += frames * 2;
  }
  portEXIT_CRITICAL(&s_tapMux);
}
#endif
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
  size_t wroteFrames = bytes / 4;
#ifdef DEVTOOLS
  if (wroteFrames && s_tapOn) tapPushFrames(stereo, wroteFrames);
#endif
  return wroteFrames;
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

#ifdef DEVTOOLS
void usbTapEnable(bool on, uint8_t channels) {
  uint8_t ch = (channels == 2) ? 2 : 1;
  if (on) {
    int16_t *buf = s_tapBuf;
    if (!buf) {
      buf = static_cast<int16_t *>(
          heap_caps_malloc(kTapCapSamples * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    }
    portENTER_CRITICAL(&s_tapMux);
    s_tapBuf = buf;
    s_tapHead = s_tapTail = s_tapCount = 0;
    s_tapRate = s_rate;
    s_tapCh = ch;
    s_tapOn = (buf != nullptr);
    portEXIT_CRITICAL(&s_tapMux);
  } else {
    int16_t *old = nullptr;
    portENTER_CRITICAL(&s_tapMux);
    s_tapOn = false;
    s_tapHead = s_tapTail = s_tapCount = 0;
    old = s_tapBuf;
    s_tapBuf = nullptr;
    portEXIT_CRITICAL(&s_tapMux);
    if (old) heap_caps_free(old);
  }
}

bool usbTapEnabled() { return s_tapOn; }
uint8_t usbTapChannels() { return s_tapCh; }

size_t usbTapPop(int16_t *dst, size_t maxSamples, uint32_t &outRate, uint8_t &outCh) {
  if (!dst || !maxSamples) {
    outRate = s_rate;
    outCh = s_tapCh;
    return 0;
  }
  portENTER_CRITICAL(&s_tapMux);
  outRate = s_tapRate ? s_tapRate : s_rate;
  outCh = s_tapCh;
  if (!s_tapOn || !s_tapBuf || s_tapCount == 0) {
    portEXIT_CRITICAL(&s_tapMux);
    return 0;
  }
  size_t n = s_tapCount < maxSamples ? s_tapCount : maxSamples;
  if (outCh == 2 && (n & 1u)) --n;
  size_t first = kTapCapSamples - s_tapTail;
  if (first > n) first = n;
  memcpy(dst, s_tapBuf + s_tapTail, first * sizeof(int16_t));
  if (n > first) {
    memcpy(dst + first, s_tapBuf, (n - first) * sizeof(int16_t));
  }
  s_tapTail = (s_tapTail + n) % kTapCapSamples;
  s_tapCount -= n;
  portEXIT_CRITICAL(&s_tapMux);
  return n;
}
#endif

} // namespace AudioHal
