#include "Onboarding.h"

#include <lvgl.h>
#include <stdio.h>
#include <string.h>

#include "Keyboard.h"
#include "NetService.h"
#include "Settings.h"
#include "Shell.h"
#include "SystemState.h"
#include "Theme.h"
#include "Toast.h"
#include "VectorIcons.h"
#include "Widgets.h"

namespace {
enum Step : int { Welcome = 0, Look, Name, Wifi, City, Security, Done, StepCount };

void (*s_onDone)() = nullptr;
lv_obj_t *s_root = nullptr;
lv_obj_t *s_page = nullptr;
lv_obj_t *s_dots[StepCount] = {nullptr};
lv_obj_t *s_next = nullptr;
lv_obj_t *s_skip = nullptr;
lv_obj_t *s_nameTa = nullptr;
lv_obj_t *s_cityTa = nullptr;
lv_obj_t *s_wifiList = nullptr;
lv_obj_t *s_wifiStatus = nullptr;
lv_obj_t *s_themeCards[Theme::kCount] = {nullptr};
lv_obj_t *s_pinState = nullptr;
int s_step = Welcome;
char s_pendingSsid[33] = "";
WifiScanEntry s_scan[12];
int s_scanCount = 0;

void showStep(int step);

void setDots() {
  for (int i = 0; i < StepCount; ++i) {
    bool on = i == s_step;
    lv_obj_set_size(s_dots[i], on ? 18 : 6, 6);
    lv_obj_set_style_bg_color(s_dots[i], on ? Theme::pal().accent : Theme::pal().muted, 0);
  }
}

lv_obj_t *heading(const char *title, const char *text, IconId icon) {
  lv_obj_t *col = s_page;
  lv_obj_t *disc = lv_obj_create(col);
  lv_obj_remove_style_all(disc);
  lv_obj_add_style(disc, Theme::accent(), 0);
  lv_obj_set_style_radius(disc, 18, 0);
  lv_obj_set_size(disc, 64, 64);
  lv_obj_t *ic = VectorIcons::create(disc, icon, 34, Theme::iconInk());
  lv_obj_center(ic);
  lv_obj_t *t = Ui::label(col, title, Theme::big());
  lv_obj_set_style_text_font(t, Theme::font20(), 0);
  if (text) {
    lv_obj_t *d = Ui::labelWrap(col, text, Theme::muted());
    lv_obj_set_style_text_align(d, LV_TEXT_ALIGN_LEFT, 0);
  }
  return col;
}

// ---------------------------------------------------------------- persistence of each step
void commitStep() {
  if (s_step == Name && s_nameTa) {
    const char *n = lv_textarea_get_text(s_nameTa);
    if (n && n[0]) {
      char nick[17];
      strlcpy(nick, n, sizeof(nick));
      Settings::update([&nick](SysSettings &s) { strlcpy(s.nick, nick, sizeof(s.nick)); });
    }
  } else if (s_step == City && s_cityTa) {
    const char *c = lv_textarea_get_text(s_cityTa);
    if (c && c[0]) {
      Settings::setStr("weather", "city", c);
      Settings::remove("weather", "lat"); // the Weather app geocodes the new name on first open
      Settings::remove("weather", "lon");
    }
  }
  Keyboard::hide();
}

void finish() {
  Settings::update([](SysSettings &s) { s.onboarded = true; });
  Keyboard::hide();
  lv_obj_del_async(s_root);
  s_root = nullptr;
  s_page = nullptr;
  if (s_onDone) s_onDone();
}

void nextCb(void *) {
  commitStep();
  if (s_step + 1 >= StepCount) finish();
  else showStep(s_step + 1);
}

void skipCb(void *) {
  Keyboard::hide();
  if (s_step + 1 >= StepCount) finish();
  else showStep(s_step + 1);
}

// ---------------------------------------------------------------- Look
void markTheme() {
  for (int i = 0; i < Theme::kCount; ++i) {
    lv_obj_set_style_border_width(s_themeCards[i], i == Theme::current() ? 3 : 1, 0);
    lv_obj_set_style_border_color(s_themeCards[i], i == Theme::current() ? Theme::pal().accent : Theme::pal().divider, 0);
  }
}

void themeTapped(lv_event_t *e) {
  int idx = (int)(intptr_t)lv_event_get_user_data(e);
  Shell::applyTheme((uint8_t)idx);
  markTheme();
  setDots();
}

void buildLook() {
  heading("Pick a look", "You can change it any time in Settings or the Control Center.", IconId::Colors);
  static const uint32_t kSwatch[Theme::kCount][3] = {
      {0x0D0E12, 0x1B1E26, 0xFF6B1A},
      {0x181818, 0x2C2B2C, 0xFB7040},
      {0xF2F3F7, 0xFFFFFF, 0xFF6B1A},
      {0x0B0814, 0x1A1430, 0xA855F7}};
  // four cards across the 280 px page: 4 x 64 + 3 x 8
  lv_obj_t *row = Ui::row(s_page, 8);
  lv_obj_set_width(row, lv_pct(100));
  for (int i = 0; i < Theme::kCount; ++i) {
    lv_obj_t *c = lv_obj_create(row);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, 64, 104);
    lv_obj_set_style_radius(c, 14, 0);
    lv_obj_set_style_bg_color(c, lv_color_hex(kSwatch[i][0]), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_border_opa(c, LV_OPA_COVER, 0);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
    for (int k = 0; k < 4; ++k) {
      lv_obj_t *sq = lv_obj_create(c);
      lv_obj_remove_style_all(sq);
      lv_obj_set_size(sq, 20, 20);
      lv_obj_set_style_radius(sq, 6, 0);
      lv_obj_set_style_bg_color(sq, lv_color_hex(kSwatch[i][(k == 0 || k == 3) ? 2 : 1]), 0);
      lv_obj_set_style_bg_opa(sq, LV_OPA_COVER, 0);
      lv_obj_set_pos(sq, 9 + (k % 2) * 26, 10 + (k / 2) * 26);
      lv_obj_clear_flag(sq, LV_OBJ_FLAG_CLICKABLE);
    }
    lv_obj_t *l = lv_label_create(c);
    lv_label_set_text(l, Theme::name(i));
    lv_obj_set_style_text_font(l, Theme::font12(), 0);
    lv_obj_set_style_text_color(l, i == 2 ? lv_color_hex(0x12141A) : lv_color_hex(0xF5F7FA), 0);
    lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -8);
    lv_obj_add_event_cb(c, themeTapped, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    s_themeCards[i] = c;
  }
  markTheme();
}

// ---------------------------------------------------------------- Wi-Fi
void wifiConnectTo(const char *ssid, bool secured) {
  strlcpy(s_pendingSsid, ssid, sizeof(s_pendingSsid));
  if (!secured) {
    NetService::connect(s_pendingSsid, "");
    WifiStore::add(s_pendingSsid, "");
    lv_label_set_text_fmt(s_wifiStatus, "Connecting to %s ...", s_pendingSsid);
    return;
  }
  char title[64];
  snprintf(title, sizeof(title), "Password for %s", ssid);
  Ui::prompt(title, "", "Connect",
             [](void *, const char *pass) {
               NetService::connect(s_pendingSsid, pass);
               WifiStore::add(s_pendingSsid, pass);
               if (s_wifiStatus) lv_label_set_text_fmt(s_wifiStatus, "Connecting to %s ...", s_pendingSsid);
             },
             nullptr, Ui::InputKind::Password);
}

void fillScanList() {
  if (!s_wifiList) return;
  lv_obj_clean(s_wifiList);
  if (s_scanCount == 0) {
    Ui::label(s_wifiList, "No networks found yet.", Theme::muted());
    return;
  }
  for (int i = 0; i < s_scanCount; ++i) {
    char right[16];
    snprintf(right, sizeof(right), "%d dBm", s_scan[i].rssi);
    Ui::RowOpts o;
    o.icon = IconId::Wifi;
    o.right = right;
    o.subtitle = s_scan[i].secured ? LV_SYMBOL_EYE_CLOSE " secured" : "open";
    Ui::listRow(s_wifiList, s_scan[i].ssid, o,
                [](void *ud) {
                  int idx = (int)(intptr_t)ud;
                  if (idx < s_scanCount) wifiConnectTo(s_scan[idx].ssid, s_scan[idx].secured != 0);
                },
                (void *)(intptr_t)i);
  }
}

void wifiStatusText() {
  if (!s_wifiStatus) return;
  SystemStateData st = SystemState::snapshot();
  if (st.wifiConnected) lv_label_set_text_fmt(s_wifiStatus, LV_SYMBOL_OK " Connected to %s", st.ssid);
  else if (st.wifiConnecting) lv_label_set_text(s_wifiStatus, "Connecting ...");
  else lv_label_set_text(s_wifiStatus, "Not connected. Wi-Fi is optional: Messages and Mail work device to device.");
}

void buildWifi() {
  heading("Wi-Fi", "Connect for the clock, weather, news and the browser.", IconId::Wifi);
  s_wifiStatus = Ui::labelWrap(s_page, "", Theme::small());
  wifiStatusText();
  lv_obj_t *scan = Ui::button(
      s_page, LV_SYMBOL_REFRESH " Scan", false,
      [](void *) {
        if (s_wifiList) {
          lv_obj_clean(s_wifiList);
          Ui::label(s_wifiList, "Scanning ...", Theme::muted());
        }
        NetService::scan();
      },
      nullptr);
  lv_obj_set_width(scan, lv_pct(100));
  s_wifiList = Ui::plain(s_page);
  lv_obj_set_size(s_wifiList, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(s_wifiList, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(s_wifiList, 6, 0);
  fillScanList();
  if (s_scanCount == 0) NetService::scan();
}

// ---------------------------------------------------------------- Security
void pinText() {
  if (!s_pinState) return;
  lv_label_set_text(s_pinState, Settings::get().pinOn ? LV_SYMBOL_OK " PIN is set" : "No PIN - slide to unlock only");
}

void buildSecurity() {
  heading("Screen lock", "Protect the lock screen with a 4-digit PIN. Five wrong tries lock input for 30 seconds.",
          IconId::Lock);
  s_pinState = Ui::label(s_page, "", Theme::muted());
  pinText();
  lv_obj_t *b = Ui::button(
      s_page, "Set PIN", true,
      [](void *) {
        Ui::prompt("New 4-digit PIN", "", "Save",
                   [](void *, const char *pin) {
                     size_t n = strlen(pin);
                     bool ok = n == 4;
                     for (size_t i = 0; i < n && ok; ++i) ok = pin[i] >= '0' && pin[i] <= '9';
                     if (!ok) {
                       Toast::error("The PIN needs exactly 4 digits");
                       return;
                     }
                     Settings::setPin(pin);
                     Toast::success("PIN saved");
                     pinText();
                   },
                   nullptr, Ui::InputKind::Number);
      },
      nullptr);
  lv_obj_set_width(b, lv_pct(100));
}

void showStep(int step) {
  s_step = step;
  s_nameTa = s_cityTa = s_wifiList = s_wifiStatus = s_pinState = nullptr;
  for (auto &c : s_themeCards) c = nullptr;
  lv_obj_clean(s_page);
  lv_obj_scroll_to_y(s_page, 0, LV_ANIM_OFF);
  SysSettings set = Settings::get();
  switch (step) {
  case Welcome:
    heading("Welcome to PocketlumeOS",
            "A pocket smartphone OS with 44 apps. A few quick steps and you're in.\n\n"
            "Gestures: tap the bar at the bottom to go home, swipe up on it for recent apps, "
            "swipe right from the left edge to go back, pull down from the top for quick controls.",
            IconId::Star);
    break;
  case Look: buildLook(); break;
  case Name:
    heading("Your name", "Shown to nearby PocketlumeOS devices in Messages, Phone and Mail.", IconId::Person);
    s_nameTa = Ui::input(s_page, "Nickname", Ui::InputKind::Text, 16);
    lv_textarea_set_text(s_nameTa, set.nick);
    Ui::onInputDone(s_nameTa, nextCb, nullptr);
    break;
  case Wifi: buildWifi(); break;
  case City: {
    heading("Weather city", "Used by Weather and the lock screen. Change it later in the Weather app.",
            IconId::WxPartlyDay);
    s_cityTa = Ui::input(s_page, "City", Ui::InputKind::Text, 39);
    char city[40];
    Settings::getStr("weather", "city", city, sizeof(city), "Tirana");
    lv_textarea_set_text(s_cityTa, city);
    Ui::onInputDone(s_cityTa, nextCb, nullptr);
    break;
  }
  case Security: buildSecurity(); break;
  case Done:
    heading("All set",
            "Long-press any app tile for a short description. About & Help has the hardware checks "
            "and the user guide.",
            IconId::Star);
    break;
  default: break;
  }
  Ui::setButtonText(s_next, step == Done ? "Start" : "Next");
  bool skippable = step == Wifi || step == Security;
  if (skippable) lv_obj_clear_flag(s_skip, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(s_skip, LV_OBJ_FLAG_HIDDEN);
  setDots();
}
} // namespace

namespace Onboarding {

void start(void (*onDone)()) {
  s_onDone = onDone;
  s_root = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(s_root);
  lv_obj_add_style(s_root, Theme::screen(), 0);
  lv_obj_set_size(s_root, 320, 452);
  lv_obj_set_pos(s_root, 0, 28);
  lv_obj_clear_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(s_root, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_move_background(s_root);

  s_page = Ui::column(s_root, 12);
  lv_obj_set_size(s_page, 320, 452 - 84);
  lv_obj_set_pos(s_page, 0, 0);
  lv_obj_set_style_pad_all(s_page, 20, 0);

  lv_obj_t *dots = Ui::plain(s_root);
  lv_obj_set_size(dots, 320, 10);
  lv_obj_set_pos(dots, 0, 452 - 80);
  lv_obj_set_flex_flow(dots, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(dots, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(dots, 6, 0);
  for (int i = 0; i < StepCount; ++i) {
    s_dots[i] = lv_obj_create(dots);
    lv_obj_remove_style_all(s_dots[i]);
    lv_obj_set_style_radius(s_dots[i], 3, 0);
    lv_obj_set_style_bg_opa(s_dots[i], LV_OPA_COVER, 0);
  }
  s_skip = Ui::button(s_root, "Skip", false, skipCb, nullptr);
  lv_obj_set_size(s_skip, 132, 48);
  lv_obj_set_pos(s_skip, 20, 452 - 62);
  s_next = Ui::button(s_root, "Next", true, nextCb, nullptr);
  lv_obj_set_size(s_next, 132, 48);
  lv_obj_set_pos(s_next, 168, 452 - 62);
  showStep(Welcome);
}

bool active() { return s_root != nullptr; }

bool onEvent(const UiEvent &ev) {
  if (!s_root) return false;
  if (ev.type == EventType::WifiScanDone) {
    const WifiScanEntry *e = static_cast<const WifiScanEntry *>(ev.payload);
    int n = ev.i0;
    s_scanCount = 0;
    for (int i = 0; e && i < n && s_scanCount < (int)(sizeof(s_scan) / sizeof(s_scan[0])); ++i) {
      if (!e[i].ssid[0]) continue;
      s_scan[s_scanCount++] = e[i];
    }
    fillScanList();
    return true;
  }
  if (ev.type == EventType::NetStatus) {
    wifiStatusText();
    return false; // the shell still refreshes the status bar
  }
  return false;
}

} // namespace Onboarding
