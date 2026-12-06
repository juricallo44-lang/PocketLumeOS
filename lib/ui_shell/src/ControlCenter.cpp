#include "ControlCenter.h"

#include <lvgl.h>
#include <string.h>

#include "AppManager.h"
#include "AudioService.h"
#include "Display.h"
#include "Keyboard.h"
#include "LedService.h"
#include "NetService.h"
#include "Notifications.h"
#include "Power.h"
#include "Settings.h"
#include "Shell.h"
#include "SystemState.h"
#include "Theme.h"
#include "TimeService.h"
#include "Toast.h"
#include "Widgets.h"

namespace {
lv_obj_t *s_ov = nullptr;
lv_obj_t *s_panel = nullptr;
lv_obj_t *s_toggles[4] = {nullptr};
lv_obj_t *s_notifList = nullptr;
lv_obj_t *s_mediaTitle = nullptr;
lv_obj_t *s_mediaSub = nullptr;
lv_obj_t *s_mediaPlay = nullptr;
ControlCenter::MediaHooks s_media = {};
uint32_t s_notifVersion = 0;
lv_timer_t *s_saveTimer = nullptr;
lv_timer_t *s_pollTimer = nullptr;

enum Toggle { T_WIFI = 0, T_LED, T_DND, T_DARK };

bool toggleState(int t) {
  SysSettings s = Settings::get();
  switch (t) {
  case T_WIFI: return s.wifiOn;
  case T_LED: return s.ledOn;
  case T_DND: return s.dnd;
  default: return Theme::pal().dark;
  }
}

void styleToggle(int t) {
  lv_obj_t *b = s_toggles[t];
  if (!b) return;
  bool on = toggleState(t);
  lv_obj_t *icon = lv_obj_get_child(b, 0);
  lv_obj_remove_style(b, Theme::accent(), 0);
  lv_obj_remove_style(icon, Theme::iconInk(), 0);
  lv_obj_remove_style(icon, Theme::iconText(), 0);
  if (on) lv_obj_add_style(b, Theme::accent(), 0);
  lv_obj_add_style(icon, on ? Theme::iconInk() : Theme::iconText(), 0);
}

void onToggle(lv_event_t *e) {
  int t = (int)(intptr_t)lv_event_get_user_data(e);
  bool on = !toggleState(t);
  switch (t) {
  case T_WIFI:
    Settings::update([on](SysSettings &s) { s.wifiOn = on; });
    NetService::setEnabled(on);
    Toast::info(on ? "Wi-Fi on" : "Wi-Fi off (nearby chat stays on)");
    break;
  case T_LED:
    Settings::update([on](SysSettings &s) { s.ledOn = on; });
    LedService::setEnabled(on);
    break;
  case T_DND:
    Settings::update([on](SysSettings &s) { s.dnd = on; });
    SystemState::update([on](SystemStateData &d) { d.dnd = on; });
    Toast::info(on ? "Do Not Disturb on" : "Do Not Disturb off");
    break;
  case T_DARK: {
    uint8_t th = on ? 0 : 2;
    Settings::update([th](SysSettings &s) { s.theme = th; });
    Shell::applyTheme(th);
    break;
  }
  default: break;
  }
  for (int i = 0; i < 4; ++i) styleToggle(i);
}

lv_obj_t *makeToggle(lv_obj_t *parent, int t, IconId icon, const char *name) {
  lv_obj_t *cell = Ui::plain(parent);
  lv_obj_set_size(cell, 66, 82);
  lv_obj_t *b = lv_btn_create(cell);
  lv_obj_remove_style_all(b);
  lv_obj_add_style(b, Theme::tile(), 0);
  lv_obj_add_style(b, Theme::tilePressed(), LV_STATE_PRESSED);
  lv_obj_set_size(b, 56, 56);
  lv_obj_align(b, LV_ALIGN_TOP_MID, 0, 0);
  lv_obj_t *ic = VectorIcons::create(b, icon, 26, Theme::iconText());
  lv_obj_center(ic);
  lv_obj_t *l = lv_label_create(cell);
  lv_obj_add_style(l, Theme::small(), 0);
  lv_label_set_text(l, name);
  lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_add_event_cb(b, onToggle, LV_EVENT_CLICKED, (void *)(intptr_t)t);
  s_toggles[t] = b;
  return b;
}

void saveLater() {
  if (s_saveTimer) lv_timer_reset(s_saveTimer);
  else {
    s_saveTimer = lv_timer_create(
        [](lv_timer_t *) {
          s_saveTimer = nullptr;
          uint8_t br = Display::backlight();
          uint8_t vol = AudioService::volume();
          Settings::update([br, vol](SysSettings &s) {
            s.bright = br;
            s.vol = vol;
          });
        },
        800, nullptr);
    lv_timer_set_repeat_count(s_saveTimer, 1);
  }
}

void quick(lv_obj_t *parent, IconId icon, const char *name, Ui::Cb cb) {
  lv_obj_t *cell = Ui::plain(parent);
  lv_obj_set_size(cell, 66, 70);
  lv_obj_t *b = Ui::vecButton(cell, icon, cb, nullptr, 48);
  lv_obj_align(b, LV_ALIGN_TOP_MID, 0, 0);
  lv_obj_t *l = lv_label_create(cell);
  lv_obj_add_style(l, Theme::small(), 0);
  lv_label_set_text(l, name);
  lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, 0);
}

AppId appByName(const char *name) {
  for (int i = 0; i < AppManager::count(); ++i)
    if (!strcmp(AppManager::at(i)->name, name)) return AppManager::at(i)->id;
  return AppId::Count;
}

void notifTap(lv_event_t *e) {
  uint32_t id = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
  for (int i = 0; i < NotificationCenter::count(); ++i) {
    Notification n;
    if (!NotificationCenter::get(i, n) || n.id != id) continue;
    NotificationCenter::remove(id);
    AppId app = appByName(n.app);
    ControlCenter::close();
    if (app != AppId::Count) AppManager::launch(app, makeIntent("notification", nullptr, n.arg));
    return;
  }
}

void buildNotifs() {
  if (!s_notifList) return;
  lv_obj_clean(s_notifList);
  s_notifVersion = NotificationCenter::version();
  int n = NotificationCenter::count();
  if (n == 0) {
    lv_obj_t *l = Ui::label(s_notifList, "No notifications", Theme::muted());
    lv_obj_set_style_pad_ver(l, 10, 0);
    return;
  }
  for (int i = 0; i < n && i < 20; ++i) {
    Notification nt;
    if (!NotificationCenter::get(i, nt)) continue;
    char ago[24], sub[140];
    TimeService::formatAgo(ago, sizeof(ago), nt.ts);
    snprintf(sub, sizeof(sub), "%s - %s", nt.app, ago);
    lv_obj_t *c = Ui::card(s_notifList);
    lv_obj_set_style_pad_all(c, 10, 0);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, 2, 0);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_style(c, Theme::btnPressed(), LV_STATE_PRESSED);
    lv_obj_t *t = Ui::label(c, nt.title, nullptr);
    lv_obj_set_style_text_font(t, Theme::font16(), 0);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_width(t, lv_pct(100));
    if (nt.body[0]) {
      lv_obj_t *b = Ui::label(c, nt.body, Theme::muted());
      lv_label_set_long_mode(b, LV_LABEL_LONG_DOT);
      lv_obj_set_width(b, lv_pct(100));
    }
    Ui::label(c, sub, Theme::small());
    lv_obj_add_event_cb(c, notifTap, LV_EVENT_CLICKED, (void *)(uintptr_t)nt.id);
  }
}

void updateMediaCard() {
  if (!s_mediaTitle || !s_mediaSub || !s_mediaPlay) return;
  bool has = s_media.hasTrack && s_media.hasTrack();
  bool playing = s_media.playing && s_media.playing();
  if (has) {
    char t[64] = "", a[64] = "";
    if (s_media.title) s_media.title(t, sizeof(t));
    if (s_media.artist) s_media.artist(a, sizeof(a));
    lv_label_set_text(s_mediaTitle, t[0] ? t : "Music");
    lv_label_set_text(s_mediaSub, a[0] ? a : "Now playing");
  } else {
    lv_label_set_text(s_mediaTitle, "Music");
    lv_label_set_text(s_mediaSub, "Tap to open Music");
  }
  Ui::setButtonText(s_mediaPlay, playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
}

void slide(lv_coord_t from, lv_coord_t to, bool closing) {
  lv_anim_t a;
  lv_anim_init(&a);
  lv_anim_set_var(&a, s_panel);
  lv_anim_set_values(&a, from, to);
  lv_anim_set_time(&a, 200);
  lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
  lv_anim_set_exec_cb(&a, [](void *o, int32_t v) { lv_obj_set_y(static_cast<lv_obj_t *>(o), (lv_coord_t)v); });
  if (closing)
    lv_anim_set_ready_cb(&a, [](lv_anim_t *) {
      if (s_ov) lv_obj_del(s_ov);
      s_ov = nullptr;
      s_panel = nullptr;
      s_notifList = nullptr;
      s_mediaTitle = nullptr;
      s_mediaSub = nullptr;
      s_mediaPlay = nullptr;
      for (auto &t : s_toggles) t = nullptr;
    });
  lv_anim_start(&a);
}
} // namespace

namespace ControlCenter {

void setMediaHooks(const MediaHooks &hooks) { s_media = hooks; }

void open() {
  if (s_ov || Shell::locked()) return;
  Keyboard::hide();
  s_ov = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(s_ov);
  lv_obj_add_style(s_ov, Theme::overlay(), 0);
  lv_obj_set_size(s_ov, 320, 480);
  lv_obj_add_flag(s_ov, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(s_ov, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(
      s_ov, [](lv_event_t *e) {
        if (lv_event_get_target(e) == lv_event_get_current_target(e)) ControlCenter::close();
      },
      LV_EVENT_CLICKED, nullptr);

  s_panel = lv_obj_create(s_ov);
  lv_obj_remove_style_all(s_panel);
  lv_obj_add_style(s_panel, Theme::sheet(), 0);
  lv_obj_set_style_radius(s_panel, 24, 0);
  lv_obj_set_style_pad_top(s_panel, 30, 0);
  lv_obj_set_size(s_panel, 320, 448);
  lv_obj_set_y(s_panel, -448);
  lv_obj_set_flex_flow(s_panel, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(s_panel, 8, 0);
  lv_obj_clear_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(s_panel, LV_OBJ_FLAG_GESTURE_BUBBLE);
  lv_obj_add_event_cb(
      s_panel, [](lv_event_t *) {
        if (lv_indev_get_gesture_dir(lv_indev_get_act()) == LV_DIR_TOP) ControlCenter::close();
      },
      LV_EVENT_GESTURE, nullptr);

  lv_obj_t *tg = Ui::row(s_panel, 0);
  lv_obj_set_flex_align(tg, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  makeToggle(tg, T_WIFI, IconId::Wifi, "Wi-Fi");
  makeToggle(tg, T_LED, IconId::Colors, "LED");
  makeToggle(tg, T_DND, IconId::Moon, "Silence");
  makeToggle(tg, T_DARK, IconId::Sun, "Dark");
  for (int i = 0; i < 4; ++i) styleToggle(i);

  lv_obj_t *br = Ui::sliderRow(s_panel, LV_SYMBOL_IMAGE "  Brightness", 5, 100, Display::backlight(),
                               [](void *, int v) {
                                 Display::setBacklight((uint8_t)v);
                                 saveLater();
                               },
                               nullptr);
  lv_obj_set_style_pad_all(br, 8, 0);
  lv_obj_t *vo = Ui::sliderRow(s_panel, LV_SYMBOL_VOLUME_MAX "  Volume", 0, 100, AudioService::volume(),
                               [](void *, int v) {
                                 AudioService::setVolume((uint8_t)v);
                                 saveLater();
                               },
                               nullptr);
  lv_obj_set_style_pad_all(vo, 8, 0);

  // Compact music controls card
  lv_obj_t *mc = Ui::card(s_panel);
  lv_obj_set_style_pad_hor(mc, 10, 0);
  lv_obj_set_style_pad_ver(mc, 6, 0);
  lv_obj_set_flex_flow(mc, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(mc, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(mc, 6, 0);
  lv_obj_t *mInfo = Ui::plain(mc);
  lv_obj_set_width(mInfo, 10);
  lv_obj_set_flex_grow(mInfo, 1);
  lv_obj_set_height(mInfo, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(mInfo, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(mInfo, 1, 0);
  lv_obj_add_flag(mInfo, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(
      mInfo,
      [](lv_event_t *) {
        ControlCenter::close();
        AppManager::launch(AppId::Music);
      },
      LV_EVENT_CLICKED, nullptr);
  s_mediaTitle = Ui::label(mInfo, "Music", Theme::text());
  lv_label_set_long_mode(s_mediaTitle, LV_LABEL_LONG_DOT);
  lv_obj_set_width(s_mediaTitle, lv_pct(100));
  s_mediaSub = Ui::label(mInfo, "Tap to open Music", Theme::small());
  lv_label_set_long_mode(s_mediaSub, LV_LABEL_LONG_DOT);
  lv_obj_set_width(s_mediaSub, lv_pct(100));
  Ui::iconButton(
      mc, LV_SYMBOL_PREV,
      [](void *) {
        if (s_media.prev) s_media.prev();
        updateMediaCard();
      },
      nullptr, 34);
  s_mediaPlay = Ui::iconButton(
      mc, LV_SYMBOL_PLAY,
      [](void *) {
        if (s_media.togglePlay) s_media.togglePlay();
        else {
          ControlCenter::close();
          AppManager::launch(AppId::Music);
        }
        updateMediaCard();
      },
      nullptr, 38);
  Ui::styleAsAccent(s_mediaPlay, true);
  Ui::iconButton(
      mc, LV_SYMBOL_NEXT,
      [](void *) {
        if (s_media.next) s_media.next();
        updateMediaCard();
      },
      nullptr, 34);
  updateMediaCard();

  lv_obj_t *q = Ui::row(s_panel, 0);
  lv_obj_set_flex_align(q, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  quick(q, IconId::Flashlight, "Light", [](void *) {
    ControlCenter::close();
    AppManager::launch(AppId::Flashlight);
  });
  quick(q, IconId::Lock, "Lock", [](void *) {
    ControlCenter::close();
    Shell::lockNow();
  });
  quick(q, IconId::Clock, "Timer +5", [](void *) {
    CountdownTimer::addSeconds(300);
    char b[48];
    uint32_t r = CountdownTimer::remainingSeconds();
    snprintf(b, sizeof(b), "Timer: %lu:%02lu left", (unsigned long)(r / 60), (unsigned long)(r % 60));
    Toast::success(b);
  });
  quick(q, IconId::Calculator, "Calc", [](void *) {
    ControlCenter::close();
    AppManager::launch(AppId::Calculator);
  });

  lv_obj_t *nh = Ui::row(s_panel, 0);
  lv_obj_t *nt = Ui::label(nh, "Notifications", Theme::small());
  lv_obj_set_flex_grow(nt, 1);
  lv_obj_t *clr = Ui::label(nh, "Clear all", Theme::accentText());
  lv_obj_add_flag(clr, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_ext_click_area(clr, 10);
  lv_obj_add_event_cb(
      clr, [](lv_event_t *) {
        NotificationCenter::clearAll();
        SystemState::update([](SystemStateData &d) {
          d.firedReminders = 0;
          d.missedCalls = 0;
        });
        buildNotifs();
      },
      LV_EVENT_CLICKED, nullptr);

  s_notifList = Ui::column(s_panel, 6);
  lv_obj_set_width(s_notifList, lv_pct(100));
  lv_obj_set_flex_grow(s_notifList, 1);
  lv_obj_set_style_pad_all(s_notifList, 0, 0);
  buildNotifs();

  s_pollTimer = lv_timer_create(
      [](lv_timer_t *) {
        if (s_notifList && s_notifVersion != NotificationCenter::version()) buildNotifs();
        updateMediaCard();
      },
      500, nullptr);
  slide(-448, -20, false);
}

void close() {
  if (!s_ov || !s_panel) return;
  if (s_pollTimer) {
    lv_timer_del(s_pollTimer);
    s_pollTimer = nullptr;
  }
  slide(lv_obj_get_y(s_panel), -448, true);
}

bool isOpen() { return s_ov != nullptr; }

void refresh() {
  if (!s_ov) return;
  for (int i = 0; i < 4; ++i) styleToggle(i);
  buildNotifs();
}

} // namespace ControlCenter
