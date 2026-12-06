#include "Keyboard.h"

#include <string.h>

#include "AudioService.h"
#include "Theme.h"

namespace {
#define KB_SHIFT LV_SYMBOL_UP
#define KB_BKSP LV_SYMBOL_BACKSPACE
#define KB_ENTER LV_SYMBOL_NEW_LINE
#define KB_HIDE LV_SYMBOL_DOWN

const char *const kLower[] = {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
                              "a", "s", "d", "f", "g", "h", "j", "k", "l", "\n",
                              KB_SHIFT, "z", "x", "c", "v", "b", "n", "m", KB_BKSP, "\n",
                              "123", "\xC3\xAB", "space", "\xC3\xA7", ".", KB_ENTER, ""};
const char *const kUpper[] = {"Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
                              "A", "S", "D", "F", "G", "H", "J", "K", "L", "\n",
                              KB_SHIFT, "Z", "X", "C", "V", "B", "N", "M", KB_BKSP, "\n",
                              "123", "\xC3\x8B", "space", "\xC3\x87", ".", KB_ENTER, ""};
const char *const kNum[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
                            "-", "/", ":", ";", "(", ")", "$", "&", "@", "\"", "\n",
                            "#+=", ".", ",", "?", "!", "'", KB_BKSP, "\n",
                            "abc", KB_HIDE, "space", ",", KB_ENTER, ""};
const char *const kSym[] = {"[", "]", "{", "}", "#", "%", "^", "*", "+", "=", "\n",
                            "_", "\\", "|", "~", "<", ">", "\xC3\xA9", "\xC3\xA4", "\xC3\xB6", "\xC3\xBC", "\n",
                            "123", "\xC3\xAB", "\xC3\xA7", "\xC3\x8B", "\xC3\x87", "\xE2\x82\xAC", KB_BKSP, "\n",
                            "abc", KB_HIDE, "space", ".", KB_ENTER, ""};
const char *const kPad[] = {"1", "2", "3", KB_BKSP, "\n", "4", "5", "6", "-", "\n",
                            "7", "8", "9", ".", "\n", KB_HIDE, "0", ",", KB_ENTER, ""};

#define W1 (LV_BTNMATRIX_CTRL_NO_REPEAT | 1)
#define W2 (LV_BTNMATRIX_CTRL_NO_REPEAT | 2)
#define W3 (LV_BTNMATRIX_CTRL_NO_REPEAT | 3)
#define W6 (LV_BTNMATRIX_CTRL_NO_REPEAT | 6)
#define W7 (LV_BTNMATRIX_CTRL_NO_REPEAT | 7)
#define WB (3)               // backspace repeats
#define WA (LV_BTNMATRIX_CTRL_NO_REPEAT | 3) // accent enter (styled via CTRL_CHECKED)
const lv_btnmatrix_ctrl_t kAlphaCtrl[] = {W2, W2, W2, W2, W2, W2, W2, W2, W2, W2,
                                          W2, W2, W2, W2, W2, W2, W2, W2, W2,
                                          W3, W2, W2, W2, W2, W2, W2, W2, WB,
                                          W3, W2, W6, W2, W2, WA | LV_BTNMATRIX_CTRL_CHECKED};
const lv_btnmatrix_ctrl_t kNumCtrl[] = {W2, W2, W2, W2, W2, W2, W2, W2, W2, W2,
                                        W2, W2, W2, W2, W2, W2, W2, W2, W2, W2,
                                        W3, W2, W2, W2, W2, W2, WB,
                                        W3, W2, W6, W2, WA | LV_BTNMATRIX_CTRL_CHECKED};
const lv_btnmatrix_ctrl_t kPadCtrl[] = {W1, W1, W1, 1, W1, W1, W1, W1,
                                        W1, W1, W1, W1, W1, W1, W1, W1 | LV_BTNMATRIX_CTRL_CHECKED};

enum class Layer : uint8_t { Lower, Upper, Num, Sym, Pad };

lv_obj_t *s_kb = nullptr;
lv_obj_t *s_ta = nullptr;
Layer s_layer = Layer::Lower;
bool s_capsLock = false;
uint32_t s_lastShiftMs = 0;
bool s_visible = false;
lv_timer_t *s_hideTimer = nullptr;

// scrollable ancestors padded so the field can scroll above the keyboard
constexpr int kMaxPadded = 6;
lv_obj_t *s_padded[kMaxPadded];
lv_coord_t s_padOrig[kMaxPadded];
int s_paddedN = 0;

void setLayer(Layer l) {
  s_layer = l;
  switch (l) {
  case Layer::Lower: lv_btnmatrix_set_map(s_kb, const_cast<const char **>(kLower)); lv_btnmatrix_set_ctrl_map(s_kb, kAlphaCtrl); break;
  case Layer::Upper: lv_btnmatrix_set_map(s_kb, const_cast<const char **>(kUpper)); lv_btnmatrix_set_ctrl_map(s_kb, kAlphaCtrl); break;
  case Layer::Num: lv_btnmatrix_set_map(s_kb, const_cast<const char **>(kNum)); lv_btnmatrix_set_ctrl_map(s_kb, kNumCtrl); break;
  case Layer::Sym: lv_btnmatrix_set_map(s_kb, const_cast<const char **>(kSym)); lv_btnmatrix_set_ctrl_map(s_kb, kNumCtrl); break;
  case Layer::Pad: lv_btnmatrix_set_map(s_kb, const_cast<const char **>(kPad)); lv_btnmatrix_set_ctrl_map(s_kb, kPadCtrl); break;
  }
}

void restorePadding() {
  for (int i = 0; i < s_paddedN; ++i)
    if (lv_obj_is_valid(s_padded[i])) lv_obj_set_style_pad_bottom(s_padded[i], s_padOrig[i], 0);
  s_paddedN = 0;
}

void padAncestors(lv_obj_t *ta) {
  restorePadding();
  lv_obj_update_layout(ta);
  lv_area_t a;
  lv_obj_get_coords(ta, &a);
  // Already visible above the keyboard (e.g. top inputs, prompts, or apps that resize their own page)
  if (a.y2 < LV_VER_RES - Keyboard::kHeight - 4) return;
  // Pad only the nearest scrollable container (never lv_scr_act() or lv_layer_top())
  for (lv_obj_t *p = lv_obj_get_parent(ta); p && lv_obj_get_parent(p) != nullptr; p = lv_obj_get_parent(p)) {
    if (!lv_obj_has_flag(p, LV_OBJ_FLAG_SCROLLABLE)) continue;
    s_padded[0] = p;
    s_padOrig[0] = lv_obj_get_style_pad_bottom(p, 0);
    lv_obj_set_style_pad_bottom(p, s_padOrig[0] + Keyboard::kHeight, 0);
    s_paddedN = 1;
    lv_obj_update_layout(p);
    lv_obj_scroll_to_view(ta, LV_ANIM_ON);
    break;
  }
}

void slide(lv_coord_t from, lv_coord_t to, bool hideAtEnd) {
  lv_anim_t a;
  lv_anim_init(&a);
  lv_anim_set_var(&a, s_kb);
  lv_anim_set_values(&a, from, to);
  lv_anim_set_time(&a, 150);
  lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
  lv_anim_set_exec_cb(&a, [](void *o, int32_t v) { lv_obj_set_y(static_cast<lv_obj_t *>(o), (lv_coord_t)v); });
  if (hideAtEnd)
    lv_anim_set_ready_cb(&a, [](lv_anim_t *an) {
      if (!s_visible) lv_obj_add_flag(static_cast<lv_obj_t *>(an->var), LV_OBJ_FLAG_HIDDEN);
    });
  lv_anim_start(&a);
}

void insert(const char *txt) {
  if (!s_ta) return;
  lv_textarea_add_text(s_ta, txt);
}

void onKey(lv_event_t *e) {
  uint16_t id = lv_btnmatrix_get_selected_btn(s_kb);
  if (id == LV_BTNMATRIX_BTN_NONE) return;
  const char *t = lv_btnmatrix_get_btn_text(s_kb, id);
  if (!t) return;
  AudioService::keyClick();
  (void)e;
  if (!strcmp(t, KB_SHIFT)) {
    uint32_t now = lv_tick_get();
    if (s_layer == Layer::Upper && now - s_lastShiftMs < 400) {
      s_capsLock = true;
    } else if (s_layer == Layer::Upper) {
      s_capsLock = false;
      setLayer(Layer::Lower);
    } else {
      s_capsLock = false;
      setLayer(Layer::Upper);
    }
    s_lastShiftMs = now;
    if (s_capsLock) lv_btnmatrix_set_btn_ctrl(s_kb, 19, LV_BTNMATRIX_CTRL_CHECKED);
    else lv_btnmatrix_clear_btn_ctrl(s_kb, 19, LV_BTNMATRIX_CTRL_CHECKED);
    return;
  }
  if (!strcmp(t, "123")) return setLayer(Layer::Num);
  if (!strcmp(t, "#+=")) return setLayer(Layer::Sym);
  if (!strcmp(t, "abc")) return setLayer(Layer::Lower);
  if (!strcmp(t, KB_HIDE)) return Keyboard::hide();
  if (!s_ta) return;
  if (!strcmp(t, KB_BKSP)) {
    lv_textarea_del_char(s_ta);
    return;
  }
  if (!strcmp(t, KB_ENTER)) {
    if (lv_textarea_get_one_line(s_ta)) {
      lv_obj_t *ta = s_ta;
      lv_event_send(ta, LV_EVENT_READY, nullptr);
      if (s_ta == ta) Keyboard::hide();
    } else {
      insert("\n");
    }
    return;
  }
  insert(!strcmp(t, "space") ? " " : t);
  if (s_layer == Layer::Upper && !s_capsLock) setLayer(Layer::Lower);
}

void hideLater(lv_timer_t *) {
  s_hideTimer = nullptr;
  if (s_ta && lv_obj_is_valid(s_ta) && lv_obj_has_state(s_ta, LV_STATE_FOCUSED)) return;
  Keyboard::hide();
}

void taDefocused(lv_event_t *e) {
  if (lv_event_get_target(e) != s_ta) return;
  if (s_hideTimer) lv_timer_del(s_hideTimer);
  s_hideTimer = lv_timer_create(hideLater, 60, nullptr);
  lv_timer_set_repeat_count(s_hideTimer, 1);
}

void taDeleted(lv_event_t *e) {
  if (lv_event_get_target(e) != s_ta) return;
  s_ta = nullptr;
  Keyboard::hide();
}
} // namespace

namespace Keyboard {

void begin() {
  s_kb = lv_btnmatrix_create(lv_layer_top());
  lv_obj_remove_style_all(s_kb);
  lv_obj_set_size(s_kb, 320, kHeight);
  lv_obj_set_pos(s_kb, 0, 480);
  lv_obj_add_style(s_kb, Theme::screen(), LV_PART_MAIN);
  lv_obj_set_style_pad_all(s_kb, 4, LV_PART_MAIN);
  lv_obj_set_style_pad_gap(s_kb, 4, LV_PART_MAIN);
  lv_obj_set_style_border_side(s_kb, LV_BORDER_SIDE_TOP, LV_PART_MAIN);
  lv_obj_add_style(s_kb, Theme::divider(), LV_PART_MAIN);
  lv_obj_add_style(s_kb, Theme::screen(), LV_PART_MAIN);
  lv_obj_set_style_border_width(s_kb, 1, LV_PART_MAIN);
  lv_obj_add_style(s_kb, Theme::btn(), LV_PART_ITEMS);
  lv_obj_set_style_radius(s_kb, 7, LV_PART_ITEMS);
  lv_obj_set_style_pad_all(s_kb, 0, LV_PART_ITEMS);
  lv_obj_set_style_text_font(s_kb, Theme::font16(), LV_PART_ITEMS);
  lv_obj_add_style(s_kb, Theme::btnPressed(), LV_PART_ITEMS | LV_STATE_PRESSED);
  lv_obj_add_style(s_kb, Theme::accent(), LV_PART_ITEMS | LV_STATE_CHECKED);
  lv_obj_set_style_min_width(s_kb, 30, LV_PART_ITEMS);
  lv_obj_clear_flag(s_kb, LV_OBJ_FLAG_CLICK_FOCUSABLE);
  lv_obj_add_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
  setLayer(Layer::Lower);
  lv_obj_add_event_cb(s_kb, onKey, LV_EVENT_VALUE_CHANGED, nullptr);
}

void attach(lv_obj_t *ta, Mode mode) {
  if (!s_kb || !ta) return;
  if (s_hideTimer) {
    lv_timer_del(s_hideTimer);
    s_hideTimer = nullptr;
  }
  if (s_ta != ta) {
    if (s_ta && lv_obj_is_valid(s_ta)) {
      lv_obj_remove_event_cb(s_ta, taDefocused);
      lv_obj_remove_event_cb(s_ta, taDeleted);
    }
    s_ta = ta;
    lv_obj_add_event_cb(ta, taDefocused, LV_EVENT_DEFOCUSED, nullptr);
    lv_obj_add_event_cb(ta, taDeleted, LV_EVENT_DELETE, nullptr);
  }
  lv_obj_add_state(ta, LV_STATE_FOCUSED);
  setLayer(mode == Mode::Text ? Layer::Lower : Layer::Pad);
  s_capsLock = false;
  lv_obj_move_foreground(s_kb);
  if (!s_visible) {
    s_visible = true;
    lv_obj_clear_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
    slide(480, 480 - kHeight, false);
  }
  padAncestors(ta);
}

void hide() {
  if (s_hideTimer) {
    lv_timer_del(s_hideTimer);
    s_hideTimer = nullptr;
  }
  restorePadding();
  if (s_ta && lv_obj_is_valid(s_ta)) {
    lv_obj_clear_state(s_ta, LV_STATE_FOCUSED);
    lv_obj_remove_event_cb(s_ta, taDefocused);
    lv_obj_remove_event_cb(s_ta, taDeleted);
  }
  s_ta = nullptr;
  if (!s_visible) return;
  s_visible = false;
  slide(480 - kHeight, 480, true);
}

bool visible() { return s_visible; }
lv_obj_t *target() { return s_ta; }

} // namespace Keyboard
