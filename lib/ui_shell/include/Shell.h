// Shell — owner of the UI task (Core 1). Shows the splash, builds the
// status bar, launcher, home bar, toasts, keyboard, lock screen and overlays,
// then runs the loop: lv_timer_handler, drain the UI queue (system events
// handled here, the rest routed by AppManager), wake/dim handling, task
// watchdog feed and the heartbeat the daemon reports in About.
#pragma once
#include <stdint.h>

#include "AppBase.h"

namespace Shell {
struct Config {
  const AppInfo *apps;
  int appCount;
};
void uiTask(void *config);   // FreeRTOS entry; config points to a static Config
void applyTheme(uint8_t idx); // live theme switch + persist
void lockNow();
bool locked();
void wake();                  // screen on at the user brightness
void sleepScreen();           // backlight off (touch wakes)
void powerOffDeepSleep();     // true ESP32 deep sleep (BOOT button wakes)
} // namespace Shell
