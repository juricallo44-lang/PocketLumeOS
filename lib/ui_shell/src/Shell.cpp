#include "Shell.h"

#include <Arduino.h>
#include <driver/rtc_io.h>
#include <esp_sleep.h>
#include <esp_task_wdt.h>
#include <esp_wifi.h>
#include <lvgl.h>
#include <stdio.h>
#include <string.h>

#include "AppManager.h"
#include "AudioService.h"
#include "CameraLink.h"
#include "ChatService.h"
#include "ControlCenter.h"
#include "Daemon.h"
#include "Display.h"
#include "HomeBar.h"
#include "Keyboard.h"
#include "Launcher.h"
#include "LedHal.h"
#include "LedService.h"
#include "board_pins.h"
#include "LockScreen.h"
#include "Log.h"
#include "MessageStores.h"
#include "Notifications.h"
#include "Onboarding.h"
#include "Overlays.h"
#include "Power.h"
#include "Settings.h"
#include "SipService.h"
#include "Stores.h"
#include "StatusBar.h"
#include "StressTest.h"
#include "SystemState.h"
#include "Theme.h"
#include "TimeService.h"
#include "Toast.h"
#include "VectorIcons.h"
#include "Widgets.h"
#include "os_logic/sip.h"

namespace {
constexpr uint32_t kSplashMs = 600;
constexpr uint32_t kWdtTimeoutMs = 8000;
constexpr int kMaxEventsPerLoop = 12;

lv_obj_t *s_screen = nullptr;
lv_obj_t *s_splash = nullptr;
bool s_locked = false;
bool s_dimmed = false;
uint32_t s_dimTouch = 0;
bool s_callBypass = false; // call accepted from the lock screen: relock when it ends
bool s_sipAwake = false;   // keepAwake held while a SIP call rings or runs
uint32_t s_lastRefresh = 0;

// ---------------------------------------------------------------- camera node pairing prompt
// Shown from any screen; waits while locked or while a call/alarm overlay or
// another dialog is up, and comes back if it was closed without an answer.
constexpr uint32_t kPairPromptMaxAgeMs = 120000;
CameraLink::PairPrompt s_camPair;
bool s_camPairPending = false; // waiting to be shown
bool s_camPairShowing = false;
uint32_t s_camPairAt = 0;

void camPairAnswer(void *, int idx) {
  s_camPairShowing = false;
  if (idx < 0) { // closed by home, lock or an app change: ask again later
    s_camPairPending = true;
    return;
  }
  CameraLink::pairReply(s_camPair.mac, idx == 1);
}

void camPairTick(uint32_t now) {
  if (!s_camPairPending || s_camPairShowing) return;
  if (now - s_camPairAt > kPairPromptMaxAgeMs) { // the node has moved on
    s_camPairPending = false;
    return;
  }
  if (s_locked || Display::screenOff() || Overlays::active() || Onboarding::active() || Ui::modalOpen()) return;
  s_camPairPending = false;
  s_camPairShowing = true;
  char text[96];
  snprintf(text, sizeof(text), "Camera node %s wants to connect.", s_camPair.name[0] ? s_camPair.name : "");
  Ui::choice("Camera node", text, "Allow", "Deny", camPairAnswer, nullptr);
}

// ---------------------------------------------------------------- splash (logo from primitives)
void buildSplash() {
  s_splash = lv_obj_create(lv_layer_sys());
  lv_obj_remove_style_all(s_splash);
  lv_obj_add_style(s_splash, Theme::screen(), 0);
  lv_obj_set_size(s_splash, 320, 480);
  lv_obj_clear_flag(s_splash, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t *tile = lv_obj_create(s_splash);
  lv_obj_remove_style_all(tile);
  lv_obj_add_style(tile, Theme::accent(), 0);
  lv_obj_set_style_radius(tile, 30, 0);
  lv_obj_set_size(tile, 112, 112);
  lv_obj_align(tile, LV_ALIGN_CENTER, 0, -50);
  // faceted gem: outline + two facet lines in ink colour
  static const lv_point_t kOutline[] = {{28, 0}, {56, 0}, {78, 26}, {42, 76}, {6, 26}, {28, 0}};
  static const lv_point_t kFacetA[] = {{6, 26}, {78, 26}};
  static const lv_point_t kFacetB[] = {{28, 0}, {36, 26}, {42, 76}, {48, 26}, {56, 0}};
  const lv_point_t *pts[] = {kOutline, kFacetA, kFacetB};
  const uint16_t cnt[] = {6, 2, 5};
  lv_obj_t *gem = Ui::plain(tile);
  lv_obj_set_size(gem, 84, 78);
  lv_obj_align(gem, LV_ALIGN_CENTER, 0, 2);
  for (int i = 0; i < 3; ++i) {
    lv_obj_t *ln = lv_line_create(gem);
    lv_line_set_points(ln, pts[i], cnt[i]);
    lv_obj_set_style_line_width(ln, i == 0 ? 5 : 3, 0);
    lv_obj_set_style_line_rounded(ln, true, 0);
    lv_obj_set_style_line_color(ln, Theme::pal().ink, 0);
  }
  lv_obj_t *name = lv_label_create(s_splash);
  lv_obj_add_style(name, Theme::big(), 0);
  lv_label_set_text(name, "PocketlumeOS");
  lv_obj_align(name, LV_ALIGN_CENTER, 0, 40);
  lv_obj_t *ver = lv_label_create(s_splash);
  lv_obj_add_style(ver, Theme::small(), 0);
  lv_label_set_text(ver, "pocket smartphone OS");
  lv_obj_align(ver, LV_ALIGN_CENTER, 0, 72);
}

// ---------------------------------------------------------------- watchdog
void wdtBegin() {
  esp_task_wdt_config_t cfg = {};
  cfg.timeout_ms = kWdtTimeoutMs;
  cfg.idle_core_mask = 0;
  cfg.trigger_panic = true;
  // the framework starts the TWDT at boot (CONFIG_ESP_TASK_WDT_INIT), so
  // reconfigure it; init only if a build ever comes up without it
  if (esp_task_wdt_reconfigure(&cfg) != ESP_OK) esp_task_wdt_init(&cfg);
  esp_task_wdt_add(nullptr);
}

void feed() {
  esp_task_wdt_reset();
  Daemon::setUiHeartbeat();
}

void updateCallIsland();
void sipPeerLabel(const char *uri, const char *peerName, char *out, size_t cap);

// ---------------------------------------------------------------- chrome hooks for AppManager
void showHome(bool visible) {
  Launcher::setVisible(visible);
  updateCallIsland();
}

void setChrome(bool visible) {
  StatusBar::setVisible(visible);
  HomeBar::setVisible(visible && !s_callBypass, visible && !s_callBypass);
  updateCallIsland();
}

void onUnlocked() {
  s_locked = false;
  Daemon::setLocked(false);
  AppManager::resumeCurrent();
  Launcher::refresh();
  updateCallIsland();
}

void onCallAccepted(bool sip) {
  if (s_locked) {
    // answer over the lock screen: the call UI shows, navigation stays locked
    s_callBypass = true;
    LockScreen::hide();
    HomeBar::setVisible(false, false);
  }
  AppManager::launch(AppId::Phone, makeIntent(sip ? "sip_call" : "call"));
  updateCallIsland();
}

void onPillTapped(bool sip) {
  if (s_locked) return;
  AppManager::launch(AppId::Phone, makeIntent(sip ? "sip_call" : "call"));
  updateCallIsland();
}

void endCallBypass() {
  if (!s_callBypass) return;
  s_callBypass = false;
  HomeBar::setVisible(!AppManager::fullscreen(), !AppManager::fullscreen());
  Shell::lockNow();
}

void finishOnboarding() {
  HomeBar::setVisible(true, true);
  Launcher::setVisible(true);
  Toast::success("Welcome! Long-press a tile to learn what it does.");
}

// ---------------------------------------------------------------- notifications raised by the shell
void notifyChat(const ChatMessage *m) {
  if (!m || m->outgoing) return;
  bool viewing = !s_locked && AppManager::currentId() == AppId::Messages && !Display::screenOff();
  if (viewing) return;
  char title[40];
  Contact c;
  if (ContactsStore::findByMac(m->mac, c)) strlcpy(title, c.name, sizeof(title));
  else strlcpy(title, m->nick[0] ? m->nick : "Unknown device", sizeof(title));
  if (m->broadcast) strlcat(title, " (Broadcast)", sizeof(title));
  NotificationCenter::post("Messages", title, m->text);
  AudioService::playSequence(SoundId::Notification);
  LedService::notifyBlink(255, 107, 26, 2);
  char t[256];
  snprintf(t, sizeof(t), "%s: %s", title, m->text);
  if (!s_locked) Toast::info(t);
}

void notifyMail(uint32_t id) {
  MailHeader h;
  if (!MailStore::find(id, h)) return;
  if (!s_locked && AppManager::currentId() == AppId::Mail) return;
  NotificationCenter::post("Mail", h.from[0] ? h.from : "LAN Mail", h.subject[0] ? h.subject : "(no subject)",
                           (int32_t)id);
  AudioService::playSequence(SoundId::Notification);
  LedService::notifyBlink(80, 200, 255, 2);
  if (!s_locked) Toast::info("New LAN mail");
}

void notifyMissedCall(const uint8_t *mac) {
  char name[40] = "Unknown device";
  if (mac) {
    Contact c;
    PeerInfo p;
    if (ContactsStore::findByMac(mac, c)) strlcpy(name, c.name, sizeof(name));
    else if (ChatService::peerByMac(mac, p) && p.nick[0]) strlcpy(name, p.nick, sizeof(name));
    else macToStr(mac, name);
  }
  NotificationCenter::post("Phone", "Missed call", name);
  CallEntry e{};
  strlcpy(e.name, name, sizeof(e.name));
  if (mac) memcpy(e.mac, mac, 6);
  e.type = CallType::Missed;
  e.ts = TimeService::now();
  CallLog::add(e);
}

void notifySipMessage(const SipService::TextMsg *m) {
  if (!m || m->outgoing) return;
  bool viewing = !s_locked && AppManager::currentId() == AppId::Messages && !Display::screenOff();
  if (viewing) return;
  char title[48];
  strlcpy(title, m->peerName[0] ? m->peerName : "Linphone", sizeof(title));
  NotificationCenter::post("Messages", title, m->text);
  AudioService::playSequence(SoundId::Notification);
  LedService::notifyBlink(40, 220, 120, 2);
  char t[272];
  snprintf(t, sizeof(t), "%.48s (Linphone): %.200s", title, m->text);
  if (!s_locked) Toast::info(t);
}

void updateCallIsland() {
  if (Overlays::active() || s_locked || AppManager::currentId() == AppId::Phone) {
    Overlays::setLiveCallPill(false, nullptr, 0, false);
    return;
  }
  SipService::CallInfo ci;
  if (SipService::callInfo(ci) &&
      (ci.state == SipService::CallState::Calling || ci.state == SipService::CallState::Ringing ||
       ci.state == SipService::CallState::Active)) {
    char name[48];
    sipPeerLabel(ci.peerUri, ci.peerName, name, sizeof(name));
    Overlays::setLiveCallPill(true, name, ci.connectedMs, true);
    return;
  }
  if (ChatService::callState() == ChatService::CallState::Active ||
      ChatService::callState() == ChatService::CallState::RingingOut) {
    Overlays::setLiveCallPill(true, "Intercom", 0, false);
    return;
  }
  Overlays::setLiveCallPill(false, nullptr, 0, false);
}

// ---------------------------------------------------------------- internet (SIP) calls
// contact name > caller's display name > user@host
void sipPeerLabel(const char *uri, const char *peerName, char *out, size_t cap) {
  Contact c;
  if (ContactsStore::findBySip(uri, c)) strlcpy(out, c.name, cap);
  else if (peerName && peerName[0]) strlcpy(out, peerName, cap);
  else oslogic::sipShortAddress(uri, out, cap);
}

void sipAwake(bool on) {
  if (on == s_sipAwake) return;
  s_sipAwake = on;
  Power::keepAwake(on); // auto-lock never cuts a call
}

void sipIncoming(const SipService::CallInfo *ci) {
  if (!ci) return;
  char name[48], addr[64];
  sipPeerLabel(ci->peerUri, ci->peerName, name, sizeof(name));
  oslogic::sipShortAddress(ci->peerUri, addr, sizeof(addr));
  Shell::wake();
  Overlays::showIncomingSip(name, addr);
}

// Every SIP call is logged here (the Phone app may not be open).
void sipEnded(const SipService::CallEnd *e) {
  Overlays::hideSipCall();
  sipAwake(false);
  StatusBar::refresh();
  if (!e) return;
  CallEntry c{};
  sipPeerLabel(e->peerUri, e->peerName, c.name, sizeof(c.name));
  oslogic::sipShortAddress(e->peerUri, c.sip, sizeof(c.sip));
  c.type = !e->incoming ? CallType::Outgoing : (e->answered ? CallType::Incoming : CallType::Missed);
  c.ts = TimeService::now();
  c.durationSec = e->durationSec;
  CallLog::add(c);
  if (e->missed) {
    SystemState::update([](SystemStateData &d) { ++d.missedCalls; });
    NotificationCenter::post("Phone", "Missed internet call", c.name);
  } else if (!e->answered && e->reason[0] && AppManager::currentId() != AppId::Phone && !e->incoming) {
    Toast::info(e->reason); // the Phone call screen shows it otherwise
  }
}

// ---------------------------------------------------------------- event routing
void handle(UiEvent &ev) {
  if (Onboarding::active() && Onboarding::onEvent(ev)) {
    EventBus::release(ev);
    return;
  }
  switch (ev.type) {
  case EventType::Toast:
    Toast::show((ToastKind)ev.i0, ev.payload ? static_cast<const char *>(ev.payload) : "");
    EventBus::release(ev);
    return;
  case EventType::AlarmFire:
    Shell::wake();
    Overlays::showAlarm(ev.i0, static_cast<const char *>(ev.payload));
    EventBus::release(ev);
    return;
  case EventType::TimerDone:
    Shell::wake();
    Overlays::showTimerDone();
    break; // the Clock app also updates its timer view
  case EventType::ReminderFire: {
    const char *title = ev.payload ? static_cast<const char *>(ev.payload) : "Reminder";
    NotificationCenter::post("Reminders", title, "Reminder due", ev.i0);
    Shell::wake();
    char t[80];
    snprintf(t, sizeof(t), LV_SYMBOL_BELL " %s", title);
    Toast::info(t);
    break;
  }
  case EventType::WaterRemind:
    NotificationCenter::post("Water", "Time for some water", "Log a glass to keep your streak going");
    if (!s_locked) Toast::info("Time for a glass of water");
    break;
  case EventType::ButtonHome:
  case EventType::ButtonLock:
    if (millis() > 3000) Shell::powerOffDeepSleep();
    EventBus::release(ev);
    return;
  case EventType::AutolockDim: {
    uint16_t secs = Settings::get().autolock;
    uint32_t limit = (uint32_t)secs * 1000u;
    if (s_locked && limit > 15000) limit = 15000;
    uint32_t lead = limit <= 15000 ? 3000 : 10000;
    uint32_t idle = millis() - Display::lastTouchMs();
    if (secs != 0 && !Display::screenOff() && !Overlays::active() && !Display::touchPressed() && idle + lead >= limit) {
      s_dimmed = true;
      s_dimTouch = Display::lastTouchMs();
      Display::fadeBacklight(20, 400);
    }
    EventBus::release(ev);
    return;
  }
  case EventType::AutolockLock: {
    uint16_t secs = Settings::get().autolock;
    uint32_t limit = (uint32_t)secs * 1000u;
    if (s_locked && limit > 15000) limit = 15000;
    uint32_t idle = millis() - Display::lastTouchMs();
    if (secs != 0 && !Overlays::active() && !Display::touchPressed() && idle >= limit &&
        ChatService::callState() == ChatService::CallState::Idle && !SipService::busy()) {
      if (!Onboarding::active()) Shell::lockNow();
      Shell::sleepScreen();
    }
    EventBus::release(ev);
    return;
  }
  case EventType::CallRing: {
    const PeerInfo *p = static_cast<const PeerInfo *>(ev.payload);
    if (p) {
      Shell::wake();
      Overlays::showIncomingCall(p->mac, p->nick);
    }
    break;
  }
  case EventType::CallEnded:
  case EventType::CallDeclined:
    if (Overlays::active() && ev.type == EventType::CallEnded) {
      notifyMissedCall(static_cast<const uint8_t *>(ev.payload));
    }
    Overlays::hideCall();
    if (s_callBypass) {
      AppManager::dispatch(ev); // let Phone close its call view first
      endCallBypass();
      return;
    }
    break;
  case EventType::SipIncoming:
    sipIncoming(static_cast<const SipService::CallInfo *>(ev.payload));
    EventBus::release(ev);
    return;
  case EventType::SipCallState:
    sipAwake(ev.i0 != (int32_t)SipService::CallState::Idle);
    StatusBar::refresh();
    updateCallIsland();
    break;
  case EventType::SipCallEnded:
    sipEnded(static_cast<const SipService::CallEnd *>(ev.payload));
    updateCallIsland();
    if (s_callBypass) {
      AppManager::dispatch(ev); // let Phone close its call view first
      endCallBypass();
      return;
    }
    break;
  case EventType::SipMessage:
    notifySipMessage(static_cast<const SipService::TextMsg *>(ev.payload));
    break;
  case EventType::ChatMessage: notifyChat(static_cast<const ChatMessage *>(ev.payload)); break;
  case EventType::MailReceived: notifyMail((uint32_t)ev.i0); break;
  case EventType::NetStatus:
  case EventType::TimeSynced:
    StatusBar::refresh();
    Launcher::refresh();
    break;
  case EventType::Midnight:
    Launcher::refresh();
    if (s_locked) LockScreen::refresh();
    break;
  case EventType::CamPairPrompt:
    if (ev.payload && !s_camPairShowing) {
      memcpy(&s_camPair, ev.payload, sizeof(s_camPair));
      s_camPair.name[sizeof(s_camPair.name) - 1] = 0;
      s_camPairPending = true;
      s_camPairAt = millis();
      camPairTick(s_camPairAt);
    }
    EventBus::release(ev);
    return;
  case EventType::CamState:
    StatusBar::refresh();
    break;
  case EventType::ThemeChanged:
    Shell::applyTheme((uint8_t)ev.i0);
    EventBus::release(ev);
    return;
  default: break;
  }
  AppManager::dispatch(ev);
}

void drainQueue() {
  QueueHandle_t q = EventBus::uiQueue();
  UiEvent ev;
  for (int i = 0; i < kMaxEventsPerLoop && xQueueReceive(q, &ev, 0) == pdTRUE; ++i) handle(ev);
}

void wakeHandling() {
  if (Display::consumeWakeRequest()) Shell::wake();
  if (s_dimmed && Display::lastTouchMs() != s_dimTouch) Shell::wake();
}

void buildShell(const Shell::Config &cfg) {
  lv_obj_t *scr = s_screen;
  // The app table must be registered before the launcher reads it to build
  // its pages and dock (AppManager::begin only stores pointers).
  AppManager::Hooks hooks{showHome, setChrome};
  AppManager::begin(cfg.apps, cfg.appCount, scr, hooks);
  Launcher::begin(scr, Shell::lockNow);
  StatusBar::begin();
  HomeBar::begin();
  Keyboard::begin();
  LockScreen::begin(onUnlocked);
  Toast::begin();
  Overlays::setOnCallAccepted(onCallAccepted);
  Overlays::setOnPillTapped(onPillTapped);
#ifdef STRESS_TEST
  // debug build: no onboarding or lock screen, straight into the leak check
  s_locked = false;
  Daemon::setLocked(false);
  StressTest::start();
  return;
#endif
  if (!Settings::get().onboarded) {
    Launcher::setVisible(false);
    HomeBar::setVisible(false, false);
    s_locked = false;
    Daemon::setLocked(false);
    Onboarding::start(finishOnboarding);
  } else {
    Shell::lockNow();
  }
}
} // namespace

namespace Shell {

void uiTask(void *config) {
  const Config cfg = *static_cast<const Config *>(config);
  wdtBegin();
  SysSettings set = Settings::get();
  Theme::begin(set.theme);
  VectorIcons::begin();
  s_screen = lv_scr_act();
  lv_obj_remove_style_all(s_screen);
  lv_obj_add_style(s_screen, Theme::screen(), 0);
  lv_obj_clear_flag(s_screen, LV_OBJ_FLAG_SCROLLABLE);

  buildSplash();
  uint32_t splashStart = millis();
  bool faded = false;
  bool built = false;
  for (;;) {
    uint32_t ms = lv_timer_handler();
    uint32_t now = millis();
    if (!faded && Display::firstFrameFlushed()) {
      faded = true;
      Display::fadeBacklight(set.bright, 400);
      AudioService::playSequence(SoundId::Chime);
      splashStart = now;
    }
    if (faded && !built && now - splashStart >= kSplashMs) {
      built = true;
      buildShell(cfg);
      lv_obj_fade_out(s_splash, 250, 0);
      lv_obj_del_delayed(s_splash, 300);
      s_splash = nullptr;
      Log::printf("shell: UI ready at %lu ms\n", (unsigned long)now);
    }
    if (built) {
      drainQueue();
      wakeHandling();
      if (now - s_lastRefresh >= 1000) {
        s_lastRefresh = now;
        Launcher::refresh();
        camPairTick(now);
      }
    }
    Display::tick(now);
    feed();
    vTaskDelay(pdMS_TO_TICKS(ms < 5 ? (ms ? ms : 1) : 5));
  }
}

void applyTheme(uint8_t idx) {
  if (idx >= Theme::kCount) idx = 0;
  Theme::apply(idx);
  Settings::update([idx](SysSettings &s) { s.theme = idx; });
  StatusBar::refresh();
  Launcher::refresh();
  ControlCenter::refresh();
  AppManager::themeChanged();
}

void lockNow() {
  if (s_locked && LockScreen::visible()) return;
  if (Recents::isOpen()) Recents::close();
  if (ControlCenter::isOpen()) ControlCenter::close();
  Ui::closeAllModals();
  Keyboard::hide();
  AppManager::pauseCurrent();
  s_locked = true;
  Daemon::setLocked(true);
  LockScreen::show();
}

bool locked() { return s_locked; }

void wake() {
  bool wasOff = Display::screenOff();
  Display::noteActivity();
  Display::setScreenOff(false);
  s_dimmed = false;
  Display::fadeBacklight(Settings::get().bright, wasOff ? 250 : 150);
  if (wasOff && s_locked) LockScreen::refresh();
}

void sleepScreen() {
  Keyboard::hide();
  s_dimmed = false;
  Display::fadeBacklight(0, 200);
  Display::setScreenOff(true);
}

void powerOffDeepSleep() {
  Log::printf("power: entering true deep sleep (press BOOT to wake)\n");
  Keyboard::hide();
  AudioService::stop();
#if AMP_EN >= 0
  pinMode(AMP_EN, OUTPUT);
  digitalWrite(AMP_EN, AMP_OFF_LEVEL);
#endif
  LedHal::set(0, 0, 0);
  Display::setBacklight(0);
  ledcDetach(LCD_BL);
  pinMode(LCD_BL, OUTPUT);
  digitalWrite(LCD_BL, LOW);
  esp_wifi_stop();
  Serial.flush();
  // Wait for BOOT button release so it doesn't wake immediately
  uint32_t waitStart = millis();
  while (digitalRead(BOOT_BTN) == LOW && millis() - waitStart < 5000) vTaskDelay(pdMS_TO_TICKS(20));
  vTaskDelay(pdMS_TO_TICKS(100));
  rtc_gpio_pullup_en(GPIO_NUM_0);
  rtc_gpio_pulldown_dis(GPIO_NUM_0);
  esp_sleep_enable_ext0_wakeup(GPIO_NUM_0, 0);
  esp_deep_sleep_start();
}

} // namespace Shell
