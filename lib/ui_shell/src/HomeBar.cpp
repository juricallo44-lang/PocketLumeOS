#include <initializer_list>
#include "HomeBar.h"

#include <stdlib.h>

#include "AppManager.h"
#include "ControlCenter.h"
#include "Keyboard.h"
#include "Launcher.h"
#include "Theme.h"
#include "Widgets.h"

namespace {
lv_obj_t *s_bar = nullptr;
lv_obj_t *s_pill = nullptr;
lv_obj_t *s_edge = nullptr;
lv_point_t s_start = {0, 0};
bool s_fired = false;

void goHomeAction() {
  // already on the home screen with nothing open: jump back to the first page
  bool wasHome = AppManager::atHome() && !Recents::isOpen() && !ControlCenter::isOpen();
  if (Recents::isOpen()) Recents::close();
  if (ControlCenter::isOpen()) ControlCenter::close();
  Ui::closeAllModals();
  AppManager::goHome();
  if (wasHome) Launcher::showPage(0, true);
}

void barEvent(lv_event_t *e) {
  lv_indev_t *in = lv_indev_get_act();
  if (!in) return;
  lv_point_t p;
  lv_indev_get_point(in, &p);
  switch (lv_event_get_code(e)) {
  case LV_EVENT_PRESSED:
    s_start = p;
    s_fired = false;
    lv_obj_set_style_bg_opa(s_pill, LV_OPA_COVER, 0);
    break;
  case LV_EVENT_PRESSING:
    if (s_fired) break;
    if (s_start.y - p.y > 24) {
      s_fired = true;
      lv_indev_wait_release(in);
      if (!AppManager::atHome() && !Recents::isOpen() && !ControlCenter::isOpen()) goHomeAction();
      else Recents::open();
    } else if (s_start.x - p.x > 50 && abs(p.y - s_start.y) < 30) {
      s_fired = true;
      lv_indev_wait_release(in);
      AppManager::back();
    }
    break;
  case LV_EVENT_LONG_PRESSED:
    if (!s_fired) {
      s_fired = true;
      Recents::open();
    }
    break;
  case LV_EVENT_RELEASED:
    lv_obj_set_style_bg_opa(s_pill, LV_OPA_70, 0);
    if (!s_fired && abs(p.x - s_start.x) < 16 && abs(p.y - s_start.y) < 16) goHomeAction();
    break;
  default: break;
  }
}

void edgeEvent(lv_event_t *e) {
  lv_indev_t *in = lv_indev_get_act();
  if (!in) return;
  lv_point_t p;
  lv_indev_get_point(in, &p);
  lv_event_code_t c = lv_event_get_code(e);
  if (c == LV_EVENT_PRESSED) {
    s_start = p;
    s_fired = false;
  } else if (c == LV_EVENT_PRESSING && !s_fired && p.x - s_start.x > 50 && abs(p.y - s_start.y) < 60) {
    s_fired = true;
    lv_indev_wait_release(in);
    AppManager::back();
  }
}

// ---------------------------------------------------------------- Recents
lv_obj_t *s_recents = nullptr;

void recentsTap(lv_event_t *e) {
  AppId id = (AppId)(intptr_t)lv_event_get_user_data(e);
  Recents::close();
  AppManager::launch(id);
}

void recentsGesture(lv_event_t *e) {
  if (lv_indev_get_gesture_dir(lv_indev_get_act()) != LV_DIR_TOP) return;
  lv_obj_t *card = lv_event_get_current_target(e);
  AppId id = (AppId)(intptr_t)lv_event_get_user_data(e);
  lv_indev_wait_release(lv_indev_get_act());
  AppManager::closeRecent(id);
  lv_obj_t *list = lv_obj_get_parent(card);
  bool last = lv_obj_get_child_cnt(list) <= 1;
  if (last) Recents::close();
  else lv_obj_del_async(card);
}

void buildCard(lv_obj_t *list, AppId id) {
  const AppInfo *inf = AppManager::info(id);
  if (!inf) return;
  lv_obj_t *card = lv_obj_create(list);
  lv_obj_remove_style_all(card);
  lv_obj_add_style(card, Theme::tile(), 0);
  lv_obj_set_size(card, 240, 300);
  lv_obj_set_style_clip_corner(card, true, 0);
  lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(card, LV_OBJ_FLAG_GESTURE_BUBBLE);
  lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t *head = lv_obj_create(card);
  lv_obj_remove_style_all(head);
  lv_obj_set_size(head, 240, 40);
  lv_obj_add_style(head, Theme::accent(), 0);
  lv_obj_clear_flag(head, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t *ic = VectorIcons::create(head, inf->icon, 24, Theme::iconInk());
  lv_obj_align(ic, LV_ALIGN_LEFT_MID, 10, 0);
  lv_obj_t *nm = lv_label_create(head);
  lv_label_set_text(nm, inf->name);
  lv_obj_align(nm, LV_ALIGN_LEFT_MID, 42, 0);
  const lv_img_dsc_t *snap = AppManager::snapshot(id);
  if (snap) {
    lv_obj_t *img = lv_img_create(card);
    lv_img_set_src(img, snap);
    lv_img_set_pivot(img, 0, 0);
    lv_img_set_zoom(img, 192); // 320 -> 240
    lv_obj_set_pos(img, 0, 40);
    lv_obj_clear_flag(img, LV_OBJ_FLAG_CLICKABLE);
  } else {
    lv_obj_t *big = VectorIcons::create(card, inf->icon, 72, Theme::iconMuted());
    lv_obj_align(big, LV_ALIGN_CENTER, 0, 10);
    lv_obj_t *hint = lv_label_create(card);
    lv_obj_add_style(hint, Theme::small(), 0);
    lv_label_set_text(hint, "Not running - tap to open");
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -14);
  }
  lv_obj_add_event_cb(card, recentsTap, LV_EVENT_CLICKED, (void *)(intptr_t)id);
  lv_obj_add_event_cb(card, recentsGesture, LV_EVENT_GESTURE, (void *)(intptr_t)id);
}
} // namespace

namespace HomeBar {

void begin() {
  s_bar = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(s_bar);
  lv_obj_add_style(s_bar, Theme::screen(), 0);
  lv_obj_set_size(s_bar, 320, 20);
  lv_obj_set_pos(s_bar, 0, 460);
  lv_obj_add_flag(s_bar, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(s_bar, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_ext_click_area(s_bar, 6);
  s_pill = lv_obj_create(s_bar);
  lv_obj_remove_style_all(s_pill);
  lv_obj_set_size(s_pill, 120, 5);
  lv_obj_set_style_radius(s_pill, 3, 0);
  lv_obj_add_style(s_pill, Theme::knob(), 0);
  lv_obj_set_style_bg_opa(s_pill, LV_OPA_70, 0);
  lv_obj_align(s_pill, LV_ALIGN_CENTER, 0, 0);
  lv_obj_clear_flag(s_pill, LV_OBJ_FLAG_CLICKABLE);
  for (lv_event_code_t c : {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_LONG_PRESSED, LV_EVENT_RELEASED})
    lv_obj_add_event_cb(s_bar, barEvent, c, nullptr);

  s_edge = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(s_edge);
  lv_obj_set_size(s_edge, 10, 400);
  lv_obj_set_pos(s_edge, 0, 40);
  lv_obj_add_flag(s_edge, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(s_edge, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(s_edge, edgeEvent, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(s_edge, edgeEvent, LV_EVENT_PRESSING, nullptr);
}

void setVisible(bool bar, bool edge) {
  if (bar) lv_obj_clear_flag(s_bar, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(s_bar, LV_OBJ_FLAG_HIDDEN);
  if (edge) lv_obj_clear_flag(s_edge, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(s_edge, LV_OBJ_FLAG_HIDDEN);
}

} // namespace HomeBar

namespace Recents {

void open() {
  if (s_recents) return;
  Keyboard::hide();
  if (ControlCenter::isOpen()) ControlCenter::close();
  s_recents = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(s_recents);
  lv_obj_add_style(s_recents, Theme::overlay(), 0);
  lv_obj_set_style_bg_opa(s_recents, LV_OPA_80, 0);
  lv_obj_set_size(s_recents, 320, 480);
  lv_obj_add_flag(s_recents, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(s_recents, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(
      s_recents, [](lv_event_t *e) {
        if (lv_event_get_target(e) == lv_event_get_current_target(e)) Recents::close();
      },
      LV_EVENT_CLICKED, nullptr);
  lv_obj_t *title = lv_label_create(s_recents);
  lv_obj_add_style(title, Theme::title(), 0);
  lv_obj_set_style_text_color(title, lv_color_white(), 0);
  lv_label_set_text(title, "Recents");
  lv_obj_set_pos(title, 16, 40);
  AppId ids[8];
  int n = AppManager::recents(ids, 8);
  if (n == 0) {
    lv_obj_t *l = lv_label_create(s_recents);
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
    lv_label_set_text(l, "No recent apps");
    lv_obj_center(l);
    return;
  }
  lv_obj_t *list = lv_obj_create(s_recents);
  lv_obj_remove_style_all(list);
  lv_obj_set_size(list, 320, 320);
  lv_obj_set_pos(list, 0, 80);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_hor(list, 40, 0);
  lv_obj_set_style_pad_column(list, 16, 0);
  lv_obj_set_scroll_dir(list, LV_DIR_HOR);
  lv_obj_set_scroll_snap_x(list, LV_SCROLL_SNAP_CENTER);
  lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
  for (int i = 0; i < n; ++i) buildCard(list, ids[i]);
  lv_obj_t *hint = lv_label_create(s_recents);
  lv_obj_set_style_text_color(hint, lv_color_hex(0xC0C4CC), 0);
  lv_obj_set_style_text_font(hint, Theme::font12(), 0);
  lv_label_set_text(hint, "Swipe a card up to close the app");
  lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -50);
  lv_obj_t *clr = Ui::button(
      s_recents, "Clear all", true,
      [](void *) {
        Recents::close();
        AppManager::closeAllRecents();
        AppManager::goHome();
      },
      nullptr);
  lv_obj_align(clr, LV_ALIGN_TOP_RIGHT, -12, 32);
}

void close() {
  if (!s_recents) return;
  lv_obj_del_async(s_recents);
  s_recents = nullptr;
}

bool isOpen() { return s_recents != nullptr; }

} // namespace Recents
