// TouchDriver — capacitive touch over the shared I2C bus. The ES3C35P uses a
// Sitronix ST7123 at 0x55 (16-bit register addresses). Other register maps
// stay as fallbacks: a map is rejected after TOUCH_INVALID_LIMIT consecutive
// invalid reads (out-of-range coordinates, impossible counts, or, on the
// 8-bit maps, INT asserted with zero valid points) and the next one is tried.
// After two full rounds without a valid touch it stops switching and stays on
// the preferred map.
#pragma once
#include <stdint.h>

struct TouchPoint {
  int16_t x;
  int16_t y;
  uint8_t id;
};

namespace TouchDriver {
constexpr int kMaxPoints = 2;
constexpr int kMapCount = 5;

void resetPulse();                 // setup()-time: RST high 10 ms, low 100 ms, high, wait 200 ms
bool begin(uint8_t preferredMap);  // probes 0x55 then 0x38, applies the map
bool present();
uint8_t address();
uint8_t mapIndex();
const char *mapName(uint8_t idx);
void setTransform(bool swapXY, bool invertX, bool invertY);
void getTransform(bool &swapXY, bool &invertX, bool &invertY);
// Affine correction applied after the orientation transform (Settings >
// Display > Touch calibration): x' = m0*x + m1*y + m2, y' = m3*x + m4*y + m5.
// nullptr clears it. setCalibrationEnabled(false) reports uncorrected points
// while the calibration screen collects taps. UI task (the LVGL input read).
void setCalibration(const float *m6);
bool getCalibration(float *m6); // false when none is set
void setCalibrationEnabled(bool on);
bool intAsserted();
// Reads up to kMaxPoints; returns count (0 = released). Skips the bus while
// INT is idle, but still polls every 50 ms so pulse-mode controllers work.
int read(TouchPoint *pts);
// Last points reported by read() (UI-thread consumers such as diagnostics).
int lastPoints(TouchPoint *pts);
bool mapValidated();               // at least one valid point seen on this map
bool consumeMapChanged(uint8_t &newMap); // true once after a validated map switch
// Diagnostics
int chipIdString(char *out, int cap);
bool rawDump(uint8_t startReg, uint8_t *buf16);
uint32_t readCount();
uint32_t invalidCount();
uint32_t mapSwitches();
bool intEverLow();
} // namespace TouchDriver
