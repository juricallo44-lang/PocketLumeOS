// Display — ST77922 panel + LVGL 8.3 port: PSRAM double draw buffers
// (2 x 320x120), 4-pixel x-alignment rounder, big-endian flush, touch indev,
// backlight PWM with fades, and measured flush statistics. UI task only.
#pragma once
#include <lvgl.h>
#include <stdint.h>

namespace Display {
struct Config {
  uint8_t initVariant;
  bool invert;
  bool bgr;
  bool byteSwap; // true: buffers are LV_COLOR_16_SWAP big-endian -> draw16bitBeRGBBitmap
};

bool begin(const Config &cfg);          // bus + panel init, screen cleared
void fillRaw(uint16_t rgb565);          // direct fill (boot / fatal screens)
void fatal(const char *title, const char *msg); // draws with Arduino_GFX, BL on
bool lvglBegin();                       // lv_init, buffers, display + touch drivers
lv_indev_t *touchIndev();

void backlightBegin();
void setBacklight(uint8_t pct);         // immediate, 0..100
void fadeBacklight(uint8_t pct, uint32_t ms);
uint8_t backlight();
void tick(uint32_t nowMs);              // fades + fps window (UI loop)
bool firstFrameFlushed();

void setInvert(bool on);
bool invert();
void setBGR(bool on);
bool bgr();
void setByteSwap(bool on);
bool byteSwap();
uint8_t initVariant();
const char *initVariantName(uint8_t v);

// statistics
uint32_t fps();             // completed frames during the last second
uint32_t lastFlushUs();     // duration of the last flush_cb
uint32_t maxFlushUs();
int64_t lastFrameDoneUs();  // esp_timer time when the last frame finished flushing
uint32_t frameCount();

// touch hooks
int64_t lastPressUs();      // esp_timer time of the last press edge seen in read_cb
uint32_t lastTouchMs();     // millis() of the latest touch sample (auto-lock)
void noteActivity();        // reset idle timer (e.g. on wake or button press)
bool touchPressed();        // true while a finger is currently down
void setScreenOff(bool off);
bool screenOff();
bool consumeWakeRequest();  // true once when a touch arrived while the screen was off
} // namespace Display
