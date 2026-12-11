#include "SettingsApp.h"

#include <ctype.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <new>
#include <stdio.h>
#include <string.h>

#include "AppKit.h"
#include "AppManager.h"
#include "AudioService.h"
#include "CameraLink.h"
#include "ChatService.h"
#include "Display.h"
#include "LedService.h"
#include "MessageStores.h"
#include "NetService.h"
#include "Settings.h"
#include "Shell.h"
#include "StatusBar.h"
#include "Storage.h"
#include "SystemState.h"
#include "TimeService.h"
#include "Toast.h"
#include "TouchCalScreen.h"
#include "board_pins.h"
#include "Keyboard.h"
#include "os_logic/misc.h"
#include "os_logic/timeutil.h"

namespace {
enum class Page : uint8_t { Main, Wifi, Display, Sound, Security, Time, Led, Profile, Camera, Storage, SdBrowser, Reset };
constexpr int kScanMax = 20;
constexpr int kSdBrowseMax = 128;
const uint16_t kAutolock[] = {15, 30, 60, 120, 300, 0};
constexpr int kAutolockCount = 6;

const char *pageTitle(Page p) {
  switch (p) {
  case Page::Wifi: return "Wi-Fi";
  case Page::Display: return "Display";
  case Page::Sound: return "Sound";
  case Page::Security: return "Security";
  case Page::Time: return "Date & time";
  case Page::Led: return "LED";
  case Page::Profile: return "Profile";
  case Page::Camera: return "Camera";
  case Page::Storage: return "Storage";
  case Page::SdBrowser: return "SD card";
  case Page::Reset: return "Reset";
  default: return "Settings";
  }
}

bool fourDigits(const char *s) {
  if (!s || strlen(s) != 4) return false;
  for (int i = 0; i < 4; ++i)
    if (!isdigit((unsigned char)s[i])) return false;
  return true;
}

void fmtBytes(uint64_t b, char *out, size_t cap) {
  if (b >= 1024ull * 1024 * 1024)
    snprintf(out, cap, "%.2f GB", b / (1024.0 * 1024 * 1024));
  else if (b >= 1024ull * 1024)
    snprintf(out, cap, "%.1f MB", b / (1024.0 * 1024));
  else
    snprintf(out, cap, "%.0f KB", b / 1024.0);
}

// Four rising bars, filled up to the signal level.
lv_obj_t *signalBars(lv_obj_t *parent, int8_t rssi) {
  int level = rssi >= -55 ? 4 : rssi >= -65 ? 3 : rssi >= -75 ? 2 : 1;
  lv_obj_t *box = Ui::plain(parent);
  lv_obj_set_size(box, 22, 16);
  for (int i = 0; i < 4; ++i) {
    lv_obj_t *b = lv_obj_create(box);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, 4, 4 + i * 4);
    lv_obj_set_style_radius(b, 1, 0);
    lv_obj_set_style_bg_color(b, i < level ? Theme::pal().accent : Theme::pal().divider, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, i * 6, 0);
  }
  return box;
}

class SettingsApp : public AppBase {
public:
  ~SettingsApp() override {
    if (sdEntries_) heap_caps_free(sdEntries_);
  }
  AppId id() const override { return AppId::Settings; }
  const char *title() const override { return "Settings"; }

  void onCreate(lv_obj_t *root, const Intent &in) override {
    hdr_ = Ui::header(root, "Settings");
    body_ = Ui::body(root);
    page_ = pageFromIntent(in);
    build();
  }

  void onIntent(const Intent &in) override {
    Page p = pageFromIntent(in);
    if (p != Page::Main) go(p);
  }

  void onResume() override {
    if (page_ == Page::Main || page_ == Page::Wifi || page_ == Page::Storage || page_ == Page::Time ||
        page_ == Page::Camera)
      go(page_);
  }

  void onPause() override {
    TouchCalScreen::close();
    flushPending();
  }

  void onDestroy() override {
    TouchCalScreen::close();
    lv_async_call_cancel(asyncBuild, this);
    if (saveTimer_) lv_timer_del(saveTimer_);
    saveTimer_ = nullptr;
    flushPending();
    if (rebootTimer_) lv_timer_del(rebootTimer_);
    rebootTimer_ = nullptr;
  }

  bool onThemeChanged() override {
    go(page_); // rebuilt with the new palette, same page
    return true;
  }

  bool onBack() override {
    if (page_ == Page::Main) return false;
    if (page_ == Page::SdBrowser) {
      if (strcmp(sdPath_, SD_ROOT) != 0) {
        char *slash = strrchr(sdPath_, '/');
        if (!slash || (size_t)(slash - sdPath_) < strlen(SD_ROOT)) strlcpy(sdPath_, SD_ROOT, sizeof(sdPath_));
        else *slash = 0;
        go(Page::SdBrowser);
        return true;
      }
      go(Page::Storage);
      return true;
    }
    go(Page::Main);
    return true;
  }

  void onEvent(const UiEvent &ev) override {
    switch (ev.type) {
    case EventType::WifiScanDone: {
      const WifiScanEntry *e = static_cast<const WifiScanEntry *>(ev.payload);
      scanN_ = 0;
      for (int i = 0; e && i < ev.i0 && scanN_ < kScanMax; ++i) {
        if (!e[i].ssid[0]) continue;
        bool dup = false;
        for (int k = 0; k < scanN_ && !dup; ++k) dup = strcmp(scan_[k].ssid, e[i].ssid) == 0;
        if (!dup) scan_[scanN_++] = e[i];
      }
      scanning_ = false;
      if (page_ == Page::Wifi) fillScan();
      break;
    }
    case EventType::NetStatus:
      if (page_ == Page::Wifi) {
        wifiDetails();
        fillSaved();
      } else if (page_ == Page::Main) {
        go(Page::Main);
      }
      break;
    case EventType::PingDone:
      if (ev.requestId == pingReq_) showPing(static_cast<const PingResult *>(ev.payload));
      break;
    case EventType::TimeSynced:
      if (page_ == Page::Time) timeText();
      break;
    case EventType::CamState:
      if (page_ == Page::Camera) go(Page::Camera);
      break;
    default: break;
    }
  }

private:
  struct Ctx {
    SettingsApp *self;
    int idx;
  };

  static Page pageFromIntent(const Intent &in) {
    if (intentIs(in, "page") && strcmp(in.str, "wifi") == 0) return Page::Wifi;
    if (intentIs(in, "page") && strcmp(in.str, "camera") == 0) return Page::Camera;
    return Page::Main;
  }

  // ------------------------------------------------------------ navigation
  void go(Page p) {
    page_ = p;
    lv_async_call_cancel(asyncBuild, this);
    lv_async_call(asyncBuild, this); // never rebuild under the widget that fired the event
  }
  static void asyncBuild(void *ud) { static_cast<SettingsApp *>(ud)->build(); }

  void build() {
    Keyboard::hide();
    lv_obj_clean(body_);
    lv_obj_scroll_to_y(body_, 0, LV_ANIM_OFF);
    wifiInfo_ = scanList_ = savedList_ = pingInput_ = pingLbl_ = nullptr;
    timeLbl_ = ntpInput_ = nickInput_ = nullptr;
    lv_label_set_text(hdr_.title, pageTitle(page_));
    switch (page_) {
    case Page::Wifi: buildWifi(); break;
    case Page::Display: buildDisplay(); break;
    case Page::Sound: buildSound(); break;
    case Page::Security: buildSecurity(); break;
    case Page::Time: buildTime(); break;
    case Page::Led: buildLed(); break;
    case Page::Profile: buildProfile(); break;
    case Page::Camera: buildCamera(); break;
    case Page::Storage: buildStorage(); break;
    case Page::SdBrowser: buildSdBrowser(); break;
    case Page::Reset: buildReset(); break;
    default: buildMain(); break;
    }
  }

  void navRow(lv_obj_t *col, const char *title, IconId icon, const char *symbol, const char *sub, Page p) {
    Ui::RowOpts o;
    o.icon = icon;
    o.symbol = symbol;
    o.subtitle = sub;
    o.chevron = true;
    int i = navN_++;
    navCtx_[i] = {this, (int)p};
    Ui::listRow(col, title, o,
                [](void *ud) {
                  Ctx *c = static_cast<Ctx *>(ud);
                  c->self->go((Page)c->idx);
                },
                &navCtx_[i]);
  }

  void buildMain() {
    navN_ = 0;
    SysSettings s = Settings::get();
    SystemStateData st = SystemState::snapshot();

    // profile card
    lv_obj_t *pc = Ui::card(body_);
    lv_obj_set_flex_flow(pc, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(pc, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(pc, 12, 0);
    Ui::avatar(pc, s.nick, 1, 48);
    lv_obj_t *tc = Ui::plain(pc);
    lv_obj_set_flex_grow(tc, 1);
    lv_obj_set_height(tc, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(tc, LV_FLEX_FLOW_COLUMN);
    lv_obj_t *nm = Ui::label(tc, s.nick, Theme::title());
    lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
    lv_obj_set_width(nm, lv_pct(100));
    Ui::label(tc, "PocketlumeOS on " BOARD_NAME, Theme::small());

    char wifiSub[48];
    if (!s.wifiOn)
      strlcpy(wifiSub, "Off", sizeof(wifiSub));
    else if (st.wifiConnected)
      snprintf(wifiSub, sizeof(wifiSub), "Connected to %s", st.ssid);
    else
      snprintf(wifiSub, sizeof(wifiSub), "%s", st.wifiConnecting ? "Connecting..." : "Not connected");
    navRow(body_, "Wi-Fi", IconId::Wifi, nullptr, wifiSub, Page::Wifi);
    navRow(body_, "Display", IconId::Sun, nullptr, Theme::name(s.theme), Page::Display);
    char vol[24];
    snprintf(vol, sizeof(vol), "Volume %u%%", (unsigned)s.vol);
    navRow(body_, "Sound", IconId::Speaker, nullptr, vol, Page::Sound);
    navRow(body_, "Security", IconId::Lock, nullptr, s.pinOn ? "PIN on" : "No PIN", Page::Security);
    navRow(body_, "Date & time", IconId::Clock, nullptr, s.tzName, Page::Time);
    navRow(body_, "LED", IconId::Flashlight, nullptr, s.ledOn ? "On" : "Off", Page::Led);
    navRow(body_, "Profile", IconId::Person, nullptr, s.nick, Page::Profile);
    {
      CameraLink::NodeInfo nodes[CameraLink::kMaxTrusted];
      int n = CameraLink::nodes(nodes, CameraLink::kMaxTrusted), paired = 0;
      for (int i = 0; i < n; ++i) paired += nodes[i].trusted ? 1 : 0;
      char camSub[40];
      if (st.camConnected) strlcpy(camSub, "Camera node connected", sizeof(camSub));
      else if (paired) snprintf(camSub, sizeof(camSub), "%d paired node%s", paired, paired == 1 ? "" : "s");
      else strlcpy(camSub, "No camera nodes", sizeof(camSub));
      navRow(body_, "Camera", IconId::Camera, nullptr, camSub, Page::Camera);
    }
    navRow(body_, "Storage", IconId::Files, nullptr, Storage::sdMounted() ? "Internal + SD card" : "Internal",
           Page::Storage);
    navRow(body_, "Reset", IconId::Count, LV_SYMBOL_WARNING, "Settings or user data", Page::Reset);
    Ui::RowOpts o;
    o.icon = IconId::About;
    o.subtitle = "Telemetry, diagnostics, gesture guide";
    o.chevron = true;
    Ui::listRow(body_, "About & Help", o, [](void *) { AppManager::launch(AppId::About); }, nullptr);
  }

  // ------------------------------------------------------------ Wi-Fi
  void buildWifi() {
    SysSettings s = Settings::get();
    Ui::toggleRow(body_, "Wi-Fi", s.wifiOn,
                  [](void *ud, int on) {
                    SettingsApp *self = static_cast<SettingsApp *>(ud);
                    Settings::update([on](SysSettings &c) { c.wifiOn = on != 0; });
                    NetService::setEnabled(on != 0);
                    if (on) self->startScan();
                    self->go(Page::Wifi);
                  },
                  this);
    if (!s.wifiOn) {
      Ui::labelWrap(body_, "Wi-Fi is off. Messages, Mail and calls between PocketlumeOS devices still work over ESP-NOW.",
                    Theme::small());
      return;
    }
    lv_obj_t *info = Ui::card(body_);
    lv_obj_set_flex_flow(info, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(info, 4, 0);
    wifiInfo_ = info;
    wifiDetails();

    lv_obj_t *hr = Ui::row(body_, 8);
    lv_obj_set_width(hr, lv_pct(100));
    lv_obj_t *t = Ui::sectionTitle(hr, "Networks");
    lv_obj_set_flex_grow(t, 1);
    Ui::button(hr, LV_SYMBOL_REFRESH " Scan", false, [](void *ud) { static_cast<SettingsApp *>(ud)->startScan(); },
               this);
    scanList_ = Ui::plain(body_);
    lv_obj_set_size(scanList_, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(scanList_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(scanList_, 6, 0);
    fillScan();
    if (!scanN_ && !scanning_) startScan();

    Ui::sectionTitle(body_, "Saved networks");
    savedList_ = Ui::plain(body_);
    lv_obj_set_size(savedList_, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(savedList_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(savedList_, 6, 0);
    fillSaved();

    Ui::sectionTitle(body_, "Ping");
    lv_obj_t *pr = Ui::row(body_, 8);
    lv_obj_set_width(pr, lv_pct(100));
    pingInput_ = Ui::input(pr, "Host or IP, e.g. example.com", Ui::InputKind::Text, 63);
    lv_obj_set_flex_grow(pingInput_, 1);
    Ui::onInputDone(pingInput_, [](void *ud) { static_cast<SettingsApp *>(ud)->runPing(); }, this);
    Ui::button(pr, "Ping", true, [](void *ud) { static_cast<SettingsApp *>(ud)->runPing(); }, this);
    pingLbl_ = Ui::labelWrap(body_, "", Theme::small());
  }

  void wifiDetails() {
    if (!wifiInfo_) return;
    lv_obj_clean(wifiInfo_);
    SystemStateData st = SystemState::snapshot();
    if (!st.wifiConnected) {
      Ui::label(wifiInfo_, st.wifiConnecting ? "Connecting..." : "Not connected", Theme::text());
      Ui::labelWrap(wifiInfo_, "Tap a network below to join it.", Theme::small());
      return;
    }
    char buf[24];
    Kit::kvRow(wifiInfo_, "Network", st.ssid);
    Kit::kvRow(wifiInfo_, "IP address", st.ip);
    Kit::kvRow(wifiInfo_, "Gateway", st.gateway);
    Kit::kvRow(wifiInfo_, "DNS", st.dns);
    snprintf(buf, sizeof(buf), "%d dBm", st.rssi);
    Kit::kvRow(wifiInfo_, "Signal", buf);
    snprintf(buf, sizeof(buf), "%u", (unsigned)st.channel);
    Kit::kvRow(wifiInfo_, "Channel", buf);
    lv_obj_t *d = Ui::button(wifiInfo_, "Disconnect", false, [](void *) { NetService::disconnect(); }, nullptr);
    lv_obj_set_width(d, lv_pct(100));
  }

  void startScan() {
    scanning_ = true;
    NetService::scan();
    if (scanList_) {
      lv_obj_clean(scanList_);
      Ui::label(scanList_, "Scanning...", Theme::muted());
    }
  }

  void fillScan() {
    if (!scanList_) return;
    lv_obj_clean(scanList_);
    if (scanning_) {
      Ui::label(scanList_, "Scanning...", Theme::muted());
      return;
    }
    if (!scanN_) {
      Ui::labelWrap(scanList_, "No networks found. Tap Scan to try again.", Theme::muted());
      return;
    }
    SystemStateData st = SystemState::snapshot();
    for (int i = 0; i < scanN_; ++i) {
      char sub[40];
      bool current = st.wifiConnected && strcmp(st.ssid, scan_[i].ssid) == 0;
      snprintf(sub, sizeof(sub), "%s%s  \xE2\x80\xA2  ch %u", current ? "Connected  \xE2\x80\xA2  " : "",
               scan_[i].secured ? "Secured" : "Open", (unsigned)scan_[i].channel);
      Ui::RowOpts o;
      o.icon = scan_[i].secured ? IconId::Lock : IconId::Wifi;
      o.subtitle = sub;
      o.accentIcon = current;
      scanCtx_[i] = {this, i};
      lv_obj_t *r = Ui::listRow(scanList_, scan_[i].ssid, o,
                                [](void *ud) {
                                  Ctx *c = static_cast<Ctx *>(ud);
                                  c->self->joinScanned(c->idx);
                                },
                                &scanCtx_[i]);
      signalBars(r, scan_[i].rssi);
    }
  }

  int savedIndex(const char *ssid) {
    char s[33], p[65];
    for (int i = 0; i < WifiStore::count(); ++i)
      if (WifiStore::get(i, s, sizeof(s), p, sizeof(p)) && strcmp(s, ssid) == 0) return i;
    return -1;
  }

  void joinScanned(int i) {
    if (i < 0 || i >= scanN_) return;
    strlcpy(joinSsid_, scan_[i].ssid, sizeof(joinSsid_));
    int si = savedIndex(joinSsid_);
    if (si >= 0) {
      connectSaved(si);
      return;
    }
    if (!scan_[i].secured) {
      NetService::connect(joinSsid_, "");
      Toast::info("Connecting...");
      return;
    }
    char title[64];
    snprintf(title, sizeof(title), "Password for %s", joinSsid_);
    Ui::prompt(title, "", "Join",
               [](void *ud, const char *pass) {
                 SettingsApp *self = static_cast<SettingsApp *>(ud);
                 if (!pass || strlen(pass) < 8) {
                   Toast::warning("WPA passwords have at least 8 characters");
                   return;
                 }
                 NetService::connect(self->joinSsid_, pass);
                 Toast::info("Connecting...");
               },
               this, Ui::InputKind::Password);
  }

  void connectSaved(int idx) {
    char s[33], p[65];
    if (!WifiStore::get(idx, s, sizeof(s), p, sizeof(p))) return;
    NetService::connect(s, p);
    Toast::info("Connecting...");
  }

  void fillSaved() {
    if (!savedList_) return;
    lv_obj_clean(savedList_);
    int n = WifiStore::count();
    if (!n) {
      Ui::labelWrap(savedList_, "None yet. Networks you join are remembered (up to 5).", Theme::muted());
      return;
    }
    SystemStateData st = SystemState::snapshot();
    for (int i = 0; i < n && i < WifiStore::kMax; ++i) {
      char s[33], p[65];
      if (!WifiStore::get(i, s, sizeof(s), p, sizeof(p))) continue;
      Ui::RowOpts o;
      o.symbol = LV_SYMBOL_SAVE;
      o.subtitle = st.wifiConnected && strcmp(st.ssid, s) == 0 ? "Connected" : (i == 0 ? "Tried first" : "Saved");
      o.chevron = true;
      savedCtx_[i] = {this, i};
      Ui::listRow(savedList_, s, o,
                  [](void *ud) {
                    Ctx *c = static_cast<Ctx *>(ud);
                    c->self->savedMenu(c->idx);
                  },
                  &savedCtx_[i]);
    }
  }

  void savedMenu(int idx) {
    savedSel_ = idx;
    char s[33], p[65];
    if (!WifiStore::get(idx, s, sizeof(s), p, sizeof(p))) return;
    static const char *const kItems[] = {"Connect", "Move up (try earlier)", "Forget"};
    Ui::actionSheet(s, kItems, 3,
                    [](void *ud, int i) {
                      SettingsApp *self = static_cast<SettingsApp *>(ud);
                      if (i == 0) {
                        self->connectSaved(self->savedSel_);
                      } else if (i == 1) {
                        WifiStore::moveUp(self->savedSel_);
                        self->fillSaved();
                      } else {
                        Ui::confirm("Forget network?", "The saved password is deleted.", "Forget",
                                    [](void *u) {
                                      SettingsApp *s2 = static_cast<SettingsApp *>(u);
                                      WifiStore::forget(s2->savedSel_);
                                      s2->fillSaved();
                                    },
                                    self, true);
                      }
                    },
                    this);
  }

  void runPing() {
    if (!pingInput_) return;
    const char *host = lv_textarea_get_text(pingInput_);
    if (!host || !*host) {
      Toast::warning("Enter a host name or IP");
      return;
    }
    Keyboard::hide();
    pingReq_ = ping(host);
    if (pingLbl_) lv_label_set_text_fmt(pingLbl_, "Pinging %s ...", host);
  }

  void showPing(const PingResult *r) {
    pingReq_ = 0;
    if (!pingLbl_ || !r) return;
    if (!r->resolved) {
      lv_label_set_text_fmt(pingLbl_, "Could not resolve %s", r->host);
      return;
    }
    if (!r->received) {
      lv_label_set_text_fmt(pingLbl_, "%s: %lu sent, no replies", r->host, (unsigned long)r->sent);
      return;
    }
    lv_label_set_text_fmt(pingLbl_, "%s: %lu/%lu replies, %lu%% loss\nmin %lu / avg %lu / max %lu ms", r->host,
                          (unsigned long)r->received, (unsigned long)r->sent,
                          (unsigned long)((r->sent - r->received) * 100 / (r->sent ? r->sent : 1)),
                          (unsigned long)r->minMs, (unsigned long)r->avgMs, (unsigned long)r->maxMs);
  }

  // ------------------------------------------------------------ Display
  void buildDisplay() {
    SysSettings s = Settings::get();
    Ui::sliderRow(body_, "Brightness", 5, 100, s.bright,
                  [](void *ud, int v) {
                    SettingsApp *self = static_cast<SettingsApp *>(ud);
                    Display::setBacklight((uint8_t)v);
                    self->pendBright_ = v;
                    self->saveSoon();
                  },
                  this);
    Ui::sectionTitle(body_, "Auto-lock");
    int sel = 1;
    for (int i = 0; i < kAutolockCount; ++i)
      if (kAutolock[i] == s.autolock) sel = i;
    lv_obj_t *dd = Ui::dropdown(body_, "15 seconds\n30 seconds\n1 minute\n2 minutes\n5 minutes\nNever", sel,
                                [](void *, int i) {
                                  if (i < 0 || i >= kAutolockCount) return;
                                  uint16_t v = kAutolock[i];
                                  Settings::update([v](SysSettings &c) { c.autolock = v; });
                                },
                                nullptr);
    lv_obj_set_width(dd, lv_pct(100));
    Ui::sectionTitle(body_, "Theme");
    static const char *const kThemes[] = {"Obsidian", "Ember", "Light"};
    lv_obj_t *tb = Ui::tabs(body_, kThemes, 3, s.theme,
                            [](void *, int i) {
                              Shell::applyTheme((uint8_t)i); // calls onThemeChanged -> rebuild
                            },
                            nullptr);
    lv_obj_set_width(tb, lv_pct(100));
    Ui::toggleRow(body_, "24-hour clock", s.h24,
                  [](void *, int on) {
                    Settings::update([on](SysSettings &c) { c.h24 = on != 0; });
                    StatusBar::refresh();
                  },
                  nullptr);
    Ui::toggleRow(body_, "Fahrenheit (Weather)", s.tempUnit == 1,
                  [](void *, int on) { Settings::update([on](SysSettings &c) { c.tempUnit = on ? 1 : 0; }); }, nullptr);

    Ui::sectionTitle(body_, "Touch");
    Ui::RowOpts cal;
    cal.symbol = LV_SYMBOL_GPS;
    cal.subtitle = TouchCalScreen::calibrated() ? "Calibrated" : "Factory default";
    cal.chevron = true;
    Ui::listRow(body_, "Calibrate touch", cal,
                [](void *ud) {
                  TouchCalScreen::startCalibration([](void *u) { static_cast<SettingsApp *>(u)->go(Page::Display); }, ud);
                },
                this);
    Ui::RowOpts test;
    test.symbol = LV_SYMBOL_EDIT;
    test.subtitle = "See where the screen registers your finger";
    test.chevron = true;
    Ui::listRow(body_, "Touch test", test, [](void *) { TouchCalScreen::startTest(); }, nullptr);
    if (TouchCalScreen::calibrated()) {
      Ui::RowOpts rst;
      rst.symbol = LV_SYMBOL_REFRESH;
      rst.subtitle = "Forget the calibration";
      Ui::listRow(body_, "Reset touch calibration", rst,
                  [](void *ud) {
                    Ui::confirm("Reset touch", "Go back to the factory touch mapping?", "Reset",
                                [](void *u) {
                                  TouchCalScreen::reset();
                                  Toast::show(ToastKind::Success, "Touch calibration reset");
                                  static_cast<SettingsApp *>(u)->go(Page::Display);
                                },
                                ud);
                  },
                  this);
    }
  }

  // ------------------------------------------------------------ Sound
  void buildSound() {
    SysSettings s = Settings::get();
    Ui::sliderRow(body_, "Volume", 0, 100, s.vol,
                  [](void *ud, int v) {
                    SettingsApp *self = static_cast<SettingsApp *>(ud);
                    AudioService::setVolume((uint8_t)v);
                    self->pendVol_ = v;
                    self->saveSoon();
                  },
                  this);
    Ui::sliderRow(body_, "Alarm volume", 10, 100, s.alarmvol,
                  [](void *ud, int v) {
                    SettingsApp *self = static_cast<SettingsApp *>(ud);
                    self->pendAlarm_ = v;
                    self->saveSoon();
                  },
                  this);
    Ui::toggleRow(body_, "Key clicks", s.clicks,
                  [](void *, int on) { Settings::update([on](SysSettings &c) { c.clicks = on != 0; }); }, nullptr);
    lv_obj_t *r = Ui::row(body_, 8);
    lv_obj_set_width(r, lv_pct(100));
    lv_obj_t *b1 = Ui::button(r, LV_SYMBOL_AUDIO " Test tone", true,
                              [](void *) { AudioService::playTone(880, 400, 100); }, nullptr);
    lv_obj_set_flex_grow(b1, 1);
    lv_obj_t *b2 = Ui::button(r, LV_SYMBOL_BELL " Alarm sound", false,
                              [](void *) {
                                AudioService::playTone(988, 250, Settings::get().alarmvol, true);
                              },
                              nullptr);
    lv_obj_set_flex_grow(b2, 1);
  }

  // ------------------------------------------------------------ Security
  void buildSecurity() {
    SysSettings s = Settings::get();
    lv_obj_t *c = Ui::card(body_);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    Ui::label(c, s.pinOn ? "PIN lock is on" : "PIN lock is off", Theme::title());
    Ui::labelWrap(c,
                  s.pinOn ? "The lock screen asks for your 4-digit PIN."
                          : "Anyone can open the lock screen with a swipe. Set a 4-digit PIN to protect it.",
                  Theme::small());
    if (s.pinOn) {
      lv_obj_t *b = Ui::button(body_, "Change PIN", true,
                               [](void *ud) { static_cast<SettingsApp *>(ud)->askCurrentPin(PinAction::Change); },
                               this);
      lv_obj_set_width(b, lv_pct(100));
      b = Ui::button(body_, "Turn off PIN", false,
                     [](void *ud) { static_cast<SettingsApp *>(ud)->askCurrentPin(PinAction::Disable); }, this);
      lv_obj_set_width(b, lv_pct(100));
    } else {
      lv_obj_t *b =
          Ui::button(body_, "Set PIN", true, [](void *ud) { static_cast<SettingsApp *>(ud)->askNewPin(); }, this);
      lv_obj_set_width(b, lv_pct(100));
    }
    lv_obj_t *l = Ui::button(body_, LV_SYMBOL_EYE_CLOSE " Lock now", false, [](void *) { Shell::lockNow(); }, nullptr);
    lv_obj_set_width(l, lv_pct(100));
  }

  enum class PinAction : uint8_t { Change, Disable };

  void askCurrentPin(PinAction a) {
    pinAction_ = a;
    Ui::prompt("Current PIN", "", "OK",
               [](void *ud, const char *pin) {
                 SettingsApp *self = static_cast<SettingsApp *>(ud);
                 if (!fourDigits(pin) || !Settings::checkPin(pin)) {
                   Toast::error("Wrong PIN");
                   return;
                 }
                 if (self->pinAction_ == PinAction::Disable) {
                   Settings::clearPin();
                   Toast::success("PIN turned off");
                   self->go(Page::Security);
                 } else {
                   self->askNewPin();
                 }
               },
               this, Ui::InputKind::Number);
  }

  void askNewPin() {
    Ui::prompt("New PIN (4 digits)", "", "Next",
               [](void *ud, const char *pin) {
                 SettingsApp *self = static_cast<SettingsApp *>(ud);
                 if (!fourDigits(pin)) {
                   Toast::warning("The PIN must be exactly 4 digits");
                   return;
                 }
                 strlcpy(self->newPin_, pin, sizeof(self->newPin_));
                 Ui::prompt("Repeat the new PIN", "", "Save",
                            [](void *u, const char *again) {
                              SettingsApp *s2 = static_cast<SettingsApp *>(u);
                              if (!again || strcmp(again, s2->newPin_) != 0) {
                                Toast::error("The PINs do not match");
                              } else {
                                Settings::setPin(s2->newPin_);
                                Toast::success("PIN saved");
                              }
                              memset(s2->newPin_, 0, sizeof(s2->newPin_));
                              s2->go(Page::Security);
                            },
                            self, Ui::InputKind::Number);
               },
               this, Ui::InputKind::Number);
  }

  // ------------------------------------------------------------ Time
  void buildTime() {
    SysSettings s = Settings::get();
    lv_obj_t *c = Ui::card(body_);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    timeLbl_ = Ui::labelWrap(c, "");
    timeText();

    Ui::sectionTitle(body_, "Time zone");
    char *opts = zoneOpts_;
    int n = oslogic::posixZoneCount(), sel = 0;
    size_t used = 0;
    opts[0] = 0;
    for (int i = 0; i < n; ++i) {
      const oslogic::PosixZone &z = oslogic::posixZone(i);
      if (strcmp(z.name, s.tzName) == 0) sel = i;
      int w = snprintf(opts + used, sizeof(zoneOpts_) - used, "%s%s", i ? "\n" : "", z.name);
      if (w < 0 || (size_t)w >= sizeof(zoneOpts_) - used) break;
      used += (size_t)w;
    }
    lv_obj_t *dd = Ui::dropdown(body_, opts, sel,
                                [](void *ud, int i) {
                                  if (i < 0 || i >= oslogic::posixZoneCount()) return;
                                  const oslogic::PosixZone &z = oslogic::posixZone(i);
                                  Settings::update([&z](SysSettings &c) {
                                    strlcpy(c.tz, z.posix, sizeof(c.tz));
                                    strlcpy(c.tzName, z.name, sizeof(c.tzName));
                                  });
                                  TimeService::setTimezone(z.posix);
                                  StatusBar::refresh();
                                  static_cast<SettingsApp *>(ud)->timeText();
                                },
                                this);
    lv_obj_set_width(dd, lv_pct(100));

    Ui::sectionTitle(body_, "Internet time (NTP)");
    lv_obj_t *r = Ui::row(body_, 8);
    lv_obj_set_width(r, lv_pct(100));
    ntpInput_ = Ui::input(r, "pool.ntp.org", Ui::InputKind::Text, sizeof(s.ntp) - 1);
    lv_textarea_set_text(ntpInput_, s.ntp);
    lv_obj_set_flex_grow(ntpInput_, 1);
    Ui::onInputDone(ntpInput_, [](void *ud) { static_cast<SettingsApp *>(ud)->saveNtp(); }, this);
    Ui::button(r, "Save", false, [](void *ud) { static_cast<SettingsApp *>(ud)->saveNtp(); }, this);
    lv_obj_t *sync = Ui::button(body_, LV_SYMBOL_REFRESH " Sync now", true,
                                [](void *) {
                                  if (!SystemState::snapshot().wifiConnected) {
                                    Toast::warning("Connect to Wi-Fi first");
                                    return;
                                  }
                                  NetService::syncTime();
                                  Toast::info("Syncing the clock...");
                                },
                                nullptr);
    lv_obj_set_width(sync, lv_pct(100));

    Ui::sectionTitle(body_, "Manual");
    lv_obj_t *man = Ui::button(body_, "Set date & time", false,
                               [](void *ud) { static_cast<SettingsApp *>(ud)->manualDate(); }, this);
    lv_obj_set_width(man, lv_pct(100));
    Ui::labelWrap(body_, "Use this when there is no network. An NTP sync later replaces the manual time.",
                  Theme::small());
  }

  void timeText() {
    if (!timeLbl_) return;
    if (!TimeService::valid()) {
      lv_label_set_text(timeLbl_, "--:--\nClock not set\nConnect Wi-Fi or set it below");
      return;
    }
    struct tm t;
    TimeService::localNow(t);
    char clk[16], date[48];
    TimeService::formatClock(clk, sizeof(clk), Settings::get().h24, t);
    TimeService::formatDateLong(date, sizeof(date), t);
    lv_label_set_text_fmt(timeLbl_, "%s\n%s\n%s", clk, date,
                          TimeService::synced() ? LV_SYMBOL_OK " Synced from the network"
                                                : (TimeService::valid() ? "Set manually (not synced)" : "Not set"));
  }

  void saveNtp() {
    if (!ntpInput_) return;
    char host[48];
    strlcpy(host, lv_textarea_get_text(ntpInput_), sizeof(host));
    if (!host[0]) {
      Toast::warning("Enter an NTP server");
      return;
    }
    Settings::update([&host](SysSettings &c) { strlcpy(c.ntp, host, sizeof(c.ntp)); });
    TimeService::setNtpServer(host);
    Keyboard::hide();
    Toast::success("NTP server saved");
  }

  void manualDate() {
    // 0 = unset clock: the picker opens on the firmware build date, not 1970
    Kit::pickDate("Date", TimeService::valid() ? TimeService::now() : 0,
                  [](void *ud, time_t d) {
                    SettingsApp *self = static_cast<SettingsApp *>(ud);
                    self->manualDay_ = d;
                    Kit::pickTime("Time", d, Settings::get().h24,
                                  [](void *u, time_t t) { static_cast<SettingsApp *>(u)->applyManual(t); }, self);
                  },
                  this);
  }

  void applyManual(time_t t) {
    struct tm lt;
    TimeService::localFrom(t, lt);
    if (!TimeService::setManual(lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min)) {
      Toast::error("Could not set the clock");
      return;
    }
    Toast::success("Clock set");
    StatusBar::refresh();
    timeText();
  }

  // ------------------------------------------------------------ LED
  void buildLed() {
    SysSettings s = Settings::get();
    Ui::toggleRow(body_, "Status LED", s.ledOn,
                  [](void *, int on) {
                    Settings::update([on](SysSettings &c) { c.ledOn = on != 0; });
                    LedService::setEnabled(on != 0);
                  },
                  nullptr);
    Ui::sliderRow(body_, "LED brightness", 5, 100, s.ledBr,
                  [](void *ud, int v) {
                    SettingsApp *self = static_cast<SettingsApp *>(ud);
                    LedService::setBrightness((uint8_t)v);
                    LedService::preview(255, 140, 40);
                    self->pendLed_ = v;
                    self->saveSoon();
                  },
                  this);
    Ui::labelWrap(body_,
                  "The LED shows notifications, charging, calls, alarms and the flashlight. Colour order "
                  "problems are fixed in About & Help > LED test.",
                  Theme::small());
    lv_obj_t *r = Ui::row(body_, 8);
    lv_obj_set_width(r, lv_pct(100));
    static const char *const kNames[] = {"Red", "Green", "Blue"};
    for (int i = 0; i < 3; ++i) {
      ledCtx_[i] = {this, i};
      lv_obj_t *b = Ui::button(r, kNames[i], false,
                               [](void *ud) {
                                 int k = static_cast<Ctx *>(ud)->idx;
                                 LedService::preview(k == 0 ? 255 : 0, k == 1 ? 255 : 0, k == 2 ? 255 : 0);
                               },
                               &ledCtx_[i]);
      lv_obj_set_flex_grow(b, 1);
    }
  }

  // ------------------------------------------------------------ Profile
  void buildProfile() {
    SysSettings s = Settings::get();
    lv_obj_t *c = Ui::card(body_);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    Ui::avatar(c, s.nick, 1, 72);
    Ui::label(c, s.nick, Theme::title());
    Ui::sectionTitle(body_, "Nickname");
    Ui::labelWrap(body_, "Shown to other PocketlumeOS devices in Messages, Mail and calls.", Theme::small());
    lv_obj_t *r = Ui::row(body_, 8);
    lv_obj_set_width(r, lv_pct(100));
    nickInput_ = Ui::input(r, "Nickname", Ui::InputKind::Text, sizeof(s.nick) - 1);
    lv_textarea_set_text(nickInput_, s.nick);
    lv_obj_set_flex_grow(nickInput_, 1);
    Ui::onInputDone(nickInput_, [](void *ud) { static_cast<SettingsApp *>(ud)->saveNick(); }, this);
    Ui::button(r, "Save", true, [](void *ud) { static_cast<SettingsApp *>(ud)->saveNick(); }, this);
    uint8_t mac[6];
    ChatService::myMac(mac);
    char ms[18];
    macToStr(mac, ms);
    lv_obj_t *ic = Ui::card(body_);
    lv_obj_set_flex_flow(ic, LV_FLEX_FLOW_COLUMN);
    Kit::kvRow(ic, "Device ID", ms);
  }

  void saveNick() {
    if (!nickInput_) return;
    char nick[17];
    strlcpy(nick, lv_textarea_get_text(nickInput_), sizeof(nick));
    char clean[17];
    oslogic::sanitizeText(nick, clean, sizeof(clean));
    if (!clean[0]) {
      Toast::warning("The nickname cannot be empty");
      return;
    }
    Settings::update([&clean](SysSettings &c) { strlcpy(c.nick, clean, sizeof(c.nick)); });
    Toast::success("Nickname saved");
    go(Page::Profile);
  }

  // Picture and radio options; each change is saved and sent to a streaming node at once.
  using CamEdit = void (*)(CameraLink::Options &, int);
  CamEdit camEdits_[5] = {};
  int camEditN_ = 0;
  void camOption(const char *title, const char *choices, int sel, CamEdit edit) {
    if (camEditN_ >= 5) return;
    camEdits_[camEditN_] = edit;
    Ui::sectionTitle(body_, title);
    lv_obj_t *dd = Ui::dropdown(body_, choices, sel,
                                [](void *ud, int i) {
                                  CameraLink::Options o = CameraLink::options();
                                  (*static_cast<CamEdit *>(ud))(o, i);
                                  CameraLink::setOptions(o);
                                },
                                &camEdits_[camEditN_]);
    lv_obj_set_width(dd, lv_pct(100));
    ++camEditN_;
  }

  void buildCameraPicture() {
    camEditN_ = 0;
    CameraLink::Options o = CameraLink::options();
    camOption("Live view size", "160 x 120 (fastest)\n320 x 240\n640 x 480 (sharpest)", (int)o.liveSize,
              [](CameraLink::Options &c, int i) {
                if (i >= 0 && i < 3) c.liveSize = (CameraLink::Size)i;
              });
    camOption("Live view quality", "Low\nMedium\nHigh\nMaximum", (int)o.liveQuality,
              [](CameraLink::Options &c, int i) {
                if (i >= 0 && i < 4) c.liveQuality = (CameraLink::Quality)i;
              });
    camOption("Photo size", "160 x 120\n320 x 240\n640 x 480", (int)o.photoSize, [](CameraLink::Options &c, int i) {
      if (i >= 0 && i < 3) c.photoSize = (CameraLink::Size)i;
    });
    camOption("Photo format", "JPEG\nLossless PNG (slower)", (int)o.photoFormat, [](CameraLink::Options &c, int i) {
      if (i >= 0 && i < 2) c.photoFormat = (CameraLink::PhotoFormat)i;
    });
    camOption("Radio", "Auto\nLong range\nMaximum speed", (int)o.radio, [](CameraLink::Options &c, int i) {
      if (i >= 0 && i < 3) c.radio = (CameraLink::Radio)i;
    });
    Ui::labelWrap(body_,
                  "Auto picks the fastest radio rate that gets through. Long range is slow but reaches farthest. "
                  "Lossless photos are taken at the sensor's own pixels and take a few seconds to arrive.",
                  Theme::small());
    Ui::toggleRow(body_, "Flip upside down", o.vflip, [](void *, int on) {
      CameraLink::Options c = CameraLink::options();
      c.vflip = on != 0;
      CameraLink::setOptions(c);
    }, nullptr);
    Ui::toggleRow(body_, "Mirror", o.mirror, [](void *, int on) {
      CameraLink::Options c = CameraLink::options();
      c.mirror = on != 0;
      CameraLink::setOptions(c);
    }, nullptr);
  }

  // ------------------------------------------------------------ Camera nodes
  void buildCamera() {
    Ui::labelWrap(body_,
                  "Camera nodes are ESP32-S3 boards with an OV7670 camera. Pair one from the Camera app, or allow "
                  "it when it asks to connect.",
                  Theme::small());
    buildCameraPicture();
    CameraLink::NodeInfo all[CameraLink::kMaxNodes];
    int n = CameraLink::nodes(all, CameraLink::kMaxNodes);
    camN_ = 0;
    for (int i = 0; i < n && camN_ < CameraLink::kMaxTrusted; ++i)
      if (all[i].trusted) camNodes_[camN_++] = all[i];
    Ui::sectionTitle(body_, "Paired nodes");
    if (!camN_) {
      Ui::emptyState(body_, IconId::Camera, "No camera nodes paired yet");
    } else {
      lv_obj_t *list = Ui::card(body_);
      lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
      lv_obj_set_style_pad_row(list, 0, 0);
      for (int i = 0; i < camN_; ++i) {
        const CameraLink::NodeInfo &nd = camNodes_[i];
        char sub[48];
        if (nd.linked) snprintf(sub, sizeof(sub), "Connected, %d dBm", (int)nd.rssi);
        else if (nd.nearby) strlcpy(sub, "In range", sizeof(sub));
        else strlcpy(sub, "Not in range", sizeof(sub));
        if (nd.preferred) strlcat(sub, " - used by Camera", sizeof(sub));
        Ui::RowOpts o;
        o.icon = IconId::Camera;
        o.subtitle = sub;
        o.chevron = true;
        camCtx_[i] = {this, i};
        Ui::listRow(list, nd.alias[0] ? nd.alias : nd.name, o,
                    [](void *ud) {
                      Ctx *c = static_cast<Ctx *>(ud);
                      c->self->camNodeMenu(c->idx);
                    },
                    &camCtx_[i]);
      }
    }
    lv_obj_t *b = Ui::button(body_, "Open Camera", true, [](void *) { AppManager::launch(AppId::Camera); }, nullptr);
    lv_obj_set_width(b, lv_pct(100));
  }

  void camNodeMenu(int idx) {
    if (idx < 0 || idx >= camN_) return;
    camSel_ = idx;
    static const char *const kItems[] = {"Use in Camera", "Rename", "Forget"};
    const CameraLink::NodeInfo &nd = camNodes_[idx];
    Ui::actionSheet(nd.alias[0] ? nd.alias : nd.name, kItems, 3,
                    [](void *ud, int pick) { static_cast<SettingsApp *>(ud)->camNodeAction(pick); }, this);
  }

  void camNodeAction(int pick) {
    if (camSel_ < 0 || camSel_ >= camN_) return;
    const CameraLink::NodeInfo &nd = camNodes_[camSel_];
    if (pick == 0) {
      CameraLink::connect(nd.mac);
      Toast::info("The Camera app will use this node");
      go(Page::Camera);
    } else if (pick == 1) {
      Ui::prompt("Rename camera node", nd.alias[0] ? nd.alias : nd.name, "Save",
                 [](void *ud, const char *text) {
                   SettingsApp *self = static_cast<SettingsApp *>(ud);
                   char clean[17];
                   oslogic::sanitizeText(text, clean, sizeof(clean));
                   CameraLink::rename(self->camNodes_[self->camSel_].mac, clean);
                   Toast::success(clean[0] ? "Name saved" : "Name reset");
                   self->go(Page::Camera);
                 },
                 this);
    } else if (pick == 2) {
      char text[96];
      snprintf(text, sizeof(text), "%s is removed from this device and needs to be paired again.",
               nd.alias[0] ? nd.alias : nd.name);
      Ui::confirm("Forget camera node?", text, "Forget",
                  [](void *ud) {
                    SettingsApp *self = static_cast<SettingsApp *>(ud);
                    CameraLink::forget(self->camNodes_[self->camSel_].mac);
                    Toast::info("Camera node forgotten");
                    self->go(Page::Camera);
                  },
                  this, true);
    }
  }

  // ------------------------------------------------------------ Storage
  void usageCard(const char *name, const char *root) {
    FsUsage u = Storage::usage(root);
    lv_obj_t *c = Ui::card(body_);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, 8, 0);
    char used[24], total[24];
    fmtBytes(u.used, used, sizeof(used));
    fmtBytes(u.total, total, sizeof(total));
    Ui::label(c, name, Theme::title());
    lv_obj_t *bar = Ui::progressBar(c, lv_pct(100), 10);
    lv_bar_set_value(bar, u.total ? (int32_t)(u.used * 100 / u.total) : 0, LV_ANIM_OFF);
    char line[64];
    snprintf(line, sizeof(line), "%s of %s used", used, total);
    Ui::label(c, line, Theme::small());
  }

  void buildStorage() {
    usageCard("Internal (LittleFS)", FS_ROOT);
    if (Storage::sdMounted()) {
      usageCard("SD card", SD_ROOT);
      Ui::RowOpts br;
      br.symbol = LV_SYMBOL_SD_CARD;
      br.subtitle = "Explore folders and files on /sd";
      br.chevron = true;
      Ui::listRow(
          body_, "Browse SD card", br,
          [](void *ud) {
            auto *self = static_cast<SettingsApp *>(ud);
            strlcpy(self->sdPath_, SD_ROOT, sizeof(self->sdPath_));
            self->go(Page::SdBrowser);
          },
          this);
    } else {
      Ui::labelWrap(body_, "No SD card mounted. Insert a FAT32 card and tap Remount SD below.", Theme::small());
    }
    lv_obj_t *rm = Ui::button(
        body_, LV_SYMBOL_REFRESH " Remount SD card", false,
        [](void *ud) {
          auto *self = static_cast<SettingsApp *>(ud);
          if (Storage::remountSd()) Toast::success("SD card mounted");
          else Toast::warning("No SD card detected");
          self->go(Page::Storage);
        },
        this);
    lv_obj_set_width(rm, lv_pct(100));
    char cache[24];
    fmtBytes(Storage::dirSize(FS_ROOT "/cache"), cache, sizeof(cache));
    lv_obj_t *c = Ui::card(body_);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    Kit::kvRow(c, "Offline caches", cache);
    Ui::labelWrap(c, "Weather, news and web pages saved for offline use. They are downloaded again when needed.",
                  Theme::small());
    lv_obj_t *b = Ui::button(body_, LV_SYMBOL_TRASH " Clear caches", true,
                             [](void *ud) {
                               Ui::confirm("Clear caches?", "Offline copies are deleted. Your files stay.", "Clear",
                                           [](void *u) {
                                             if (Storage::clearCaches())
                                               Toast::success("Caches cleared");
                                             else
                                               Toast::error("Could not clear the caches");
                                             static_cast<SettingsApp *>(u)->go(Page::Storage);
                                           },
                                           ud, true);
                             },
                             this);
    lv_obj_set_width(b, lv_pct(100));
  }

  void buildSdBrowser() {
    if (!Storage::sdMounted()) {
      Ui::emptyState(body_, IconId::Files, "No SD card mounted.");
      lv_obj_t *rb = Ui::button(
          body_, LV_SYMBOL_REFRESH " Remount SD card", true,
          [](void *ud) {
            auto *self = static_cast<SettingsApp *>(ud);
            if (Storage::remountSd()) Toast::success("SD card mounted");
            else Toast::warning("No SD card detected");
            self->go(Page::SdBrowser);
          },
          this);
      lv_obj_set_width(rb, lv_pct(100));
      return;
    }
    if (!sdEntries_) {
      sdEntries_ = static_cast<DirEntry *>(heap_caps_calloc(kSdBrowseMax, sizeof(DirEntry), MALLOC_CAP_SPIRAM));
    }
    if (!sdEntries_) {
      Ui::emptyState(body_, IconId::Files, "Out of memory.");
      return;
    }
    if (!sdPath_[0] || !Storage::isDir(sdPath_)) strlcpy(sdPath_, SD_ROOT, sizeof(sdPath_));

    lv_obj_t *hdr = Ui::row(body_, 6);
    lv_obj_set_width(hdr, lv_pct(100));
    lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *pl = Ui::label(hdr, sdPath_, Theme::small());
    lv_label_set_long_mode(pl, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(pl, 1);
    lv_obj_set_width(pl, 10);
    Ui::iconButton(
        hdr, LV_SYMBOL_REFRESH,
        [](void *ud) {
          auto *self = static_cast<SettingsApp *>(ud);
          self->go(Page::SdBrowser);
        },
        this, 36);

    if (strcmp(sdPath_, SD_ROOT) != 0) {
      Ui::RowOpts up;
      up.symbol = LV_SYMBOL_LEFT;
      up.subtitle = "Parent folder";
      Ui::listRow(
          body_, "..", up,
          [](void *ud) {
            auto *self = static_cast<SettingsApp *>(ud);
            char *slash = strrchr(self->sdPath_, '/');
            if (!slash || (size_t)(slash - self->sdPath_) < strlen(SD_ROOT))
              strlcpy(self->sdPath_, SD_ROOT, sizeof(self->sdPath_));
            else *slash = 0;
            self->go(Page::SdBrowser);
          },
          this);
    }

    sdCount_ = Storage::listDir(sdPath_, sdEntries_, kSdBrowseMax);
    if (sdCount_ < 0) sdCount_ = 0;
    if (sdCount_ == 0) {
      Ui::emptyState(body_, IconId::Files, "This folder is empty.");
      return;
    }
    for (int i = 0; i < sdCount_; ++i) {
      const DirEntry &e = sdEntries_[i];
      char sub[40];
      if (e.isDir) strlcpy(sub, "Folder", sizeof(sub));
      else fmtBytes(e.size, sub, sizeof(sub));
      Ui::RowOpts o;
      o.symbol = e.isDir ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_FILE;
      o.subtitle = sub;
      o.chevron = e.isDir;
      o.accentIcon = e.isDir;
      sdCtx_[i] = {this, i};
      Ui::listRow(
          body_, e.name, o,
          [](void *ud) {
            Ctx *c = static_cast<Ctx *>(ud);
            c->self->onSdEntryTap(c->idx);
          },
          &sdCtx_[i]);
    }
    if (sdCount_ == kSdBrowseMax) Ui::label(body_, "Showing first 128 items", Theme::muted());
  }

  void onSdEntryTap(int idx) {
    if (!sdEntries_ || idx < 0 || idx >= sdCount_) return;
    const DirEntry &e = sdEntries_[idx];
    char full[256];
    Storage::joinPath(full, sizeof(full), sdPath_, e.name);
    if (e.isDir) {
      if (strlen(full) >= sizeof(sdPath_)) {
        Toast::warning("Folder path too long");
        return;
      }
      strlcpy(sdPath_, full, sizeof(sdPath_));
      go(Page::SdBrowser);
      return;
    }
    strlcpy(sdSelPath_, full, sizeof(sdSelPath_));
    lv_obj_t *col = Ui::sheet(e.name, 360);
    char sz[24];
    fmtBytes(e.size, sz, sizeof(sz));
    Kit::kvRow(col, "Path", full);
    Kit::kvRow(col, "Size", sz);

    bool isText = Storage::hasExt(e.name, "txt") || Storage::hasExt(e.name, "md") ||
                  Storage::hasExt(e.name, "json") || Storage::hasExt(e.name, "csv") ||
                  Storage::hasExt(e.name, "log") || Storage::hasExt(e.name, "ini");
    if (isText) {
      char preview[256];
      if (Storage::readText(full, preview, sizeof(preview))) {
        char clean[256];
        oslogic::sanitizeText(preview, clean, sizeof(clean));
        lv_obj_t *pc = Ui::card(col);
        Ui::labelWrap(pc, clean[0] ? clean : "(Empty file)", Theme::small());
      }
    }

    if (Storage::hasExt(e.name, "jpg") || Storage::hasExt(e.name, "jpeg") || Storage::hasExt(e.name, "png")) {
      lv_obj_t *ob = Ui::button(
          col, "Open in Photos", true,
          [](void *ud) {
            auto *self = static_cast<SettingsApp *>(ud);
            Ui::closeModal();
            AppManager::launch(AppId::Photos, makeIntent("open_path", self->sdSelPath_));
          },
          this);
      lv_obj_set_width(ob, lv_pct(100));
    } else if (Storage::hasExt(e.name, "mp3") || Storage::hasExt(e.name, "wav")) {
      lv_obj_t *ob = Ui::button(
          col, "Open in Music", true,
          [](void *ud) {
            auto *self = static_cast<SettingsApp *>(ud);
            Ui::closeModal();
            AppManager::launch(AppId::Music, makeIntent("open_path", self->sdSelPath_));
          },
          this);
      lv_obj_set_width(ob, lv_pct(100));
    }
    lv_obj_t *db = Ui::button(
        col, LV_SYMBOL_TRASH " Delete file", false,
        [](void *ud) {
          auto *self = static_cast<SettingsApp *>(ud);
          Ui::closeModal();
          Ui::confirm(
              "Delete file?", self->sdSelPath_, "Delete",
              [](void *u) {
                auto *s = static_cast<SettingsApp *>(u);
                if (Storage::remove(s->sdSelPath_)) Toast::success("Deleted");
                else Toast::error("Delete failed");
                s->go(Page::SdBrowser);
              },
              self, true);
        },
        this);
    lv_obj_set_width(db, lv_pct(100));
    lv_obj_set_style_text_color(db, Theme::pal().error, 0);
  }

  // ------------------------------------------------------------ Reset
  void buildReset() {
    Ui::labelWrap(body_, "Both actions ask twice and then restart the device.", Theme::small());
    lv_obj_t *c = Ui::card(body_);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, 8, 0);
    Ui::label(c, "Reset all settings", Theme::title());
    Ui::labelWrap(c, "Erases Wi-Fi networks, PIN, theme, time zone and every app preference (NVS). Files stay.",
                  Theme::small());
    lv_obj_t *b = Ui::button(c, "Reset settings", false,
                             [](void *ud) { static_cast<SettingsApp *>(ud)->askReset(false); }, this);
    lv_obj_set_width(b, lv_pct(100));
    lv_obj_set_style_text_color(b, Theme::pal().error, 0);

    c = Ui::card(body_);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, 8, 0);
    Ui::label(c, "Erase user data", Theme::title());
    Ui::labelWrap(c,
                  "Deletes notes, messages, mail, contacts, calendar, photos, recordings and other files on the "
                  "internal storage. The SD card is not touched.",
                  Theme::small());
    b = Ui::button(c, "Erase data", false, [](void *ud) { static_cast<SettingsApp *>(ud)->askReset(true); }, this);
    lv_obj_set_width(b, lv_pct(100));
    lv_obj_set_style_text_color(b, Theme::pal().error, 0);
  }

  void askReset(bool data) {
    resetData_ = data;
    Ui::confirm(data ? "Erase user data?" : "Reset all settings?",
                data ? "Your files on the internal storage are deleted. This cannot be undone."
                     : "Every setting returns to its default. This cannot be undone.",
                "Continue",
                [](void *ud) {
                  Ui::prompt("Type RESET to confirm", "", "Confirm",
                             [](void *u, const char *t) { static_cast<SettingsApp *>(u)->doReset(t); }, ud);
                },
                this, true);
  }

  void doReset(const char *typed) {
    if (!typed || strcmp(typed, "RESET") != 0) {
      Toast::warning("Not confirmed - nothing was changed");
      return;
    }
    bool ok = true;
    if (resetData_)
      ok = Storage::eraseUserData();
    else
      Settings::eraseAll();
    if (!ok) {
      Toast::error("Erase failed");
      return;
    }
    Toast::success("Done. Restarting...");
    if (!rebootTimer_) {
      rebootTimer_ = lv_timer_create([](lv_timer_t *) { esp_restart(); }, 1200, nullptr);
      lv_timer_set_repeat_count(rebootTimer_, 1);
    }
  }

  // ------------------------------------------------------------ deferred saves (sliders)
  void saveSoon() {
    if (saveTimer_) {
      lv_timer_reset(saveTimer_);
      return;
    }
    saveTimer_ = lv_timer_create(
        [](lv_timer_t *t) {
          SettingsApp *self = static_cast<SettingsApp *>(t->user_data);
          self->saveTimer_ = nullptr; // repeat count 1: LVGL deletes the timer after this call
          self->flushPending();
        },
        700, this);
    lv_timer_set_repeat_count(saveTimer_, 1);
  }

  void flushPending() {
    if (pendBright_ < 0 && pendVol_ < 0 && pendAlarm_ < 0 && pendLed_ < 0) return;
    int br = pendBright_, vol = pendVol_, al = pendAlarm_, led = pendLed_;
    Settings::update([br, vol, al, led](SysSettings &c) {
      if (br >= 0) c.bright = (uint8_t)br;
      if (vol >= 0) c.vol = (uint8_t)vol;
      if (al >= 0) c.alarmvol = (uint8_t)al;
      if (led >= 0) c.ledBr = (uint8_t)led;
    });
    pendBright_ = pendVol_ = pendAlarm_ = pendLed_ = -1;
  }

  // state
  Page page_ = Page::Main;
  Ui::Header hdr_{};
  lv_obj_t *body_ = nullptr;
  lv_obj_t *wifiInfo_ = nullptr, *scanList_ = nullptr, *savedList_ = nullptr, *pingInput_ = nullptr,
           *pingLbl_ = nullptr;
  lv_obj_t *timeLbl_ = nullptr, *ntpInput_ = nullptr, *nickInput_ = nullptr;
  WifiScanEntry scan_[kScanMax];
  int scanN_ = 0;
  bool scanning_ = false;
  Ctx scanCtx_[kScanMax];
  Ctx savedCtx_[WifiStore::kMax];
  Ctx navCtx_[12];
  int navN_ = 0;
  Ctx ledCtx_[3];
  CameraLink::NodeInfo camNodes_[CameraLink::kMaxTrusted];
  Ctx camCtx_[CameraLink::kMaxTrusted];
  int camN_ = 0, camSel_ = -1;
  int savedSel_ = 0;
  char joinSsid_[33] = {0};
  uint32_t pingReq_ = 0;
  PinAction pinAction_ = PinAction::Change;
  char newPin_[5] = {0};
  time_t manualDay_ = 0;
  char zoneOpts_[1536];
  bool resetData_ = false;
  lv_timer_t *saveTimer_ = nullptr, *rebootTimer_ = nullptr;
  int pendBright_ = -1, pendVol_ = -1, pendAlarm_ = -1, pendLed_ = -1;
  DirEntry *sdEntries_ = nullptr;
  int sdCount_ = 0;
  Ctx sdCtx_[kSdBrowseMax];
  char sdPath_[192] = SD_ROOT;
  char sdSelPath_[256] = {0};
};
} // namespace

AppBase *createSettingsApp() { return new (std::nothrow) SettingsApp(); }
