// ControlCenter — pull-down panel (320x380, rounded bottom) with toggles
// (Wi-Fi, LED, Do Not Disturb, Dark/Light), brightness and volume sliders,
// quick actions (Flashlight, Lock now, Timer +5 min, Calculator) and the
// notification list with "Clear all". Swipe up or tap outside to dismiss.
#pragma once
#include <stddef.h>

namespace ControlCenter {
struct MediaHooks {
  bool (*hasTrack)() = nullptr;
  bool (*playing)() = nullptr;
  void (*title)(char *out, size_t cap) = nullptr;
  void (*artist)(char *out, size_t cap) = nullptr;
  void (*prev)() = nullptr;
  void (*togglePlay)() = nullptr;
  void (*next)() = nullptr;
};

void setMediaHooks(const MediaHooks &hooks);
void open();
void close();
bool isOpen();
void refresh(); // notifications / toggles changed while open
} // namespace ControlCenter
