#include "TouchDriver.h"

#include <Arduino.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "I2CBus.h"
#include "board_pins.h"

namespace {
enum MapKind : uint8_t { kSt7123 = 0, kFocalTech = 1, kSitronix = 2, kGt911 = 3, kAxs15231b = 4 };
const char *const kMapNames[TouchDriver::kMapCount] = {
    "Sitronix ST7123", "FocalTech FT5x/FT6x", "Sitronix ST16xx", "Goodix GT911", "AXS15231B"};
bool s_xptMode = false;

// ST7123: 16-bit register addresses. 0x0010 = touch info, 0x0014 = point
// records of 7 bytes (byte 0 bit 7 = valid, x/y are 14-bit big-endian).
constexpr uint16_t kSt7123Info = 0x0010;
constexpr int kSt7123PointOffset = 4; // 0x0014 - 0x0010
constexpr int kSt7123Stride = 7;
constexpr int kSt7123Slack = 2;       // the controller reports up to 320 / 480
constexpr int kSt7123MaxSlots = 10;
// The controller only releases a report (and INT) once the whole table up to
// its last slot has been read; reading fewer slots freezes the first touch.
uint8_t s_stSlots = 5;

uint8_t s_addr = 0;
uint8_t s_map = 0;
uint8_t s_preferred = 0;
bool s_settled = false; // every map failed twice: keep the preferred one
bool s_present = false;
bool s_swap = TOUCH_SWAP_XY, s_invX = TOUCH_INVERT_X, s_invY = TOUCH_INVERT_Y;
bool s_hasCal = false;
bool s_calOn = true;
float s_cal[6] = {1, 0, 0, 0, 1, 0};
int s_invalidRun = 0;
bool s_validated = false;
bool s_mapChanged = false;
uint32_t s_reads = 0, s_invalid = 0, s_switches = 0;
bool s_intEverLow = false;
uint32_t s_lastBusMs = 0;
int s_lastCount = 0;
TouchPoint s_last[TouchDriver::kMaxPoints];

void applyMapSetup() {
  if (s_map == kSt7123) {
    uint8_t slots = 0;
    if (I2CBus::readRegs16(s_addr, 0x0009, &slots, 1) && slots >= 1 && slots <= kSt7123MaxSlots) s_stSlots = slots;
  }
  if (s_map == kFocalTech) {
    // G_MODE = polling: INT stays low for as long as a finger is down.
    I2CBus::writeReg8(s_addr, 0xA4, 0x00);
  }
}

void transform(TouchPoint &p) {
  int x = p.x, y = p.y;
  if (s_swap) {
    // raw axes are swapped: map the 480 axis onto y
    int t = x;
    x = y * LCD_WIDTH / LCD_HEIGHT;
    y = t * LCD_HEIGHT / LCD_WIDTH;
  }
  if (s_invX) x = LCD_WIDTH - 1 - x;
  if (s_invY) y = LCD_HEIGHT - 1 - y;
  if (s_hasCal && s_calOn) {
    float fx = s_cal[0] * x + s_cal[1] * y + s_cal[2];
    float fy = s_cal[3] * x + s_cal[4] * y + s_cal[5];
    x = (int)lrintf(fx);
    y = (int)lrintf(fy);
  }
  if (x < 0) x = 0;
  if (y < 0) y = 0;
  if (x >= LCD_WIDTH) x = LCD_WIDTH - 1;
  if (y >= LCD_HEIGHT) y = LCD_HEIGHT - 1;
  p.x = (int16_t)x;
  p.y = (int16_t)y;
}

bool inRange(int x, int y) {
  int maxX = s_swap ? LCD_HEIGHT : LCD_WIDTH;
  int maxY = s_swap ? LCD_WIDTH : LCD_HEIGHT;
  return x >= 0 && y >= 0 && x < maxX && y < maxY;
}

// returns -1 = invalid frame, else number of points
int readFocal(TouchPoint *pts) {
  uint8_t b[13];
  if (!I2CBus::readRegs(s_addr, 0x02, b, sizeof(b))) return -2;
  int count = b[0] & 0x0F;
  if (count > 5) return -1;
  int n = 0;
  for (int i = 0; i < count && i < TouchDriver::kMaxPoints; ++i) {
    const uint8_t *p = &b[1 + i * 6];
    int x = ((p[0] & 0x0F) << 8) | p[1];
    int y = ((p[2] & 0x0F) << 8) | p[3];
    if (!inRange(x, y)) return -1;
    pts[n].x = (int16_t)x;
    pts[n].y = (int16_t)y;
    pts[n].id = (uint8_t)(p[2] >> 4);
    ++n;
  }
  return n;
}

#ifdef TOUCH_DEBUG
uint8_t g_dbgRaw[18];
uint32_t g_dbgOk = 0, g_dbgCalls = 0, g_dbgLog = 0;
#endif

int readSt7123(TouchPoint *pts) {
#ifdef TOUCH_DEBUG
  ++g_dbgCalls;
#endif
  uint8_t b[kSt7123PointOffset + kSt7123Stride * kSt7123MaxSlots];
  const size_t len = kSt7123PointOffset + kSt7123Stride * (size_t)s_stSlots;
  if (!I2CBus::readRegs16(s_addr, kSt7123Info, b, len)) return -2;
#ifdef TOUCH_DEBUG
  memcpy(g_dbgRaw, b, sizeof(g_dbgRaw));
  ++g_dbgOk;
#endif
  int n = 0;
  for (int i = 0; i < s_stSlots && n < TouchDriver::kMaxPoints; ++i) {
    const uint8_t *p = &b[kSt7123PointOffset + i * kSt7123Stride];
    if (!(p[0] & 0x80)) continue;
    int x = ((p[0] & 0x3F) << 8) | p[1];
    int y = ((p[2] & 0x3F) << 8) | p[3];
    if (x >= LCD_WIDTH && x < LCD_WIDTH + kSt7123Slack) x = LCD_WIDTH - 1;
    if (y >= LCD_HEIGHT && y < LCD_HEIGHT + kSt7123Slack) y = LCD_HEIGHT - 1;
    if (!inRange(x, y)) return -1;
    pts[n].x = (int16_t)x;
    pts[n].y = (int16_t)y;
    pts[n].id = (uint8_t)i;
    ++n;
  }
  return n;
}

int readSitronix(TouchPoint *pts) {
  uint8_t b[8];
  if (!I2CBus::readRegs(s_addr, 0x12, b, sizeof(b))) return -2;
  int n = 0;
  for (int i = 0; i < TouchDriver::kMaxPoints; ++i) {
    const uint8_t *p = &b[i * 4];
    if (!(p[0] & 0x80)) continue;
    int x = ((p[0] & 0x70) << 4) | p[1];
    int y = ((p[0] & 0x07) << 8) | p[2];
    if (!inRange(x, y)) return -1;
    pts[n].x = (int16_t)x;
    pts[n].y = (int16_t)y;
    pts[n].id = (uint8_t)i;
    ++n;
  }
  return n;
}

int readGt911(TouchPoint *pts) {
  uint8_t st = 0;
  if (!I2CBus::readRegs16(s_addr, 0x814E, &st, 1)) return -2;
  if (!(st & 0x80)) return s_lastCount; // buffer not updated yet: keep last state
  int count = st & 0x0F;
  if (count > 5) {
    I2CBus::writeReg16(s_addr, 0x814E, 0);
    return -1;
  }
  int n = 0;
  if (count > 0) {
    int toRead = count < TouchDriver::kMaxPoints ? count : TouchDriver::kMaxPoints;
    uint8_t b[8 * TouchDriver::kMaxPoints];
    if (!I2CBus::readRegs16(s_addr, 0x814F, b, (size_t)toRead * 8)) {
      I2CBus::writeReg16(s_addr, 0x814E, 0);
      return -2;
    }
    for (int i = 0; i < toRead; ++i) {
      const uint8_t *p = &b[i * 8];
      int x = p[1] | (p[2] << 8);
      int y = p[3] | (p[4] << 8);
      if (!inRange(x, y)) {
        I2CBus::writeReg16(s_addr, 0x814E, 0);
        return -1;
      }
      pts[n].x = (int16_t)x;
      pts[n].y = (int16_t)y;
      pts[n].id = p[0];
      ++n;
    }
  }
  I2CBus::writeReg16(s_addr, 0x814E, 0);
  return n;
}

int readAxs15231b(TouchPoint *pts) {
  static const uint8_t kCmd[8] = {0xB5, 0xAB, 0xA5, 0x5A, 0x00, 0x00, 0x00, 0x08};
  uint8_t b[8] = {};
  if (!I2CBus::writeRead(s_addr, kCmd, sizeof(kCmd), b, sizeof(b))) return -2;
  if (b[0] != 0x00) return 0; // gesture byte != 0 or idle
  int count = b[1];
  if (count == 0) return 0;
  if (count > 5) return -1;
  int x = ((b[2] & 0x0F) << 8) | b[3];
  int y = ((b[4] & 0x0F) << 8) | b[5];
  if (!inRange(x, y)) return -1;
  pts[0].x = (int16_t)x;
  pts[0].y = (int16_t)y;
  pts[0].id = 0;
  return 1;
}

#if TOUCH_XPT2046_CS >= 0
uint16_t xptTransfer(uint8_t cmd) {
  digitalWrite(TOUCH_XPT2046_CS, LOW);
  for (int i = 7; i >= 0; --i) {
    digitalWrite(TOUCH_XPT2046_MOSI, (cmd >> i) & 1);
    digitalWrite(TOUCH_XPT2046_CLK, HIGH);
    delayMicroseconds(1);
    digitalWrite(TOUCH_XPT2046_CLK, LOW);
    delayMicroseconds(1);
  }
  uint16_t val = 0;
  for (int i = 0; i < 12; ++i) {
    digitalWrite(TOUCH_XPT2046_CLK, HIGH);
    delayMicroseconds(1);
    val = (uint16_t)((val << 1) | (digitalRead(TOUCH_XPT2046_MISO) ? 1 : 0));
    digitalWrite(TOUCH_XPT2046_CLK, LOW);
    delayMicroseconds(1);
  }
  digitalWrite(TOUCH_XPT2046_CS, HIGH);
  return val;
}

int readXpt2046(TouchPoint *pts) {
  if (TOUCH_INT >= 0 && digitalRead(TOUCH_INT) != LOW) return 0;
  uint16_t z1 = xptTransfer(0xB1);
  if (z1 < 120) return 0;
  uint32_t sx = 0, sy = 0;
  for (int i = 0; i < 4; ++i) {
    sx += xptTransfer(0xD1);
    sy += xptTransfer(0x91);
  }
  int rx = (int)(sx / 4);
  int ry = (int)(sy / 4);
  // Typical 12-bit XPT2046 span 200..3900; fine-tunable via Settings > Touch calibration
  int x = (rx - 200) * LCD_WIDTH / 3700;
  int y = (ry - 200) * LCD_HEIGHT / 3700;
  if (x < 0) x = 0;
  if (x >= LCD_WIDTH) x = LCD_WIDTH - 1;
  if (y < 0) y = 0;
  if (y >= LCD_HEIGHT) y = LCD_HEIGHT - 1;
  pts[0].x = (int16_t)x;
  pts[0].y = (int16_t)y;
  pts[0].id = 0;
  return 1;
}
#endif

void dumpAndSwitch() {
  uint8_t raw[16] = {0};
  if (s_map == kSt7123) I2CBus::readRegs16(s_addr, kSt7123Info, raw, sizeof(raw));
  else I2CBus::readRegs(s_addr, 0x00, raw, sizeof(raw));
  char line[64];
  int k = 0;
  for (int i = 0; i < 16; ++i) k += snprintf(line + k, sizeof(line) - k, "%02X ", raw[i]);
  log_w("touch: map '%s' rejected after %d invalid reads; regs: %s", kMapNames[s_map], TOUCH_INVALID_LIMIT, line);
  s_invalidRun = 0;
  s_validated = false;
  if (++s_switches >= 2 * TouchDriver::kMapCount) {
    s_settled = true;
    s_map = s_preferred;
    applyMapSetup();
    log_w("touch: no map produced a valid touch; staying on '%s' (see About & Help > Hardware)", kMapNames[s_map]);
    return;
  }
  s_map = (uint8_t)((s_map + 1) % TouchDriver::kMapCount);
  applyMapSetup();
  log_w("touch: switching to map '%s'", kMapNames[s_map]);
}
} // namespace

namespace TouchDriver {

void resetPulse() {
#if TOUCH_INT >= 0
  pinMode(TOUCH_INT, INPUT_PULLUP);
#endif
#if TOUCH_RST >= 0
  pinMode(TOUCH_RST, OUTPUT);
  digitalWrite(TOUCH_RST, HIGH);
  delay(10);
  digitalWrite(TOUCH_RST, LOW);
  delay(100);
  digitalWrite(TOUCH_RST, HIGH);
  delay(200);
#endif
}

bool begin(uint8_t preferredMap) {
  s_map = preferredMap < kMapCount ? preferredMap : 0;
  s_preferred = s_map;
  s_xptMode = false;
  if (TOUCH_ADDR_PRIMARY > 0 && I2CBus::probe(TOUCH_ADDR_PRIMARY)) {
    s_addr = TOUCH_ADDR_PRIMARY;
  } else if (TOUCH_ADDR_FALLBACK > 0 && I2CBus::probe(TOUCH_ADDR_FALLBACK)) {
    s_addr = TOUCH_ADDR_FALLBACK;
  } else {
#if TOUCH_XPT2046_CS >= 0
    pinMode(TOUCH_XPT2046_CS, OUTPUT);
    digitalWrite(TOUCH_XPT2046_CS, HIGH);
    pinMode(TOUCH_XPT2046_CLK, OUTPUT);
    pinMode(TOUCH_XPT2046_MOSI, OUTPUT);
    pinMode(TOUCH_XPT2046_MISO, INPUT);
    s_xptMode = true;
    s_present = true;
    s_validated = true;
    log_i("touch: XPT2046 resistive SPI enabled on CS=%d", TOUCH_XPT2046_CS);
    return true;
#else
    s_present = false;
    log_e("touch: no controller at 0x%02X or 0x%02X", TOUCH_ADDR_PRIMARY, TOUCH_ADDR_FALLBACK);
    return false;
#endif
  }
  s_present = true;
  applyMapSetup();
  char id[96];
  chipIdString(id, sizeof(id));
  log_i("touch: addr 0x%02X map '%s' id %s", s_addr, kMapNames[s_map], id);
  return true;
}

bool present() { return s_present; }
uint8_t address() { return s_addr; }
uint8_t mapIndex() { return s_map; }
const char *mapName(uint8_t idx) { return idx < kMapCount ? kMapNames[idx] : "?"; }

void setTransform(bool swapXY, bool invertX, bool invertY) {
  s_swap = swapXY;
  s_invX = invertX;
  s_invY = invertY;
}

void getTransform(bool &swapXY, bool &invertX, bool &invertY) {
  swapXY = s_swap;
  invertX = s_invX;
  invertY = s_invY;
}

void setCalibration(const float *m6) {
  s_hasCal = m6 != nullptr;
  if (m6) memcpy(s_cal, m6, sizeof(s_cal));
}

bool getCalibration(float *m6) {
  if (s_hasCal) memcpy(m6, s_cal, sizeof(s_cal));
  return s_hasCal;
}

void setCalibrationEnabled(bool on) { s_calOn = on; }

bool intAsserted() {
#if TOUCH_INT >= 0
  return digitalRead(TOUCH_INT) == LOW;
#else
  return true; // polling mode when no INT pin is wired
#endif
}

int read(TouchPoint *pts) {
  if (!s_present) return 0;
#if TOUCH_XPT2046_CS >= 0
  if (s_xptMode) {
    TouchPoint raw[kMaxPoints];
    int n = readXpt2046(raw);
    for (int i = 0; i < n; ++i) {
      transform(raw[i]);
      pts[i] = raw[i];
      s_last[i] = raw[i];
    }
    s_lastCount = n;
    return n;
  }
#endif
  bool asserted = intAsserted();
  if (asserted) s_intEverLow = true;
  uint32_t now = millis();
  if (!asserted && s_lastCount == 0 && (now - s_lastBusMs) < 50) return 0;
  s_lastBusMs = now;
  ++s_reads;
  TouchPoint raw[kMaxPoints];
  int n = 0;
  switch (s_map) {
    case kSt7123: n = readSt7123(raw); break;
    case kFocalTech: n = readFocal(raw); break;
    case kSitronix: n = readSitronix(raw); break;
    case kGt911: n = readGt911(raw); break;
    case kAxs15231b: n = readAxs15231b(raw); break;
    default: n = readFocal(raw); break;
  }
#ifdef TOUCH_DEBUG
  if (now - g_dbgLog >= 1000 || n > 0) {
    g_dbgLog = now;
    char line[3 * sizeof(g_dbgRaw) + 1];
    for (size_t i = 0; i < sizeof(g_dbgRaw); ++i) snprintf(line + 3 * i, 4, "%02X ", g_dbgRaw[i]);
    log_i("touchdbg map=%u n=%d calls=%lu ok=%lu i2cErr=%lu i2cTo=%lu INT=%d raw=%s", s_map, n,
          (unsigned long)g_dbgCalls, (unsigned long)g_dbgOk, (unsigned long)I2CBus::errorCount(),
          (unsigned long)I2CBus::timeoutCount(), digitalRead(TOUCH_INT), line);
  }
#endif
  if (n == -2) return s_lastCount; // bus busy/timeout: keep previous state for this poll
  // Only level-mode 8-bit maps count empty reads while INT is low as invalid.
  bool emptyWhileAsserted = (TOUCH_INT >= 0) && (s_map == kFocalTech || s_map == kSitronix) && asserted && n == 0 && !s_validated;
  bool invalid = (n < 0) || emptyWhileAsserted;
  if (invalid) {
    ++s_invalid;
    if (!s_settled && ++s_invalidRun >= TOUCH_INVALID_LIMIT) dumpAndSwitch();
    s_lastCount = 0;
    return 0;
  }
  if (n > 0) {
    s_invalidRun = 0;
    if (!s_validated) {
      s_validated = true;
      s_mapChanged = true;
    }
  }
  for (int i = 0; i < n; ++i) {
    transform(raw[i]);
    pts[i] = raw[i];
    s_last[i] = raw[i];
  }
  s_lastCount = n;
  return n;
}

int lastPoints(TouchPoint *pts) {
  for (int i = 0; i < s_lastCount; ++i) pts[i] = s_last[i];
  return s_lastCount;
}

bool mapValidated() { return s_validated; }

bool consumeMapChanged(uint8_t &newMap) {
  if (!s_mapChanged) return false;
  s_mapChanged = false;
  newMap = s_map;
  return true;
}

int chipIdString(char *out, int cap) {
  if (!s_present) return snprintf(out, cap, "not detected");
  if (s_xptMode) return snprintf(out, cap, "XPT2046 resistive SPI");
  if (s_map == kSt7123) {
    uint8_t st = 0, maxp = 0;
    I2CBus::readRegs16(s_addr, 0x0001, &st, 1);
    I2CBus::readRegs16(s_addr, 0x0009, &maxp, 1);
    return snprintf(out, cap, "status=%02X max points=%u", st, maxp);
  }
  if (s_map == kGt911) {
    uint8_t id[4] = {};
    I2CBus::readRegs16(s_addr, 0x8140, id, 4);
    return snprintf(out, cap, "GT%.4s", reinterpret_cast<const char *>(id));
  }
  if (s_map == kAxs15231b) {
    return snprintf(out, cap, "AXS15231B I2C 0x%02X", s_addr);
  }
  if (s_map == kFocalTech) {
    uint8_t a3 = 0, a8 = 0, a6 = 0;
    I2CBus::readReg8(s_addr, 0xA3, a3);
    I2CBus::readReg8(s_addr, 0xA8, a8);
    I2CBus::readReg8(s_addr, 0xA6, a6);
    return snprintf(out, cap, "A3=%02X A8=%02X A6=%02X", a3, a8, a6);
  }
  uint8_t r[7] = {0};
  I2CBus::readRegs(s_addr, 0x00, r, sizeof(r));
  int xres = ((r[4] & 0x70) << 4) | r[5];
  int yres = ((r[4] & 0x07) << 8) | r[6];
  return snprintf(out, cap, "FW=%02X ST=%02X RES=%dx%d", r[0], r[1], xres, yres);
}

bool rawDump(uint8_t startReg, uint8_t *buf16) {
  if (s_map == kSt7123) return I2CBus::readRegs16(s_addr, (uint16_t)(kSt7123Info + startReg), buf16, 16);
  return I2CBus::readRegs(s_addr, startReg, buf16, 16);
}

uint32_t readCount() { return s_reads; }
uint32_t invalidCount() { return s_invalid; }
uint32_t mapSwitches() { return s_switches; }
bool intEverLow() { return s_intEverLow; }

} // namespace TouchDriver
