// AppBase / Intent / AppInfo — the contract between the shell and the apps.
#pragma once
#include <lvgl.h>
#include <stdint.h>

#include "EventBus.h"
#include "ServiceTypes.h"
#include "VectorIcons.h"

enum class AppId : uint8_t {
  Phone = 0, Messages, Weather, News, Clock, Calculator, Notes, Files, Calendar, Contacts, Mail, Browser,
  Maps, Tasks, Reminders, Journal, Shopping, Habits, Water, Breathe, Wallet, Books, Compass, Bookmarks,
  Convert, TipSplit, Percent, Password, Morse, Binary, Colors, Flashlight, Dice, Coin, Random, Multiply,
  MetroRun, Reaction, Game2048, Music, Photos, Camera, Settings, About, AiAssistant, AppStore, Games, Drums, BtRemote,
  Count
};
constexpr int kAppCount = (int)AppId::Count;
static_assert(kAppCount == 49, "PocketlumeOS ships exactly 49 apps");

struct Intent {
  const char *action = nullptr; // "dial", "thread", "compose", "open_url", "open_path", "create", "mecard", ...
  char str[256] = {0};
  int32_t i0 = 0;
};
Intent makeIntent(const char *action, const char *str = nullptr, int32_t i0 = 0);
bool intentIs(const Intent &in, const char *action);

class AppBase {
public:
  virtual ~AppBase() = default;
  virtual AppId id() const = 0;
  virtual const char *title() const = 0;
  virtual void onCreate(lv_obj_t *root, const Intent &in) = 0; // build UI in root (320x432)
  virtual void onResume() {}
  virtual void onPause() {}
  virtual void onDestroy() {}
  virtual bool onBack() { return false; } // true = handled internally
  virtual void onEvent(const UiEvent &) {}
  virtual void onIntent(const Intent &) {}
  // Theme switched. Shared styles update by themselves; return true if the app
  // also refreshed its own baked colours, false to let the shell recreate it
  // (onPause/onDestroy save state first).
  virtual bool onThemeChanged() { return false; }

protected:
  // network GET/POST whose result is routed back to this app's onEvent (NetResult)
  uint32_t netGet(const char *url, ParseKind kind, uint32_t maxBytes = 64 * 1024);
  uint32_t netGetAuth(const char *url, const char *authName, const char *authVal, ParseKind kind,
                      uint32_t maxBytes = 64 * 1024, uint32_t timeoutMs = 15000);
  uint32_t netPostJson(const char *url, const char *authName, const char *authVal, const char *jsonBody,
                       uint32_t maxBytes = 64 * 1024, uint32_t timeoutMs = 30000);
  uint32_t ping(const char *host);
  void track(uint32_t requestId); // route any other request id (fs jobs, mail) to this app
};

struct AppInfo {
  AppId id;
  const char *name;
  IconId icon;
  const char *desc;          // long-press info toast
  AppBase *(*factory)();
};
