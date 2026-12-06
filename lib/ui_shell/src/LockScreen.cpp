#include <initializer_list>
#include "LockScreen.h"

#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <stdio.h>
#include <string.h>

#include "AudioService.h"
#include "MediaCard.h"
#include "MediaSession.h"
#include "NetService.h"
#include "Notifications.h"
#include "Settings.h"
#include "Storage.h"
#include "Theme.h"
#include "TimeService.h"
#include "VectorIcons.h"
#include "Widgets.h"
#include "os_logic/misc.h"

namespace {
void (*s_onUnlocked)() = nullptr;
lv_obj_t *s_root = nullptr;
lv_obj_t *s_clock = nullptr;
lv_obj_t *s_date = nullptr;
lv_obj_t *s_wxPill = nullptr;
lv_obj_t *s_wxIcon = nullptr;
lv_obj_t *s_wxText = nullptr;
lv_obj_t *s_notifs = nullptr;
lv_obj_t *s_media = nullptr; // media card: controls only, never opens or unlocks anything
uint32_t s_lastPlayMs = 0;   // lv_tick when something was last seen playing
bool s_everPlayed = false;
lv_obj_t *s_track = nullptr;
lv_obj_t *s_knob = nullptr;
lv_obj_t *s_hint = nullptr;
lv_obj_t *s_pinPanel = nullptr;
lv_obj_t *s_dots[4] = {nullptr};
lv_obj_t *s_pinMsg = nullptr;
lv_timer_t *s_timer = nullptr;
char s_pin[5] = "";
int s_fails = 0;
uint32_t s_lockoutUntil = 0;
uint32_t s_notifVersion = 0;
char s_lastClock[12] = "";
lv_coord_t s_dragStart = 0;
lv_coord_t s_knobStart = 0;

constexpr lv_coord_t kTrackW = 280;
constexpr lv_coord_t kKnob = 48;
constexpr lv_coord_t kTravel = kTrackW - kKnob - 8;

void finishUnlock() {
  LockScreen::hide();
  if (s_onUnlocked) s_onUnlocked();
}

// ---------------------------------------------------------------- weather pill (cache written by the Weather app)
void loadWeather() {
  time_t at = 0;
  char *body = NetService::cacheRead("weather", &at);
  if (!body) {
    lv_obj_add_flag(s_wxPill, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  JsonDocument filter;
  filter["current"]["temperature_2m"] = true;
  filter["current"]["weather_code"] = true;
  filter["current"]["is_day"] = true;
  JsonDocument doc(Json::psram());
  DeserializationError err = deserializeJson(doc, body, DeserializationOption::Filter(filter));
  heap_caps_free(body);
  if (err || doc["current"].isNull()) {
    lv_obj_add_flag(s_wxPill, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  float t = doc["current"]["temperature_2m"] | 0.0f;
  int code = doc["current"]["weather_code"] | 0;
  bool day = (doc["current"]["is_day"] | 1) != 0;
  char city[40];
  Settings::getStr("weather", "city", city, sizeof(city), "Tirana");
  SysSettings s = Settings::get();
  char buf[64];
  snprintf(buf, sizeof(buf), "%.0f\xC2\xB0%c  %s", (double)t, s.tempUnit ? 'F' : 'C', city);
  lv_label_set_text(s_wxText, buf);
  VectorIcons::setIcon(s_wxIcon, VectorIcons::weather((uint8_t)oslogic::weatherGroup(code), day), 22);
  lv_obj_clear_flag(s_wxPill, LV_OBJ_FLAG_HIDDEN);
}

void loadNotifs() {
  s_notifVersion = NotificationCenter::version();
  lv_obj_clean(s_notifs);
  int n = NotificationCenter::count();
  int shown = lv_obj_has_flag(s_media, LV_OBJ_FLAG_HIDDEN) ? 3 : 1; // the media card takes the room of two
  for (int i = 0; i < n && i < shown; ++i) {
    Notification nt;
    if (!NotificationCenter::get(i, nt)) continue;
    lv_obj_t *c = Ui::card(s_notifs);
    lv_obj_set_style_pad_all(c, 10, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_80, 0);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, 2, 0);
    char head[80], ago[24];
    TimeService::formatAgo(ago, sizeof(ago), nt.ts);
    snprintf(head, sizeof(head), "%s  -  %s", nt.app, ago);
    Ui::label(c, head, Theme::small());
    lv_obj_t *t = Ui::label(c, nt.title, nullptr);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_width(t, lv_pct(100));
  }
  if (n > shown) {
    char more[32];
    snprintf(more, sizeof(more), "+%d more", n - shown);
    lv_obj_t *l = Ui::label(s_notifs, more, Theme::small());
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(l, lv_pct(100));
  }
}

// Shown while something plays, or was paused less than 10 minutes ago, and
// hidden under the PIN keypad.
void updateMedia() {
  MediaSession::Info i = MediaSession::info();
  uint32_t now = lv_tick_get();
  bool has = i.source != MediaSession::Source::None;
  if (has && i.playing) {
    s_lastPlayMs = now;
    s_everPlayed = true;
  }
  if (!s_media) return;
  bool recent = i.playing || (s_everPlayed && (int32_t)(now - s_lastPlayMs) < 10 * 60 * 1000);
  bool show = has && recent && lv_obj_has_flag(s_pinPanel, LV_OBJ_FLAG_HIDDEN);
  bool shown = !lv_obj_has_flag(s_media, LV_OBJ_FLAG_HIDDEN);
  if (show != shown) {
    if (show) lv_obj_clear_flag(s_media, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_media, LV_OBJ_FLAG_HIDDEN);
    loadNotifs(); // one notification with the card, three without
  }
  if (show) MediaCard::update(s_media);
}

void updateClock(bool force) {
  SysSettings s = Settings::get();
  char c[12];
  if (TimeService::valid()) TimeService::formatClockNow(c, sizeof(c), s.h24);
  else strlcpy(c, "--:--", sizeof(c));
  if (!force && !strcmp(c, s_lastClock)) return;
  strlcpy(s_lastClock, c, sizeof(s_lastClock));
  lv_label_set_text(s_clock, c);
  if (TimeService::valid()) {
    struct tm t;
    TimeService::localNow(t);
    char d[48];
    TimeService::formatDateLong(d, sizeof(d), t);
    lv_label_set_text(s_date, d);
  } else {
    lv_label_set_text(s_date, "Clock not set - connect Wi-Fi or set it in Settings");
  }
}

// ---------------------------------------------------------------- PIN keypad
void setDots() {
  size_t n = strlen(s_pin);
  for (int i = 0; i < 4; ++i) {
    lv_obj_set_style_bg_opa(s_dots[i], (size_t)i < n ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
  }
}

void shake() {
  lv_anim_t a;
  lv_anim_init(&a);
  lv_anim_set_var(&a, lv_obj_get_parent(s_dots[0]));
  lv_anim_set_values(&a, -14, 14);
  lv_anim_set_time(&a, 50);
  lv_anim_set_playback_time(&a, 50);
  lv_anim_set_repeat_count(&a, 3);
  lv_anim_set_exec_cb(&a, [](void *o, int32_t v) { lv_obj_set_style_translate_x(static_cast<lv_obj_t *>(o), (lv_coord_t)v, 0); });
  lv_anim_set_ready_cb(&a, [](lv_anim_t *an) { lv_obj_set_style_translate_x(static_cast<lv_obj_t *>(an->var), 0, 0); });
  lv_anim_start(&a);
}

void pinMessage() {
  uint32_t now = lv_tick_get();
  if (s_lockoutUntil && (int32_t)(s_lockoutUntil - now) > 0) {
    lv_label_set_text_fmt(s_pinMsg, "Too many attempts. Try again in %lu s",
                          (unsigned long)((s_lockoutUntil - now + 999) / 1000));
    lv_obj_add_style(s_pinMsg, Theme::error(), 0);
  } else {
    s_lockoutUntil = 0;
    if (s_fails) lv_label_set_text_fmt(s_pinMsg, "Wrong PIN (%d of 5)", s_fails);
    else lv_label_set_text(s_pinMsg, "Enter PIN");
    lv_obj_remove_style(s_pinMsg, Theme::error(), 0);
  }
}

void pinKey(lv_event_t *e) {
  lv_obj_t *bm = lv_event_get_target(e);
  uint16_t id = lv_btnmatrix_get_selected_btn(bm);
  const char *t = lv_btnmatrix_get_btn_text(bm, id);
  if (!t) return;
  if (s_lockoutUntil && (int32_t)(s_lockoutUntil - lv_tick_get()) > 0) {
    shake();
    return;
  }
  AudioService::keyClick();
  if (!strcmp(t, LV_SYMBOL_BACKSPACE)) {
    size_t n = strlen(s_pin);
    if (n) s_pin[n - 1] = 0;
  } else if (!strcmp(t, LV_SYMBOL_CLOSE)) {
    s_pin[0] = 0;
    lv_obj_add_flag(s_pinPanel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_track, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_x(s_knob, 4);
    updateMedia();
  } else if (strlen(s_pin) < 4) {
    strncat(s_pin, t, 1);
  }
  setDots();
  if (strlen(s_pin) == 4) {
    if (Settings::checkPin(s_pin)) {
      s_fails = 0;
      s_pin[0] = 0;
      setDots();
      finishUnlock();
      return;
    }
    s_pin[0] = 0;
    ++s_fails;
    if (s_fails >= 5) {
      s_fails = 0;
      s_lockoutUntil = lv_tick_get() + 30000;
    }
    AudioService::playSequence(SoundId::Error);
    shake();
    setDots();
  }
  pinMessage();
}

void buildPinPanel() {
  s_pinPanel = Ui::plain(s_root);
  lv_obj_set_size(s_pinPanel, 320, 360);
  lv_obj_align(s_pinPanel, LV_ALIGN_BOTTOM_MID, 0, -6);
  s_pinMsg = Ui::label(s_pinPanel, "Enter PIN", Theme::text());
  lv_obj_align(s_pinMsg, LV_ALIGN_TOP_MID, 0, 0);
  lv_obj_t *dotsRow = Ui::plain(s_pinPanel);
  lv_obj_set_size(dotsRow, 120, 20);
  lv_obj_align(dotsRow, LV_ALIGN_TOP_MID, 0, 26);
  for (int i = 0; i < 4; ++i) {
    s_dots[i] = Ui::plain(dotsRow);
    lv_obj_set_size(s_dots[i], 14, 14);
    lv_obj_set_style_radius(s_dots[i], LV_RADIUS_CIRCLE, 0);
    lv_obj_add_style(s_dots[i], Theme::indicator(), 0);
    lv_obj_set_style_border_color(s_dots[i], Theme::pal().accent, 0);
    lv_obj_set_style_border_width(s_dots[i], 2, 0);
    lv_obj_set_pos(s_dots[i], 6 + i * 28, 3);
  }
  static const char *const kMap[] = {"1", "2", "3", "\n", "4", "5", "6", "\n", "7", "8", "9", "\n",
                                     LV_SYMBOL_CLOSE, "0", LV_SYMBOL_BACKSPACE, ""};
  lv_obj_t *bm = lv_btnmatrix_create(s_pinPanel);
  lv_btnmatrix_set_map(bm, const_cast<const char **>(kMap));
  lv_obj_remove_style_all(bm);
  lv_obj_set_size(bm, 3 * 64 + 2 * 18, 4 * 64 + 3 * 10);
  lv_obj_set_style_pad_column(bm, 18, 0);
  lv_obj_set_style_pad_row(bm, 10, 0);
  lv_obj_add_style(bm, Theme::tile(), LV_PART_ITEMS);
  lv_obj_set_style_radius(bm, LV_RADIUS_CIRCLE, LV_PART_ITEMS);
  lv_obj_add_style(bm, Theme::tilePressed(), LV_PART_ITEMS | LV_STATE_PRESSED);
  lv_obj_set_style_text_font(bm, Theme::font20(), LV_PART_ITEMS);
  lv_obj_align(bm, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_btnmatrix_set_btn_ctrl_all(bm, LV_BTNMATRIX_CTRL_NO_REPEAT);
  lv_obj_add_event_cb(bm, pinKey, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_add_flag(s_pinPanel, LV_OBJ_FLAG_HIDDEN);
}

// ---------------------------------------------------------------- slide to unlock
void knobEvent(lv_event_t *e) {
  lv_indev_t *in = lv_indev_get_act();
  if (!in) return;
  lv_point_t p;
  lv_indev_get_point(in, &p);
  lv_event_code_t c = lv_event_get_code(e);
  if (c == LV_EVENT_PRESSED) {
    s_dragStart = p.x;
    s_knobStart = lv_obj_get_x(s_knob);
    lv_anim_del(s_knob, nullptr);
  } else if (c == LV_EVENT_PRESSING) {
    lv_coord_t x = s_knobStart + (p.x - s_dragStart);
    if (x < 4) x = 4;
    if (x > 4 + kTravel) x = 4 + kTravel;
    lv_obj_set_x(s_knob, x);
    lv_obj_set_style_opa(s_hint, (lv_opa_t)(255 - (x - 4) * 255 / kTravel), 0);
  } else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
    lv_coord_t x = lv_obj_get_x(s_knob) - 4;
    if (x * 100 >= kTravel * 90) {
      SysSettings s = Settings::get();
      if (s.pinOn) {
        lv_obj_add_flag(s_track, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_pinPanel, LV_OBJ_FLAG_HIDDEN);
        s_pin[0] = 0;
        setDots();
        pinMessage();
        updateMedia();
      } else {
        finishUnlock();
      }
      return;
    }
    lv_anim_t a; // spring back
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_knob);
    lv_anim_set_values(&a, lv_obj_get_x(s_knob), 4);
    lv_anim_set_time(&a, 220);
    lv_anim_set_path_cb(&a, lv_anim_path_overshoot);
    lv_anim_set_exec_cb(&a, [](void *o, int32_t v) { lv_obj_set_x(static_cast<lv_obj_t *>(o), (lv_coord_t)v); });
    lv_anim_start(&a);
    lv_obj_set_style_opa(s_hint, LV_OPA_COVER, 0);
  }
}

void shimmer() {
  lv_anim_t a;
  lv_anim_init(&a);
  lv_anim_set_var(&a, s_hint);
  lv_anim_set_values(&a, 110, 255);
  lv_anim_set_time(&a, 900);
  lv_anim_set_playback_time(&a, 900);
  lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
  lv_anim_set_exec_cb(&a, [](void *o, int32_t v) { lv_obj_set_style_text_opa(static_cast<lv_obj_t *>(o), (lv_opa_t)v, 0); });
  lv_anim_start(&a);
}

void tick(lv_timer_t *) {
  if (!s_root) return;
  if (lv_obj_has_flag(s_root, LV_OBJ_FLAG_HIDDEN)) {
    updateMedia(); // keeps the "last played" time while unlocked
    return;
  }
  updateMedia();
  updateClock(false);
  if (s_notifVersion != NotificationCenter::version()) loadNotifs();
  if (s_lockoutUntil && !lv_obj_has_flag(s_pinPanel, LV_OBJ_FLAG_HIDDEN)) pinMessage();
}
} // namespace

namespace LockScreen {

void begin(void (*onUnlocked)()) {
  s_onUnlocked = onUnlocked;
  s_root = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(s_root);
  lv_obj_add_style(s_root, Theme::screen(), 0);
  lv_obj_set_size(s_root, 320, 452);
  lv_obj_set_pos(s_root, 0, 28);
  lv_obj_clear_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(s_root, LV_OBJ_FLAG_CLICKABLE);

  s_clock = Ui::label(s_root, "--:--", Theme::huge());
  lv_obj_align(s_clock, LV_ALIGN_TOP_MID, 0, 28);
  s_date = Ui::label(s_root, "", Theme::muted());
  lv_obj_set_style_text_font(s_date, Theme::font16(), 0);
  lv_label_set_long_mode(s_date, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(s_date, 290);
  lv_obj_set_style_text_align(s_date, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(s_date, LV_ALIGN_TOP_MID, 0, 90);

  s_wxPill = Ui::plain(s_root);
  lv_obj_add_style(s_wxPill, Theme::tile(), 0);
  lv_obj_set_style_radius(s_wxPill, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_pad_hor(s_wxPill, 12, 0);
  lv_obj_set_style_pad_ver(s_wxPill, 5, 0);
  lv_obj_set_size(s_wxPill, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(s_wxPill, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(s_wxPill, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(s_wxPill, 6, 0);
  s_wxIcon = VectorIcons::create(s_wxPill, IconId::WxClearDay, 22, Theme::iconAccent());
  s_wxText = Ui::label(s_wxPill, "", nullptr);

  // under the date: media card (when playing), weather pill, notifications
  lv_obj_t *mid = Ui::plain(s_root);
  lv_obj_set_size(mid, 300, 234);
  lv_obj_align(mid, LV_ALIGN_TOP_MID, 0, 132);
  lv_obj_set_flex_flow(mid, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(mid, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(mid, 8, 0);
  MediaCard::Opts mo = {56, false, nullptr, nullptr};
  s_media = MediaCard::create(mid, mo);
  lv_obj_set_style_bg_opa(s_media, 217, 0); // glass: tile at ~85 %
  lv_obj_set_style_border_color(s_media, Theme::pal().accent, 0);
  lv_obj_set_style_border_opa(s_media, 89, 0); // accent border at ~35 %
  lv_obj_set_style_border_width(s_media, 1, 0);
  lv_obj_add_flag(s_media, LV_OBJ_FLAG_HIDDEN);
  lv_obj_set_parent(s_wxPill, mid);

  s_notifs = Ui::plain(mid);
  lv_obj_set_width(s_notifs, lv_pct(100));
  lv_obj_set_flex_grow(s_notifs, 1);
  lv_obj_set_flex_flow(s_notifs, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(s_notifs, 6, 0);

  s_track = Ui::plain(s_root);
  lv_obj_add_style(s_track, Theme::tile(), 0);
  lv_obj_set_style_radius(s_track, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_size(s_track, kTrackW, 56);
  lv_obj_align(s_track, LV_ALIGN_BOTTOM_MID, 0, -24);
  s_hint = Ui::label(s_track, "slide to unlock", Theme::muted());
  lv_obj_align(s_hint, LV_ALIGN_CENTER, 18, 0);
  s_knob = Ui::plain(s_track);
  lv_obj_add_style(s_knob, Theme::accent(), 0);
  lv_obj_set_style_radius(s_knob, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_size(s_knob, kKnob, kKnob);
  lv_obj_set_pos(s_knob, 4, 4 - (lv_obj_get_style_border_width(s_track, 0)));
  lv_obj_set_y(s_knob, 4);
  lv_obj_set_align(s_knob, LV_ALIGN_TOP_LEFT);
  lv_obj_add_flag(s_knob, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_ext_click_area(s_knob, 10);
  lv_obj_t *arrow = lv_label_create(s_knob);
  lv_label_set_text(arrow, LV_SYMBOL_RIGHT);
  lv_obj_center(arrow);
  for (lv_event_code_t c : {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST})
    lv_obj_add_event_cb(s_knob, knobEvent, c, nullptr);
  shimmer();
  buildPinPanel();
  s_timer = lv_timer_create(tick, 500, nullptr); // 500 ms keeps the media card's buttons current
  lv_obj_add_flag(s_root, LV_OBJ_FLAG_HIDDEN);
}

void show() {
  s_pin[0] = 0;
  setDots();
  lv_obj_add_flag(s_pinPanel, LV_OBJ_FLAG_HIDDEN);
  lv_obj_clear_flag(s_track, LV_OBJ_FLAG_HIDDEN);
  lv_obj_set_x(s_knob, 4);
  lv_obj_set_style_opa(s_hint, LV_OPA_COVER, 0);
  refresh();
  lv_obj_clear_flag(s_root, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(s_root);
}

void hide() { lv_obj_add_flag(s_root, LV_OBJ_FLAG_HIDDEN); }
bool visible() { return s_root && !lv_obj_has_flag(s_root, LV_OBJ_FLAG_HIDDEN); }

void refresh() {
  updateClock(true);
  loadWeather();
  updateMedia();
  loadNotifs();
}

} // namespace LockScreen
