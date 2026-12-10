#include "Launcher.h"

#include <stdio.h>
#include <string.h>

#include "AppManager.h"
#include "BinApps.h"
#include "Settings.h"
#include "SystemState.h"
#include "Theme.h"
#include "TimeService.h"
#include "Toast.h"
#include "VectorIcons.h"
#include "Widgets.h"

namespace {
constexpr int kCols = 3;
constexpr int kRows = 4;
constexpr int kPerPage = kCols * kRows;
constexpr int kMaxPages = (kAppCount + BinApps::kMax + kPerPage - 1) / kPerPage;
constexpr lv_coord_t kHeaderH = 50;
constexpr lv_coord_t kGridH = 292;
constexpr lv_coord_t kDotsH = 12;
constexpr lv_coord_t kDockH = 78;
constexpr lv_coord_t kTile = 50;
constexpr lv_coord_t kRowH = kGridH / kRows; // 73: 4 + tile 50 + 3 + label 15 + 1
constexpr lv_coord_t kRowTop = 4;           // gap below the header line
constexpr lv_coord_t kColW = 320 / kCols;    // 106
static_assert(kHeaderH + kGridH + kDotsH + kDockH == 432, "launcher fills the content area");

// Slots inside a page that get the accent colour (matches the reference's
// orange/slate rhythm).
constexpr bool kAccentSlot[kPerPage] = {true, false, false, true, false, true, false, false, true, false, false, true};
const AppId kDock[4] = {AppId::Phone, AppId::Messages, AppId::Browser, AppId::Settings};

void (*s_onLock)() = nullptr;
lv_obj_t *s_root = nullptr;
lv_obj_t *s_clock = nullptr;
lv_obj_t *s_sub = nullptr;
lv_obj_t *s_tv = nullptr;
lv_obj_t *s_dotsRow = nullptr;
lv_obj_t *s_dock = nullptr;
lv_obj_t *s_dots[kMaxPages] = {nullptr};
int s_pages = 0;
int s_page = 0;
char s_lastClock[12] = "";
char s_lastSub[96] = "";

struct BadgeRef {
  AppId id;
  lv_obj_t *badge;
};
BadgeRef s_badges[8];
int s_badgeCount = 0;

int unreadFor(AppId id, const SystemStateData &st) {
  switch (id) {
  case AppId::Phone: return st.missedCalls;
  case AppId::Messages: return st.unreadMsgs;
  case AppId::Mail: return st.unreadMail;
  case AppId::Reminders: return st.firedReminders;
  default: return -1;
  }
}

void addBadge(lv_obj_t *tile, AppId id) {
  if (s_badgeCount >= (int)(sizeof(s_badges) / sizeof(s_badges[0]))) return;
  SystemStateData st = SystemState::snapshot();
  if (unreadFor(id, st) < 0) return;
  lv_obj_t *b = Ui::badge(tile, 0);
  lv_obj_align(b, LV_ALIGN_TOP_RIGHT, 6, -6);
  s_badges[s_badgeCount++] = {id, b};
}

void tileClicked(lv_event_t *e) {
  AppId id = (AppId)(intptr_t)lv_event_get_user_data(e);
  AppManager::launch(id);
}

void infoToast(AppId id) {
  const AppInfo *inf = AppManager::info(id);
  if (!inf) return;
  char buf[160];
  snprintf(buf, sizeof(buf), "%s - %s", inf->name, inf->desc);
  Toast::info(buf);
}

void tileLongPressed(lv_event_t *e) {
  lv_indev_t *in = lv_indev_get_act();
  if (in) lv_indev_wait_release(in);
  infoToast((AppId)(intptr_t)lv_event_get_user_data(e));
}

void binTileClicked(lv_event_t *e) {
  int idx = (int)(intptr_t)lv_event_get_user_data(e);
  const BinApps::Entry *en = BinApps::at(idx);
  if (!en) return;
  AppManager::launch(AppId::AppStore, makeIntent("launch_bin_app", en->path));
}

void binTileLongPressed(lv_event_t *e) {
  lv_indev_t *in = lv_indev_get_act();
  if (in) lv_indev_wait_release(in);
  int idx = (int)(intptr_t)lv_event_get_user_data(e);
  const BinApps::Entry *en = BinApps::at(idx);
  if (!en) return;
  static char s_rmPath[128];
  strlcpy(s_rmPath, en->path, sizeof(s_rmPath));
  char msg[240];
  snprintf(msg, sizeof(msg), "Remove \"%s\" from Home Screen?\n\nThe .bin file on SD (%s) is kept.", en->name, en->path);
  Ui::confirm("Remove .bin App", msg, "Remove",
              [](void *) {
                if (BinApps::removeByPath(s_rmPath)) {
                  Launcher::reloadApps();
                  Toast::info("Removed from Home Screen");
                }
              },
              nullptr, true);
}

lv_obj_t *makeBinTile(lv_obj_t *parent, const BinApps::Entry *en, int binIdx, lv_coord_t size, int iconSize) {
  lv_obj_t *t = lv_obj_create(parent);
  lv_obj_remove_style_all(t);
  lv_obj_set_size(t, size, size);
  lv_obj_add_style(t, en->accent ? Theme::accent() : Theme::tile(), 0);
  lv_obj_add_style(t, en->accent ? Theme::accentPressed() : Theme::tilePressed(), LV_STATE_PRESSED);
  lv_obj_set_style_radius(t, size * 2 / 7, 0);
  lv_obj_set_style_transform_pivot_x(t, size / 2, 0);
  lv_obj_set_style_transform_pivot_y(t, size / 2, 0);
  lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(t, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(t, LV_OBJ_FLAG_GESTURE_BUBBLE);
  lv_obj_t *ic = VectorIcons::create(t, en->icon, iconSize, en->accent ? Theme::iconInk() : Theme::iconText());
  lv_obj_center(ic);
  lv_obj_clear_flag(ic, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(t, binTileClicked, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)binIdx);
  lv_obj_add_event_cb(t, binTileLongPressed, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)binIdx);
  return t;
}

lv_obj_t *makeTile(lv_obj_t *parent, const AppInfo *inf, bool accent, lv_coord_t size, int iconSize) {
  lv_obj_t *t = lv_obj_create(parent);
  lv_obj_remove_style_all(t);
  lv_obj_set_size(t, size, size);
  lv_obj_add_style(t, accent ? Theme::accent() : Theme::tile(), 0);
  lv_obj_add_style(t, accent ? Theme::accentPressed() : Theme::tilePressed(), LV_STATE_PRESSED);
  lv_obj_set_style_radius(t, size * 2 / 7, 0);
  static const lv_style_prop_t kProps[] = {LV_STYLE_TRANSFORM_ZOOM, LV_STYLE_BG_COLOR, LV_STYLE_PROP_INV};
  static lv_style_transition_dsc_t s_tr;
  static bool s_trInit = false;
  if (!s_trInit) {
    lv_style_transition_dsc_init(&s_tr, kProps, lv_anim_path_ease_out, 80, 0, nullptr);
    s_trInit = true;
  }
  lv_obj_set_style_transition(t, &s_tr, 0);
  lv_obj_set_style_transition(t, &s_tr, LV_STATE_PRESSED);
  lv_obj_set_style_transform_zoom(t, 243, LV_STATE_PRESSED); // 95 %
  // LVGL 8.3 invalidates a zoomed object by its zoomed box only; a margin
  // keeps the 95 % box covering the full tile so no stale ring is left
  lv_obj_add_event_cb(
      t,
      [](lv_event_t *e) {
        lv_coord_t *s = static_cast<lv_coord_t *>(lv_event_get_param(e));
        if (*s < 4) *s = 4;
      },
      LV_EVENT_REFR_EXT_DRAW_SIZE, nullptr);
  lv_obj_refresh_ext_draw_size(t);
  lv_obj_set_style_transform_pivot_x(t, size / 2, 0);
  lv_obj_set_style_transform_pivot_y(t, size / 2, 0);
  lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(t, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(t, LV_OBJ_FLAG_GESTURE_BUBBLE);
  lv_obj_t *ic = VectorIcons::create(t, inf->icon, iconSize, accent ? Theme::iconInk() : Theme::iconText());
  lv_obj_center(ic);
  lv_obj_clear_flag(ic, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(t, tileClicked, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)inf->id);
  lv_obj_add_event_cb(t, tileLongPressed, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)inf->id);
  addBadge(t, inf->id);
  return t;
}

void setDots() {
  for (int i = 0; i < s_pages; ++i) {
    bool on = i == s_page;
    lv_obj_set_size(s_dots[i], on ? 8 : 6, on ? 8 : 6);
    lv_obj_set_style_radius(s_dots[i], LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_dots[i], on ? Theme::pal().accent : Theme::pal().muted, 0);
    lv_obj_set_style_bg_opa(s_dots[i], on ? LV_OPA_COVER : LV_OPA_50, 0);
  }
}

void pageChanged(lv_event_t *) {
  lv_obj_t *act = lv_tileview_get_tile_act(s_tv);
  if (!act) return;
  int p = (int)(lv_obj_get_x(act) / 320);
  if (p != s_page && p >= 0 && p < s_pages) {
    s_page = p;
    setDots();
  }
}

void buildHeader() {
  lv_obj_t *h = Ui::plain(s_root);
  lv_obj_set_size(h, 320, kHeaderH);
  lv_obj_set_pos(h, 0, 0);
  s_clock = lv_label_create(h);
  lv_obj_add_style(s_clock, Theme::big(), 0);
  lv_label_set_text(s_clock, "--:--");
  lv_obj_set_pos(s_clock, 18, 0);
  s_sub = lv_label_create(h);
  lv_obj_add_style(s_sub, Theme::small(), 0);
  lv_label_set_long_mode(s_sub, LV_LABEL_LONG_DOT);
  lv_obj_set_width(s_sub, 236);
  lv_label_set_text(s_sub, "");
  lv_obj_set_pos(s_sub, 19, 33);

  lv_obj_t *lock = lv_obj_create(h);
  lv_obj_remove_style_all(lock);
  lv_obj_set_size(lock, 38, 38);
  lv_obj_add_style(lock, Theme::tile(), 0);
  lv_obj_add_style(lock, Theme::tilePressed(), LV_STATE_PRESSED);
  lv_obj_set_style_radius(lock, LV_RADIUS_CIRCLE, 0);
  lv_obj_align(lock, LV_ALIGN_RIGHT_MID, -16, 0);
  lv_obj_add_flag(lock, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_ext_click_area(lock, 6);
  lv_obj_t *li = VectorIcons::create(lock, IconId::Lock, 20, Theme::iconText());
  lv_obj_center(li);
  lv_obj_clear_flag(li, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(
      lock, [](lv_event_t *) {
        if (s_onLock) s_onLock();
      },
      LV_EVENT_CLICKED, nullptr);
}

void buildGrid() {
  BinApps::load();
  s_tv = lv_tileview_create(s_root);
  lv_obj_remove_style_all(s_tv);
  lv_obj_set_size(s_tv, 320, kGridH);
  lv_obj_set_pos(s_tv, 0, kHeaderH);
  lv_obj_set_scrollbar_mode(s_tv, LV_SCROLLBAR_MODE_OFF);
  int builtinN = AppManager::count();
  int binN = BinApps::count();
  int totalN = builtinN + binN;
  s_pages = (totalN + kPerPage - 1) / kPerPage;
  if (s_pages < 1) s_pages = 1;
  if (s_pages > kMaxPages) s_pages = kMaxPages;
  for (int p = 0; p < s_pages; ++p) {
    lv_obj_t *page = lv_tileview_add_tile(s_tv, (uint8_t)p, 0, (lv_dir_t)(LV_DIR_LEFT | LV_DIR_RIGHT));
    lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE);
    for (int s = 0; s < kPerPage; ++s) {
      int idx = p * kPerPage + s;
      if (idx >= totalN) break;
      int col = s % kCols;
      int row = s / kCols;
      lv_coord_t cx = (lv_coord_t)(col * kColW + kColW / 2);
      lv_coord_t y = (lv_coord_t)(row * kRowH + kRowTop);
      const char *tileName = "";
      if (idx < builtinN) {
        const AppInfo *inf = AppManager::at(idx);
        if (!inf) continue;
        lv_obj_t *t = makeTile(page, inf, kAccentSlot[s], kTile, 28);
        lv_obj_set_pos(t, cx - kTile / 2, y);
        tileName = inf->name;
      } else {
        int bIdx = idx - builtinN;
        const BinApps::Entry *en = BinApps::at(bIdx);
        if (!en) continue;
        lv_obj_t *t = makeBinTile(page, en, bIdx, kTile, 28);
        lv_obj_set_pos(t, cx - kTile / 2, y);
        tileName = en->name;
      }
      lv_obj_t *lbl = lv_label_create(page);
      lv_obj_add_style(lbl, Theme::text(), 0);
      lv_obj_set_style_text_font(lbl, Theme::font12(), 0);
      lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
      lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
      lv_obj_set_width(lbl, kColW - 8);
      lv_label_set_text(lbl, tileName);
      lv_obj_set_pos(lbl, (lv_coord_t)(col * kColW + 4), y + kTile + 3);
    }
  }
  lv_obj_add_event_cb(s_tv, pageChanged, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_add_event_cb(s_tv, pageChanged, LV_EVENT_SCROLL_END, nullptr);

  s_dotsRow = Ui::plain(s_root);
  lv_obj_set_size(s_dotsRow, 320, kDotsH);
  lv_obj_set_pos(s_dotsRow, 0, kHeaderH + kGridH);
  lv_obj_set_flex_flow(s_dotsRow, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(s_dotsRow, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(s_dotsRow, 6, 0);
  for (int i = 0; i < s_pages; ++i) {
    s_dots[i] = lv_obj_create(s_dotsRow);
    lv_obj_remove_style_all(s_dots[i]);
    lv_obj_set_size(s_dots[i], 6, 6);
    lv_obj_set_style_radius(s_dots[i], 3, 0);
    lv_obj_set_style_anim_time(s_dots[i], 150, 0);
  }
  setDots();
}

void buildDock() {
  lv_obj_t *dock = lv_obj_create(s_root);
  s_dock = dock;
  lv_obj_remove_style_all(dock);
  lv_obj_add_style(dock, Theme::tile(), 0);
  lv_obj_set_style_radius(dock, 24, 0);
  lv_obj_set_size(dock, 300, 66);
  lv_obj_set_pos(dock, 10, kHeaderH + kGridH + kDotsH + 4);
  lv_obj_clear_flag(dock, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(dock, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(dock, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  for (AppId id : kDock) {
    const AppInfo *inf = AppManager::info(id);
    if (!inf) continue;
    lv_obj_t *t = makeTile(dock, inf, id == AppId::Phone, 50, 26);
    if (id != AppId::Phone) {
      lv_obj_set_style_bg_color(t, Theme::pal().pressed, 0);
      lv_obj_set_style_border_width(t, 0, 0);
    }
  }
}
} // namespace

namespace Launcher {

void begin(lv_obj_t *parent, void (*onLock)()) {
  s_onLock = onLock;
  s_root = lv_obj_create(parent);
  lv_obj_remove_style_all(s_root);
  lv_obj_set_size(s_root, 320, 432);
  lv_obj_set_pos(s_root, 0, 28);
  lv_obj_clear_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);
  buildHeader();
  buildGrid();
  buildDock();
  refresh();
}

void setVisible(bool on) {
  if (!s_root) return;
  if (on) {
    lv_obj_clear_flag(s_root, LV_OBJ_FLAG_HIDDEN);
    setDots(); // theme may have changed while hidden
    refresh();
  } else {
    lv_obj_add_flag(s_root, LV_OBJ_FLAG_HIDDEN);
  }
}

bool visible() { return s_root && !lv_obj_has_flag(s_root, LV_OBJ_FLAG_HIDDEN); }

void refresh() {
  if (!visible()) return;
  SysSettings set = Settings::get();
  char c[12];
  if (TimeService::valid()) TimeService::formatClockNow(c, sizeof(c), set.h24);
  else strlcpy(c, "--:--", sizeof(c));
  if (strcmp(c, s_lastClock)) {
    strlcpy(s_lastClock, c, sizeof(s_lastClock));
    lv_label_set_text(s_clock, c);
  }
  SystemStateData st = SystemState::snapshot();
  char sub[96];
  char date[24] = "Welcome";
  if (TimeService::valid()) {
    struct tm t;
    TimeService::localNow(t);
    TimeService::formatDate(date, sizeof(date), t);
  }
  int unread = st.unreadMsgs + st.unreadMail + st.firedReminders + st.missedCalls;
  const char *net = st.wifiConnected ? st.ssid : (st.wifiEnabled ? "Offline" : "Wi-Fi off");
  if (unread) snprintf(sub, sizeof(sub), "%s  \xE2\x80\xA2  %d new  \xE2\x80\xA2  %s", date, unread, net);
  else snprintf(sub, sizeof(sub), "%s  \xE2\x80\xA2  All caught up  \xE2\x80\xA2  %s", date, net);
  if (strcmp(sub, s_lastSub)) {
    strlcpy(s_lastSub, sub, sizeof(s_lastSub));
    lv_label_set_text(s_sub, sub);
  }
  for (int i = 0; i < s_badgeCount; ++i) Ui::setBadge(s_badges[i].badge, unreadFor(s_badges[i].id, st));
}

void showPage(int page, bool anim) {
  if (!s_tv || page < 0 || page >= s_pages) return;
  lv_obj_set_tile_id(s_tv, (uint32_t)page, 0, anim ? LV_ANIM_ON : LV_ANIM_OFF);
  s_page = page;
  setDots();
}

void reloadApps() {
  if (!s_root) return;
  int keepPage = s_page;
  if (s_tv) {
    lv_obj_del(s_tv);
    s_tv = nullptr;
  }
  if (s_dotsRow) {
    lv_obj_del(s_dotsRow);
    s_dotsRow = nullptr;
  }
  if (s_dock) {
    lv_obj_del(s_dock);
    s_dock = nullptr;
  }
  s_badgeCount = 0;
  buildGrid();
  buildDock();
  if (keepPage >= s_pages) keepPage = s_pages - 1;
  if (keepPage < 0) keepPage = 0;
  showPage(keepPage, false);
  refresh();
}

} // namespace Launcher
