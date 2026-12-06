// Settings — NVS (Preferences) backed configuration. The `sys` namespace is
// cached in a SysSettings struct; other namespaces use the typed helpers.
// All access is serialised by the SettingsMutex.
#pragma once
#include <stddef.h>
#include <stdint.h>

struct SysSettings {
  uint8_t theme = 0;        // 0 Obsidian, 1 Ember, 2 Light, 3 Neon
  uint8_t bright = 80;      // 5..100
  uint16_t autolock = 60;   // seconds, 0 = never
  char tz[64] = "CET-1CEST,M3.5.0,M10.5.0/3";
  char tzName[32] = "Europe/Tirane";
  bool h24 = true;
  uint8_t vol = 60;
  uint8_t alarmvol = 80;
  bool clicks = true;
  bool ledOn = true;
  uint8_t ledBr = 40;
  uint8_t tempUnit = 0;     // 0 C, 1 F
  char ntp[48] = "pool.ntp.org";
  char nick[17] = "Pocketlume";
  bool pinOn = false;
  uint8_t pinSalt[16] = {0};
  uint8_t pinHash[32] = {0};
  bool onboarded = false;
  bool dnd = false;
  bool wifiOn = true;
  bool waterRemind = false;
  // hardware knobs (defaults from board_pins.h; set from About & Help)
  uint8_t lcdVar = 0;
  bool inv = true;
  bool bgr = false;
  bool swap = true;
  uint8_t tmap = 0;
  bool tswap = false;
  bool tinvx = false;
  bool tinvy = false;
  uint8_t ledOrder = 5;
  uint8_t currency = 0;     // Wallet currency symbol index
};

namespace Settings {
void begin();
SysSettings get();                    // copy
template <typename F> void update(F fn); // mutate + persist the sys namespace
void saveSys(const SysSettings &s);

int32_t getInt(const char *ns, const char *key, int32_t def);
void setInt(const char *ns, const char *key, int32_t v);
bool getStr(const char *ns, const char *key, char *out, size_t cap, const char *def);
void setStr(const char *ns, const char *key, const char *v);
size_t getBlob(const char *ns, const char *key, void *out, size_t cap);
void setBlob(const char *ns, const char *key, const void *data, size_t len);
float getFloat(const char *ns, const char *key, float def);
void setFloat(const char *ns, const char *key, float v);
void remove(const char *ns, const char *key);
void eraseAll();                      // NVS erase (factory reset of settings)

// PIN helpers (SHA-256(salt || pin))
void setPin(const char *pin4);
void clearPin();
bool checkPin(const char *pin4);
} // namespace Settings

namespace SettingsDetail {
SysSettings &cache();
void lock();
void unlock();
} // namespace SettingsDetail

template <typename F> void Settings::update(F fn) {
  SettingsDetail::lock();
  fn(SettingsDetail::cache());
  SysSettings copy = SettingsDetail::cache();
  SettingsDetail::unlock();
  saveSys(copy);
}
