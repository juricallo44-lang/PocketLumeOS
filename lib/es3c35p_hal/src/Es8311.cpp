#include "Es8311.h"

#include <Arduino.h>

#include "I2CBus.h"
#include "board_pins.h"

namespace {
bool s_present = false;

bool wr(uint8_t reg, uint8_t v) {
  for (int i = 0; i < 3; ++i) {
    if (I2CBus::writeReg8(ES8311_ADDR, reg, v)) return true;
    vTaskDelay(1);
  }
  return false;
}

uint8_t rd(uint8_t reg) {
  uint8_t v = 0;
  for (int i = 0; i < 3; ++i) {
    if (I2CBus::readReg8(ES8311_ADDR, reg, v)) return v;
    vTaskDelay(1);
  }
  return 0;
}
} // namespace

namespace Es8311 {

bool chipId(uint8_t &id1, uint8_t &id2) {
#if !BOARD_HAS_ES8311 || ES8311_ADDR < 0
  id1 = id2 = 0;
  return false;
#else
  bool ok = I2CBus::readReg8(ES8311_ADDR, 0xFD, id1);
  ok = I2CBus::readReg8(ES8311_ADDR, 0xFE, id2) && ok;
  return ok;
#endif
}

bool begin() {
#if !BOARD_HAS_ES8311 || ES8311_ADDR < 0
  s_present = false;
  return false;
#else
  uint8_t a = 0, b = 0;
  if (!chipId(a, b)) {
    log_e("es8311: no response at 0x%02X", ES8311_ADDR);
    s_present = false;
    return false;
  }
  log_i("es8311: chip id %02X %02X (%s)", a, b, (a == 0x83 && b == 0x11) ? "ok" : "unexpected");
  s_present = true;
  bool ok = true;
  ok &= wr(0x45, 0x00);
  ok &= wr(0x01, 0x30);
  ok &= wr(0x02, 0x10);
  ok &= wr(0x02, 0x00);
  ok &= wr(0x03, 0x10);
  ok &= wr(0x16, 0x24);
  ok &= wr(0x04, 0x10);
  ok &= wr(0x05, 0x00);
  ok &= wr(0x0B, 0x00);
  ok &= wr(0x0C, 0x00);
  ok &= wr(0x10, 0x1F);
  ok &= wr(0x11, 0x7F);
  ok &= wr(0x00, 0x80); // power-on command
  ok &= wr(0x00, (uint8_t)(rd(0x00) & 0xBF)); // slave mode
  ok &= wr(0x01, 0x3F); // all clocks on, MCLK from MCLK pin, not inverted
  // Clock coefficients for MCLK = 256 x fs (identical for 8..48 kHz):
  // pre_div 1, pre_multi x1, adc_div 1, dac_div 1, fs_mode single,
  // lrck 0x00FF, bclk_div 4, adc/dac OSR 0x10.
  ok &= wr(0x02, (uint8_t)(rd(0x02) & 0x07));
  ok &= wr(0x05, 0x00);
  ok &= wr(0x03, (uint8_t)((rd(0x03) & 0x80) | 0x10));
  ok &= wr(0x04, (uint8_t)((rd(0x04) & 0x80) | 0x10));
  ok &= wr(0x07, (uint8_t)(rd(0x07) & 0xC0));
  ok &= wr(0x08, 0xFF);
  ok &= wr(0x06, (uint8_t)((rd(0x06) & 0xE0) | 0x03)); // bclk_div 4 -> 3, SCLK not inverted
  // Serial data port: I2S Philips, 16-bit (0x0C), both directions unmuted
  ok &= wr(0x09, 0x0C);
  ok &= wr(0x0A, 0x0C);
  ok &= wr(0x13, 0x10); // output to HP/line driver
  ok &= wr(0x1B, 0x0A);
  ok &= wr(0x1C, 0x6A); // ADC EQ bypass, DC offset cancel
  // start sequence
  ok &= wr(0x17, 0xBF); // ADC volume 0 dB
  ok &= wr(0x0E, 0x02); // analog PGA + ADC modulator on
  ok &= wr(0x12, 0x00); // DAC power up
  ok &= wr(0x14, 0x1A); // analog mic (MIC1P/N), PGA on
  ok &= wr(0x0D, 0x01); // analog power up
  ok &= wr(0x15, 0x40);
  ok &= wr(0x37, 0x08); // DAC EQ bypass
  ok &= wr(0x45, 0x00);
  ok &= setVolume(0);
  ok &= setMute(true);
  ok &= setMicGain(5);
  if (!ok) log_e("es8311: init had I2C errors");
  return ok;
#endif
}

bool present() { return s_present; }

bool setVolume(uint8_t pct) {
  if (!s_present) return false;
  if (pct > 100) pct = 100;
  // 0 -> 0x00 (-95.5 dB, silent); 1..100 -> 0x60 (-47.5 dB) .. 0xBF (0 dB),
  // linear in dB (0.5 dB per step) which tracks perceived loudness.
  uint32_t v = pct == 0 ? 0 : 0x60 + (uint32_t)pct * (0xBF - 0x60) / 100;
  return wr(0x32, (uint8_t)v);
}

bool setMute(bool mute) {
  if (!s_present) return false;
  uint8_t r = (uint8_t)(rd(0x31) & 0x9F);
  if (mute) r |= 0x60;
  return wr(0x31, r);
}

bool setMicGain(uint8_t step) {
  if (!s_present) return false;
  if (step > 7) step = 7;
  return wr(0x16, step);
}

bool powerDown() {
  if (!s_present) return false;
  bool ok = setMute(true);
  ok &= wr(0x32, 0x00);
  ok &= wr(0x17, 0x00);
  ok &= wr(0x0E, 0xFF);
  ok &= wr(0x12, 0x02);
  ok &= wr(0x14, 0x00);
  ok &= wr(0x0D, 0xFA);
  ok &= wr(0x15, 0x00);
  ok &= wr(0x02, 0x10);
  ok &= wr(0x00, 0x00);
  ok &= wr(0x00, 0x1F);
  ok &= wr(0x01, 0x30);
  ok &= wr(0x01, 0x00);
  ok &= wr(0x45, 0x01);
  return ok;
}

bool powerUp() { return begin(); }

} // namespace Es8311
