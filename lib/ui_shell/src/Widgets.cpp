#include "Widgets.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "AppManager.h"
#include "Keyboard.h"
#include "Theme.h"

namespace {
// Per-widget extension data stored in the widget's user_data, freed on delete.
struct Ext {
  Ui::Cb cb;
  Ui::IndexCb icb;
  Ui::TextCb tcb;
  void *ud;
  lv_obj_t *a; // title / value label / textarea
  lv_obj_t *b; // subtitle / switch / slider
  lv_obj_t *c; // right label
  int v[4];    // min, max, step, value
  Ui::Cb doneCb;
  void *doneUd;
  Ui::Cb changeCb;
  void *changeUd;
};

void extDelete(lv_event_t *e) {
  lv_obj_t *o = lv_event_get_target(e);
  Ext *x = static_cast<Ext *>(lv_event_get_user_data(e));
  if (lv_obj_get_user_data(o) == x) lv_obj_set_user_data(o, nullptr);
  if (x) lv_mem_free(x);
}

Ext *ext(lv_obj_t *o) {
  Ext *x = static_cast<Ext *>(lv_obj_get_user_data(o));
  if (x) return x;
  x = static_cast<Ext *>(lv_mem_alloc(sizeof(Ext)));
  if (!x) return nullptr;
  memset(x, 0, sizeof(Ext));
  lv_obj_set_user_data(o, x);
  lv_obj_add_event_cb(o, extDelete, LV_EVENT_DELETE, x);
  return x;
}

Ext *extOf(lv_obj_t *o) { return o ? static_cast<Ext *>(lv_obj_get_user_data(o)) : nullptr; }

void clickCb(lv_event_t *e) {
  Ext *x = extOf(lv_event_get_current_target(e));
  if (x && x->cb) x->cb(x->ud);
}

void styleBtn(lv_obj_t *b, bool accent) {
  lv_obj_remove_style_all(b);
  lv_obj_add_style(b, Theme::btn(), 0);
  lv_obj_add_style(b, Theme::btnPressed(), LV_STATE_PRESSED);
  if (accent) {
    lv_obj_add_style(b, Theme::accent(), 0);
    lv_obj_add_style(b, Theme::accentPressed(), LV_STATE_PRESSED);
  }
  lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(b, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
}

// ---------------------------------------------------------------- modal stack
constexpr int kModalMax = 8;
lv_obj_t *s_modals[kModalMax];
int s_modalCount = 0;

void modalDeleted(lv_event_t *e) {
  lv_obj_t *o = lv_event_get_target(e);
  for (int i = 0; i < s_modalCount; ++i)
    if (s_modals[i] == o) {
      for (int j = i; j < s_modalCount - 1; ++j) s_modals[j] = s_modals[j + 1];
      --s_modalCount;
      break;
    }
}

// Remove a modal from the stack and delete it on the next LVGL cycle. A modal
// that is no longer on the stack is already being deleted: never twice.
void dismissModal(lv_obj_t *ov) {
  for (int i = 0; i < s_modalCount; ++i)
    if (s_modals[i] == ov) {
      for (int j = i; j < s_modalCount - 1; ++j) s_modals[j] = s_modals[j + 1];
      --s_modalCount;
      lv_obj_del_async(ov);
      return;
    }
}

void overlayClicked(lv_event_t *e) {
  if (lv_event_get_target(e) != lv_event_get_current_target(e)) return;
  lv_obj_t *ov = lv_event_get_current_target(e);
  if (lv_obj_has_flag(ov, LV_OBJ_FLAG_USER_1)) { // dismissable by tapping outside
    Keyboard::hide();
    dismissModal(ov);
  }
}

lv_obj_t *overlay(bool dismissable) {
  lv_obj_t *ov = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(ov);
  lv_obj_add_style(ov, Theme::overlay(), 0);
  lv_obj_set_size(ov, LV_HOR_RES, LV_VER_RES);
  lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(ov, LV_OBJ_FLAG_SCROLLABLE);
  if (dismissable) lv_obj_add_flag(ov, LV_OBJ_FLAG_USER_1);
  lv_obj_add_event_cb(ov, overlayClicked, LV_EVENT_CLICKED, nullptr);
  lv_obj_add_event_cb(ov, modalDeleted, LV_EVENT_DELETE, nullptr);
  if (s_modalCount == kModalMax) dismissModal(s_modals[0]); // keep the stack bounded
  s_modals[s_modalCount++] = ov;
  lv_obj_move_foreground(ov);
  return ov;
}

lv_obj_t *dialogBox(lv_obj_t *ov, const char *title) {
  lv_obj_t *box = lv_obj_create(ov);
  lv_obj_remove_style_all(box);
  lv_obj_add_style(box, Theme::sheet(), 0);
  lv_obj_set_width(box, 288);
  lv_obj_set_height(box, LV_SIZE_CONTENT);
  lv_obj_align(box, LV_ALIGN_CENTER, 0, -30);
  lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(box, 10, 0);
  lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
  if (title) {
    lv_obj_t *t = lv_label_create(box);
    lv_obj_add_style(t, Theme::title(), 0);
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(t, lv_pct(100));
    lv_label_set_text(t, title);
  }
  return box;
}

struct ModalCtx {
  Ui::Cb ok;
  Ui::TextCb okText;
  Ui::IndexCb pick;
  void *ud;
  lv_obj_t *ov;
  lv_obj_t *ta;
};

void modalCtxFree(lv_event_t *e) { lv_mem_free(lv_event_get_user_data(e)); }

ModalCtx *modalCtx(lv_obj_t *ov) {
  ModalCtx *c = static_cast<ModalCtx *>(lv_mem_alloc(sizeof(ModalCtx)));
  if (!c) return nullptr;
  memset(c, 0, sizeof(*c));
  c->ov = ov;
  lv_obj_add_event_cb(ov, modalCtxFree, LV_EVENT_DELETE, c);
  return c;
}

void modalCancel(lv_event_t *e) {
  ModalCtx *c = static_cast<ModalCtx *>(lv_event_get_user_data(e));
  Keyboard::hide();
  dismissModal(c->ov);
}

void confirmOk(lv_event_t *e) {
  ModalCtx *c = static_cast<ModalCtx *>(lv_event_get_user_data(e));
  Ui::Cb cb = c->ok;
  void *ud = c->ud;
  dismissModal(c->ov);
  if (cb) cb(ud);
}

void promptOk(lv_event_t *e) {
  ModalCtx *c = static_cast<ModalCtx *>(lv_event_get_user_data(e));
  static char buf[256];
  strlcpy(buf, lv_textarea_get_text(c->ta), sizeof(buf));
  Ui::TextCb cb = c->okText;
  void *ud = c->ud;
  Keyboard::hide();
  dismissModal(c->ov);
  if (cb) cb(ud, buf);
}

void sheetPick(lv_event_t *e) {
  ModalCtx *c = static_cast<ModalCtx *>(lv_event_get_user_data(e));
  int idx = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e));
  Ui::IndexCb cb = c->pick;
  void *ud = c->ud;
  dismissModal(c->ov);
  if (cb) cb(ud, idx);
}

lv_obj_t *dialogButton(lv_obj_t *parent, const char *text, bool accent, lv_event_cb_t cb, void *ctx) {
  lv_obj_t *b = lv_btn_create(parent);
  styleBtn(b, accent);
  lv_obj_set_flex_grow(b, 1);
  lv_obj_set_height(b, 44);
  lv_obj_t *l = lv_label_create(b);
  lv_label_set_text(l, text);
  lv_obj_center(l);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ctx);
  return b;
}

// ---------------------------------------------------------------- inputs
void taFocused(lv_event_t *e) {
  lv_obj_t *ta = lv_event_get_target(e);
  Keyboard::Mode m = Keyboard::Mode::Text;
  if (lv_obj_has_flag(ta, LV_OBJ_FLAG_USER_2)) m = Keyboard::Mode::Number;
  if (lv_obj_has_flag(ta, LV_OBJ_FLAG_USER_3)) m = Keyboard::Mode::Decimal;
  Keyboard::attach(ta, m);
}

void taReady(lv_event_t *e) {
  Ext *x = extOf(lv_event_get_target(e));
  if (x && x->doneCb) x->doneCb(x->doneUd);
}

// The hint is our own muted label inside the field, shown while it is empty.
void syncHint(lv_obj_t *ta) {
  Ext *x = extOf(ta);
  if (!x || !x->a) return;
  const char *t = lv_textarea_get_text(ta);
  if (t && *t)
    lv_obj_add_flag(x->a, LV_OBJ_FLAG_HIDDEN);
  else
    lv_obj_clear_flag(x->a, LV_OBJ_FLAG_HIDDEN);
}

void taChanged(lv_event_t *e) {
  lv_obj_t *ta = lv_event_get_target(e);
  syncHint(ta);
  Ext *x = extOf(ta);
  if (x && x->changeCb) x->changeCb(x->changeUd);
}

void switchChanged(lv_event_t *e) {
  lv_obj_t *sw = lv_event_get_target(e);
  Ext *x = extOf(lv_obj_get_parent(sw));
  if (x && x->icb) x->icb(x->ud, lv_obj_has_state(sw, LV_STATE_CHECKED) ? 1 : 0);
}

void sliderChanged(lv_event_t *e) {
  lv_obj_t *sl = lv_event_get_target(e);
  lv_obj_t *rowObj = static_cast<lv_obj_t *>(lv_event_get_user_data(e));
  Ext *x = extOf(rowObj);
  if (!x) return;
  int v = lv_slider_get_value(sl);
  if (x->c) lv_label_set_text_fmt(x->c, "%d", v);
  if (x->icb && lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) x->icb(x->ud, v);
}

void tabsChanged(lv_event_t *e) {
  lv_obj_t *bm = lv_event_get_target(e);
  Ext *x = extOf(bm);
  uint16_t id = lv_btnmatrix_get_selected_btn(bm);
  if (id == LV_BTNMATRIX_BTN_NONE) return;
  if (x && x->v[3] == (int)id) return;
  if (x) x->v[3] = id;
  if (x && x->icb) x->icb(x->ud, id);
}

void stepperRefresh(lv_obj_t *st) {
  Ext *x = extOf(st);
  if (x && x->a) lv_label_set_text_fmt(x->a, "%d", x->v[3]);
}

void stepperClick(lv_event_t *e) {
  lv_obj_t *btn = lv_event_get_current_target(e);
  lv_obj_t *st = lv_obj_get_parent(btn);
  Ext *x = extOf(st);
  if (!x) return;
  int dir = (int)(intptr_t)lv_event_get_user_data(e);
  int v = x->v[3] + dir * x->v[2];
  if (v < x->v[0]) v = x->v[0];
  if (v > x->v[1]) v = x->v[1];
  if (v == x->v[3]) return;
  x->v[3] = v;
  stepperRefresh(st);
  if (x->icb) x->icb(x->ud, v);
}

void dropdownChanged(lv_event_t *e) {
  lv_obj_t *dd = lv_event_get_target(e);
  Ext *x = extOf(dd);
  if (x && x->icb) x->icb(x->ud, (int)lv_dropdown_get_selected(dd));
}
} // namespace

namespace Ui {

// Layout-only container: not clickable, so a press on it reaches the widget
// it sits in (a list row, a card) instead of stopping here. Callers that
// want presses or drag-scrolling add LV_OBJ_FLAG_CLICKABLE themselves.
lv_obj_t *plain(lv_obj_t *parent) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
  return o;
}

lv_obj_t *column(lv_obj_t *parent, lv_coord_t gap) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_add_style(o, Theme::scrollbar(), LV_PART_SCROLLBAR);
  lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(o, gap, 0);
  lv_obj_set_style_pad_all(o, kPad, 0);
  lv_obj_set_scroll_dir(o, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_ACTIVE);
  return o;
}

lv_obj_t *row(lv_obj_t *parent, lv_coord_t gap) {
  lv_obj_t *o = plain(parent);
  lv_obj_set_width(o, lv_pct(100));
  lv_obj_set_height(o, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(o, gap, 0);
  return o;
}

lv_obj_t *body(lv_obj_t *root, bool withHeader) {
  lv_obj_t *b = column(root, 8);
  lv_coord_t top = withHeader ? kHeaderH : 0;
  lv_obj_set_pos(b, 0, top);
  lv_obj_set_size(b, kW, lv_obj_get_height(root) > 0 ? lv_obj_get_height(root) - top : kContentH - top);
  lv_obj_set_style_pad_top(b, 4, 0);
  lv_obj_set_style_pad_bottom(b, 16, 0);
  return b;
}

lv_obj_t *card(lv_obj_t *parent) {
  lv_obj_t *c = lv_obj_create(parent);
  lv_obj_remove_style_all(c);
  lv_obj_add_style(c, Theme::card(), 0);
  lv_obj_set_width(c, lv_pct(100));
  lv_obj_set_height(c, LV_SIZE_CONTENT);
  lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
  return c;
}

lv_obj_t *divider(lv_obj_t *parent) {
  lv_obj_t *d = plain(parent);
  lv_obj_add_style(d, Theme::divider(), 0);
  lv_obj_set_size(d, lv_pct(100), 1);
  return d;
}

Header header(lv_obj_t *root, const char *title, const char *actionSymbol, Cb onAction, void *ud) {
  Header h = {};
  h.bar = plain(root);
  lv_obj_set_size(h.bar, kW, kHeaderH);
  lv_obj_set_pos(h.bar, 0, 0);
  h.back = iconButton(h.bar, LV_SYMBOL_LEFT, [](void *) { AppManager::back(); }, nullptr, 40);
  lv_obj_align(h.back, LV_ALIGN_LEFT_MID, 6, 0);
  lv_obj_set_style_bg_opa(h.back, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(h.back, 0, 0);
  h.title = lv_label_create(h.bar);
  lv_obj_add_style(h.title, Theme::title(), 0);
  lv_label_set_long_mode(h.title, LV_LABEL_LONG_DOT);
  lv_obj_set_width(h.title, 220);
  lv_obj_set_style_text_align(h.title, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_text(h.title, title);
  lv_obj_align(h.title, LV_ALIGN_CENTER, 0, 0);
  if (actionSymbol) {
    h.action = iconButton(h.bar, actionSymbol, onAction, ud, 40);
    lv_obj_align(h.action, LV_ALIGN_RIGHT_MID, -6, 0);
  }
  return h;
}

lv_obj_t *label(lv_obj_t *parent, const char *text, lv_style_t *style) {
  lv_obj_t *l = lv_label_create(parent);
  if (style) lv_obj_add_style(l, style, 0);
  lv_label_set_text(l, text ? text : "");
  return l;
}

lv_obj_t *labelWrap(lv_obj_t *parent, const char *text, lv_style_t *style) {
  lv_obj_t *l = label(parent, text, style);
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(l, lv_pct(100));
  return l;
}

lv_obj_t *sectionTitle(lv_obj_t *parent, const char *text) {
  lv_obj_t *l = label(parent, text, Theme::small());
  lv_obj_set_style_pad_top(l, 6, 0);
  return l;
}

lv_obj_t *button(lv_obj_t *parent, const char *text, bool accent, Cb cb, void *ud) {
  lv_obj_t *b = lv_btn_create(parent);
  styleBtn(b, accent);
  lv_obj_set_height(b, 44);
  lv_obj_t *l = lv_label_create(b);
  lv_label_set_text(l, text);
  lv_obj_center(l);
  Ext *x = ext(b);
  if (x) {
    x->cb = cb;
    x->ud = ud;
  }
  lv_obj_add_event_cb(b, clickCb, LV_EVENT_CLICKED, nullptr);
  return b;
}

lv_obj_t *iconButton(lv_obj_t *parent, const char *symbol, Cb cb, void *ud, lv_coord_t size) {
  lv_obj_t *b = button(parent, symbol, false, cb, ud);
  lv_obj_set_size(b, size, size);
  lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_pad_all(b, 0, 0);
  return b;
}

lv_obj_t *vecButton(lv_obj_t *parent, IconId icon, Cb cb, void *ud, lv_coord_t size, bool accent) {
  lv_obj_t *b = lv_btn_create(parent);
  styleBtn(b, accent);
  lv_obj_set_size(b, size, size);
  lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_pad_all(b, 0, 0);
  lv_obj_t *img = VectorIcons::create(b, icon, size * 11 / 20, nullptr);
  lv_obj_center(img);
  Ext *x = ext(b);
  if (x) {
    x->cb = cb;
    x->ud = ud;
  }
  lv_obj_add_event_cb(b, clickCb, LV_EVENT_CLICKED, nullptr);
  return b;
}

void setButtonText(lv_obj_t *btn, const char *text) {
  lv_obj_t *l = lv_obj_get_child(btn, 0);
  if (l && lv_obj_check_type(l, &lv_label_class)) lv_label_set_text(l, text);
}

void styleAsAccent(lv_obj_t *btn, bool accent) {
  lv_obj_remove_style(btn, Theme::accent(), 0);
  lv_obj_remove_style(btn, Theme::accentPressed(), LV_STATE_PRESSED);
  if (accent) {
    lv_obj_add_style(btn, Theme::accent(), 0);
    lv_obj_add_style(btn, Theme::accentPressed(), LV_STATE_PRESSED);
  }
}

lv_obj_t *listRow(lv_obj_t *parent, const char *title, const RowOpts &o, Cb cb, void *ud) {
  lv_obj_t *r = lv_obj_create(parent);
  lv_obj_remove_style_all(r);
  lv_obj_add_style(r, Theme::card(), 0);
  lv_obj_add_style(r, Theme::btnPressed(), LV_STATE_PRESSED);
  lv_obj_set_style_pad_all(r, 10, 0);
  lv_obj_set_style_radius(r, 12, 0);
  lv_obj_set_width(r, lv_pct(100));
  lv_obj_set_height(r, LV_SIZE_CONTENT);
  lv_obj_set_style_min_height(r, 52, 0);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(r, 10, 0);
  lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
  if (cb) lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
  else lv_obj_clear_flag(r, LV_OBJ_FLAG_CLICKABLE);
  if (o.icon != IconId::Count || o.symbol) {
    lv_obj_t *ib = plain(r);
    lv_obj_set_size(ib, 34, 34);
    lv_obj_set_style_radius(ib, 10, 0);
    lv_obj_set_style_bg_opa(ib, LV_OPA_COVER, 0);
    lv_obj_add_style(ib, o.accentIcon ? Theme::accent() : Theme::btn(), 0);
    lv_obj_set_style_pad_all(ib, 0, 0);
    lv_obj_set_style_border_width(ib, 0, 0);
    if (o.icon != IconId::Count) {
      lv_obj_t *img = VectorIcons::create(ib, o.icon, 22, o.accentIcon ? Theme::iconInk() : Theme::iconText());
      lv_obj_center(img);
    } else {
      lv_obj_t *s = lv_label_create(ib);
      lv_label_set_text(s, o.symbol);
      lv_obj_center(s);
    }
  }
  lv_obj_t *txt = plain(r);
  lv_obj_set_flex_grow(txt, 1);
  lv_obj_set_height(txt, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(txt, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(txt, 2, 0);
  Ext *x = ext(r);
  lv_obj_t *t = lv_label_create(txt);
  lv_obj_set_style_text_font(t, Theme::font16(), 0);
  lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
  lv_obj_set_width(t, lv_pct(100));
  lv_label_set_text(t, title ? title : "");
  lv_obj_t *s = nullptr;
  if (o.subtitle) {
    s = lv_label_create(txt);
    lv_obj_add_style(s, Theme::small(), 0);
    lv_label_set_long_mode(s, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s, lv_pct(100));
    lv_label_set_text(s, o.subtitle);
  }
  lv_obj_t *rt = nullptr;
  if (o.right) {
    rt = lv_label_create(r);
    lv_obj_add_style(rt, Theme::muted(), 0);
    lv_label_set_text(rt, o.right);
  }
  if (o.chevron) {
    lv_obj_t *ch = lv_label_create(r);
    lv_obj_add_style(ch, Theme::muted(), 0);
    lv_label_set_text(ch, LV_SYMBOL_RIGHT);
  }
  if (x) {
    x->cb = cb;
    x->ud = ud;
    x->a = t;
    x->b = s;
    x->c = rt;
  }
  if (cb) lv_obj_add_event_cb(r, clickCb, LV_EVENT_CLICKED, nullptr);
  return r;
}

lv_obj_t *rowTitle(lv_obj_t *r) {
  Ext *x = extOf(r);
  return x ? x->a : nullptr;
}
lv_obj_t *rowSubtitle(lv_obj_t *r) {
  Ext *x = extOf(r);
  return x ? x->b : nullptr;
}
lv_obj_t *rowRight(lv_obj_t *r) {
  Ext *x = extOf(r);
  return x ? x->c : nullptr;
}

lv_obj_t *toggleRow(lv_obj_t *parent, const char *title, bool on, IndexCb cb, void *ud) {
  RowOpts o;
  lv_obj_t *r = listRow(parent, title, o, nullptr, nullptr);
  lv_obj_t *sw = lv_switch_create(r);
  lv_obj_add_style(sw, Theme::btn(), LV_PART_MAIN);
  lv_obj_set_style_radius(sw, LV_RADIUS_CIRCLE, LV_PART_MAIN);
  lv_obj_set_style_pad_all(sw, 0, LV_PART_MAIN);
  lv_obj_add_style(sw, Theme::indicator(), LV_PART_INDICATOR | LV_STATE_CHECKED);
  lv_obj_add_style(sw, Theme::knob(), LV_PART_KNOB);
  lv_obj_set_size(sw, 48, 26);
  if (on) lv_obj_add_state(sw, LV_STATE_CHECKED);
  Ext *x = extOf(r);
  if (x) {
    x->icb = cb;
    x->ud = ud;
    x->b = sw;
  }
  lv_obj_add_event_cb(sw, switchChanged, LV_EVENT_VALUE_CHANGED, nullptr);
  return r;
}

lv_obj_t *rowSwitch(lv_obj_t *r) {
  Ext *x = extOf(r);
  return x ? x->b : nullptr;
}

lv_obj_t *sliderRow(lv_obj_t *parent, const char *title, int min, int max, int value, IndexCb cb, void *ud) {
  lv_obj_t *c = card(parent);
  lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(c, 10, 0);
  lv_obj_t *top = row(c, 8);
  lv_obj_t *t = label(top, title, nullptr);
  lv_obj_set_flex_grow(t, 1);
  lv_obj_t *v = label(top, "", Theme::muted());
  lv_label_set_text_fmt(v, "%d", value);
  lv_obj_t *sl = lv_slider_create(c);
  lv_obj_add_style(sl, Theme::btn(), LV_PART_MAIN);
  lv_obj_set_style_pad_all(sl, 0, LV_PART_MAIN);
  lv_obj_set_style_radius(sl, 4, LV_PART_MAIN);
  lv_obj_add_style(sl, Theme::indicator(), LV_PART_INDICATOR);
  lv_obj_add_style(sl, Theme::knob(), LV_PART_KNOB);
  lv_obj_set_style_pad_all(sl, 6, LV_PART_KNOB);
  lv_obj_set_width(sl, lv_pct(96));
  lv_obj_set_height(sl, 8);
  lv_obj_set_style_align(sl, LV_ALIGN_CENTER, 0);
  lv_slider_set_range(sl, min, max);
  lv_slider_set_value(sl, value, LV_ANIM_OFF);
  Ext *x = ext(c);
  if (x) {
    x->icb = cb;
    x->ud = ud;
    x->a = t;
    x->b = sl;
    x->c = v;
  }
  lv_obj_add_event_cb(sl, sliderChanged, LV_EVENT_VALUE_CHANGED, c);
  return c;
}

lv_obj_t *rowSlider(lv_obj_t *r) {
  Ext *x = extOf(r);
  return x ? x->b : nullptr;
}

lv_obj_t *tabs(lv_obj_t *parent, const char *const *names, int count, int selected, IndexCb cb, void *ud) {
  // lv_btnmatrix keeps the map pointer: build it in LVGL memory owned by the widget
  const char **map = static_cast<const char **>(lv_mem_alloc(sizeof(char *) * (size_t)(count + 1)));
  lv_obj_t *bm = lv_btnmatrix_create(parent);
  if (map) {
    for (int i = 0; i < count; ++i) map[i] = names[i];
    map[count] = "";
    lv_btnmatrix_set_map(bm, map);
    lv_obj_add_event_cb(
        bm, [](lv_event_t *e) { lv_mem_free(lv_event_get_user_data(e)); }, LV_EVENT_DELETE, map);
  }
  lv_obj_remove_style_all(bm);
  lv_obj_add_style(bm, Theme::btn(), LV_PART_MAIN);
  lv_obj_set_style_pad_all(bm, 3, LV_PART_MAIN);
  lv_obj_set_style_pad_gap(bm, 3, LV_PART_MAIN);
  lv_obj_set_style_radius(bm, 12, LV_PART_MAIN);
  lv_obj_set_style_radius(bm, 9, LV_PART_ITEMS);
  lv_obj_set_style_bg_opa(bm, LV_OPA_TRANSP, LV_PART_ITEMS);
  lv_obj_set_style_text_font(bm, Theme::font14(), LV_PART_ITEMS);
  lv_obj_add_style(bm, Theme::text(), LV_PART_ITEMS);
  lv_obj_add_style(bm, Theme::accent(), LV_PART_ITEMS | LV_STATE_CHECKED);
  lv_obj_add_style(bm, Theme::btnPressed(), LV_PART_ITEMS | LV_STATE_PRESSED);
  lv_obj_set_size(bm, lv_pct(100), 38);
  lv_btnmatrix_set_btn_ctrl_all(bm, LV_BTNMATRIX_CTRL_CHECKABLE);
  lv_btnmatrix_set_one_checked(bm, true);
  if (selected >= 0 && selected < count) lv_btnmatrix_set_btn_ctrl(bm, (uint16_t)selected, LV_BTNMATRIX_CTRL_CHECKED);
  Ext *x = ext(bm);
  if (x) {
    x->icb = cb;
    x->ud = ud;
    x->v[3] = selected;
  }
  lv_obj_add_event_cb(bm, tabsChanged, LV_EVENT_VALUE_CHANGED, nullptr);
  return bm;
}

void tabsSelect(lv_obj_t *bm, int idx) {
  lv_btnmatrix_set_btn_ctrl(bm, (uint16_t)idx, LV_BTNMATRIX_CTRL_CHECKED);
  Ext *x = extOf(bm);
  if (x) x->v[3] = idx;
}

lv_obj_t *stepper(lv_obj_t *parent, int min, int max, int step, int value, IndexCb cb, void *ud) {
  lv_obj_t *st = row(parent, 6);
  lv_obj_set_width(st, LV_SIZE_CONTENT);
  lv_obj_t *minus = iconButton(st, LV_SYMBOL_MINUS, nullptr, nullptr, 36);
  lv_obj_t *val = label(st, "", Theme::text());
  lv_obj_set_style_text_font(val, Theme::font16(), 0);
  lv_obj_set_width(val, 54);
  lv_obj_set_style_text_align(val, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_t *plus = iconButton(st, LV_SYMBOL_PLUS, nullptr, nullptr, 36);
  lv_obj_add_event_cb(minus, stepperClick, LV_EVENT_CLICKED, (void *)(intptr_t)-1);
  lv_obj_add_event_cb(plus, stepperClick, LV_EVENT_CLICKED, (void *)(intptr_t)1);
  Ext *x = ext(st);
  if (x) {
    x->icb = cb;
    x->ud = ud;
    x->a = val;
    x->v[0] = min;
    x->v[1] = max;
    x->v[2] = step > 0 ? step : 1;
    x->v[3] = value;
  }
  stepperRefresh(st);
  return st;
}

int stepperValue(lv_obj_t *st) {
  Ext *x = extOf(st);
  return x ? x->v[3] : 0;
}

void stepperSet(lv_obj_t *st, int value) {
  Ext *x = extOf(st);
  if (!x) return;
  x->v[3] = value < x->v[0] ? x->v[0] : (value > x->v[1] ? x->v[1] : value);
  stepperRefresh(st);
}

lv_obj_t *dropdown(lv_obj_t *parent, const char *options, int selected, IndexCb cb, void *ud) {
  lv_obj_t *dd = lv_dropdown_create(parent);
  lv_obj_add_style(dd, Theme::input(), 0);
  lv_obj_set_style_pad_ver(dd, 8, 0);
  lv_dropdown_set_options(dd, options);
  lv_dropdown_set_selected(dd, (uint16_t)selected);
  lv_obj_t *list = lv_dropdown_get_list(dd);
  lv_obj_add_style(list, Theme::sheet(), 0);
  lv_obj_set_style_pad_all(list, 4, 0);
  lv_obj_add_style(list, Theme::accent(), LV_PART_SELECTED | LV_STATE_CHECKED);
  lv_obj_set_style_max_height(list, 260, 0);
  Ext *x = ext(dd);
  if (x) {
    x->icb = cb;
    x->ud = ud;
  }
  lv_obj_add_event_cb(dd, dropdownChanged, LV_EVENT_VALUE_CHANGED, nullptr);
  return dd;
}

lv_obj_t *input(lv_obj_t *parent, const char *hint, InputKind kind, size_t maxLen) {
  lv_obj_t *ta = lv_textarea_create(parent);
  lv_obj_remove_style_all(ta);
  lv_obj_add_style(ta, Theme::input(), 0);
  lv_obj_add_style(ta, Theme::inputFocused(), LV_STATE_FOCUSED);
  lv_obj_set_style_bg_color(ta, Theme::pal().accent, LV_PART_CURSOR);
  lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, LV_PART_CURSOR | LV_STATE_FOCUSED);
  lv_obj_set_style_width(ta, 2, LV_PART_CURSOR);
  lv_obj_add_style(ta, Theme::indicator(), LV_PART_SELECTED);
  lv_obj_set_width(ta, lv_pct(100));
  if (maxLen) lv_textarea_set_max_length(ta, (uint32_t)maxLen);
  switch (kind) {
  case InputKind::Multiline:
    lv_obj_set_height(ta, 120);
    break;
  case InputKind::Password:
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_password_mode(ta, true);
    break;
  case InputKind::Number:
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_accepted_chars(ta, "0123456789-");
    lv_obj_add_flag(ta, LV_OBJ_FLAG_USER_2);
    break;
  case InputKind::Decimal:
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_accepted_chars(ta, "0123456789.,-");
    lv_obj_add_flag(ta, LV_OBJ_FLAG_USER_3);
    break;
  case InputKind::Text: lv_textarea_set_one_line(ta, true); break;
  }
  lv_obj_add_event_cb(ta, taFocused, LV_EVENT_FOCUSED, nullptr);
  lv_obj_add_event_cb(ta, taFocused, LV_EVENT_CLICKED, nullptr);
  lv_obj_add_event_cb(ta, taReady, LV_EVENT_READY, nullptr);
  lv_obj_add_event_cb(ta, taChanged, LV_EVENT_VALUE_CHANGED, nullptr);
  Ext *x = ext(ta);
  if (x) {
    x->a = lv_label_create(ta);
    lv_obj_add_style(x->a, Theme::muted(), 0);
    lv_obj_clear_flag(x->a, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(x->a, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_label_set_text(x->a, hint ? hint : "");
    if (kind == InputKind::Multiline) lv_obj_align(x->a, LV_ALIGN_TOP_LEFT, 0, 0);
    else lv_obj_align(x->a, LV_ALIGN_LEFT_MID, 0, 0);
  }
  return ta;
}

void setHint(lv_obj_t *ta, const char *hint) {
  Ext *x = extOf(ta);
  if (!x || !x->a) return;
  lv_label_set_text(x->a, hint ? hint : "");
  syncHint(ta);
}

void onInputDone(lv_obj_t *ta, Cb cb, void *ud) {
  Ext *x = ext(ta);
  if (!x) return;
  x->doneCb = cb;
  x->doneUd = ud;
}

void onInputChanged(lv_obj_t *ta, Cb cb, void *ud) {
  Ext *x = ext(ta);
  if (!x) return;
  x->changeCb = cb;
  x->changeUd = ud;
}

void initials(const char *name, char out[3]) {
  out[0] = out[1] = out[2] = 0;
  int n = 0;
  bool start = true;
  for (const char *p = name; p && *p && n < 2; ++p) {
    if (*p == ' ') {
      start = true;
      continue;
    }
    if (start && isalnum((unsigned char)*p)) out[n++] = (char)toupper((unsigned char)*p);
    start = false;
  }
  if (n == 0) out[0] = '?';
}

lv_obj_t *avatar(lv_obj_t *parent, const char *name, uint8_t color, lv_coord_t size) {
  lv_obj_t *a = plain(parent);
  lv_obj_set_size(a, size, size);
  lv_obj_set_style_radius(a, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(a, Theme::avatarColor(color), 0);
  lv_obj_set_style_bg_opa(a, LV_OPA_COVER, 0);
  char ini[3];
  initials(name, ini);
  lv_obj_t *l = lv_label_create(a);
  lv_obj_set_style_text_color(l, lv_color_white(), 0);
  lv_obj_set_style_text_font(l, size >= 64 ? Theme::font28() : (size >= 40 ? Theme::font16() : Theme::font12()), 0);
  lv_label_set_text(l, ini);
  lv_obj_center(l);
  return a;
}

lv_obj_t *emptyState(lv_obj_t *parent, IconId icon, const char *text) {
  lv_obj_t *c = plain(parent);
  lv_obj_set_width(c, lv_pct(100));
  lv_obj_set_height(c, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_ver(c, 40, 0);
  lv_obj_set_style_pad_row(c, 12, 0);
  VectorIcons::create(c, icon, 48, Theme::iconMuted());
  lv_obj_t *l = label(c, text, Theme::muted());
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(l, 240);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  return c;
}

lv_obj_t *badge(lv_obj_t *parent, int count) {
  lv_obj_t *b = lv_label_create(parent);
  lv_obj_add_style(b, Theme::accent(), 0);
  lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_text_font(b, Theme::font12(), 0);
  lv_obj_set_style_pad_hor(b, 6, 0);
  lv_obj_set_style_pad_ver(b, 1, 0);
  lv_obj_set_style_min_width(b, 18, 0);
  lv_obj_set_style_text_align(b, LV_TEXT_ALIGN_CENTER, 0);
  setBadge(b, count);
  return b;
}

void setBadge(lv_obj_t *b, int count) {
  if (count <= 0) {
    lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  lv_obj_clear_flag(b, LV_OBJ_FLAG_HIDDEN);
  if (count > 99) lv_label_set_text(b, "99+");
  else lv_label_set_text_fmt(b, "%d", count);
}

lv_obj_t *progressBar(lv_obj_t *parent, lv_coord_t w, lv_coord_t h) {
  lv_obj_t *bar = lv_bar_create(parent);
  lv_obj_add_style(bar, Theme::btn(), LV_PART_MAIN);
  lv_obj_set_style_pad_all(bar, 0, LV_PART_MAIN);
  lv_obj_set_style_radius(bar, h / 2, LV_PART_MAIN);
  lv_obj_add_style(bar, Theme::indicator(), LV_PART_INDICATOR);
  lv_obj_set_style_radius(bar, h / 2, LV_PART_INDICATOR);
  lv_obj_set_size(bar, w, h);
  lv_bar_set_range(bar, 0, 100);
  return bar;
}

void confirm(const char *title, const char *text, const char *okText, Cb onOk, void *ud, bool destructive) {
  lv_obj_t *ov = overlay(true);
  ModalCtx *c = modalCtx(ov);
  if (!c) return;
  c->ok = onOk;
  c->ud = ud;
  lv_obj_t *box = dialogBox(ov, title);
  if (text) labelWrap(box, text, Theme::muted());
  lv_obj_t *btns = row(box, 10);
  dialogButton(btns, "Cancel", false, modalCancel, c);
  lv_obj_t *ok = dialogButton(btns, okText ? okText : "OK", !destructive, confirmOk, c);
  if (destructive) {
    lv_obj_set_style_bg_color(ok, Theme::pal().error, 0);
    lv_obj_set_style_text_color(ok, lv_color_white(), 0);
  }
}

void prompt(const char *title, const char *initial, const char *okText, TextCb onOk, void *ud, InputKind kind) {
  lv_obj_t *ov = overlay(false);
  ModalCtx *c = modalCtx(ov);
  if (!c) return;
  c->okText = onOk;
  c->ud = ud;
  lv_obj_t *box = dialogBox(ov, title);
  lv_obj_align(box, LV_ALIGN_TOP_MID, 0, 40);
  c->ta = input(box, "", kind == InputKind::Multiline ? InputKind::Text : kind, 250);
  if (initial) lv_textarea_set_text(c->ta, initial);
  lv_obj_add_event_cb(c->ta, promptOk, LV_EVENT_READY, c);
  lv_obj_t *btns = row(box, 10);
  dialogButton(btns, "Cancel", false, modalCancel, c);
  dialogButton(btns, okText ? okText : "OK", true, promptOk, c);
  lv_obj_add_state(c->ta, LV_STATE_FOCUSED);
  Keyboard::attach(c->ta, kind == InputKind::Number    ? Keyboard::Mode::Number
                          : kind == InputKind::Decimal ? Keyboard::Mode::Decimal
                                                       : Keyboard::Mode::Text);
}

void actionSheet(const char *title, const char *const *items, int count, IndexCb cb, void *ud) {
  lv_obj_t *ov = overlay(true);
  ModalCtx *c = modalCtx(ov);
  if (!c) return;
  c->pick = cb;
  c->ud = ud;
  lv_obj_t *box = lv_obj_create(ov);
  lv_obj_remove_style_all(box);
  lv_obj_add_style(box, Theme::sheet(), 0);
  lv_obj_set_width(box, 304);
  lv_obj_set_height(box, LV_SIZE_CONTENT);
  lv_obj_set_style_max_height(box, 400, 0);
  lv_obj_align(box, LV_ALIGN_BOTTOM_MID, 0, -28);
  lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(box, 6, 0);
  if (title) label(box, title, Theme::small());
  for (int i = 0; i < count; ++i) {
    lv_obj_t *b = lv_btn_create(box);
    styleBtn(b, false);
    lv_obj_set_size(b, lv_pct(100), 44);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, items[i]);
    lv_obj_center(l);
    lv_obj_set_user_data(b, (void *)(intptr_t)i);
    lv_obj_add_event_cb(b, sheetPick, LV_EVENT_CLICKED, c);
  }
  lv_obj_t *cancel = lv_btn_create(box);
  styleBtn(cancel, false);
  lv_obj_set_size(cancel, lv_pct(100), 44);
  lv_obj_t *cl = lv_label_create(cancel);
  lv_obj_add_style(cl, Theme::accentText(), 0);
  lv_label_set_text(cl, "Cancel");
  lv_obj_center(cl);
  lv_obj_add_event_cb(cancel, modalCancel, LV_EVENT_CLICKED, c);
}

void info(const char *title, const char *text) {
  lv_obj_t *ov = overlay(true);
  ModalCtx *c = modalCtx(ov);
  if (!c) return;
  lv_obj_t *box = dialogBox(ov, title);
  if (text) labelWrap(box, text, Theme::muted());
  lv_obj_t *btns = row(box, 10);
  dialogButton(btns, "OK", true, modalCancel, c);
}

namespace {
struct ChoiceCtx {
  Ui::IndexCb cb;
  void *ud;
  lv_obj_t *ov;
  bool answered;
};

void choiceAnswer(lv_event_t *e, int idx) {
  ChoiceCtx *c = static_cast<ChoiceCtx *>(lv_event_get_user_data(e));
  if (c->answered) return;
  c->answered = true;
  Ui::IndexCb cb = c->cb;
  void *ud = c->ud;
  dismissModal(c->ov);
  if (cb) cb(ud, idx);
}
void choiceYes(lv_event_t *e) { choiceAnswer(e, 1); }
void choiceNo(lv_event_t *e) { choiceAnswer(e, 0); }

void choiceDeleted(lv_event_t *e) {
  ChoiceCtx *c = static_cast<ChoiceCtx *>(lv_event_get_user_data(e));
  if (!c->answered && c->cb) c->cb(c->ud, -1);
  lv_mem_free(c);
}
} // namespace

void choice(const char *title, const char *text, const char *yesText, const char *noText, IndexCb cb, void *ud) {
  lv_obj_t *ov = overlay(false);
  ChoiceCtx *c = static_cast<ChoiceCtx *>(lv_mem_alloc(sizeof(ChoiceCtx)));
  if (!c) {
    dismissModal(ov);
    return;
  }
  *c = ChoiceCtx{cb, ud, ov, false};
  lv_obj_add_event_cb(ov, choiceDeleted, LV_EVENT_DELETE, c);
  lv_obj_t *box = dialogBox(ov, title);
  if (text) labelWrap(box, text, Theme::muted());
  lv_obj_t *btns = row(box, 10);
  dialogButton(btns, noText ? noText : "No", false, choiceNo, c);
  dialogButton(btns, yesText ? yesText : "Yes", true, choiceYes, c);
}

void closeModal() {
  if (!s_modalCount) return;
  Keyboard::hide();
  dismissModal(s_modals[s_modalCount - 1]);
}

void closeAllModals() {
  while (s_modalCount) closeModal();
}

bool modalOpen() { return s_modalCount > 0; }

lv_obj_t *sheet(const char *title, lv_coord_t height) {
  lv_obj_t *ov = overlay(true);
  lv_obj_t *box = lv_obj_create(ov);
  lv_obj_remove_style_all(box);
  lv_obj_add_style(box, Theme::sheet(), 0);
  lv_obj_set_size(box, 320, height);
  lv_obj_set_align(box, LV_ALIGN_TOP_MID);
  lv_obj_set_y(box, 480);
  lv_obj_set_style_pad_bottom(box, 30, 0);
  lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(box, 8, 0);
  lv_obj_add_style(box, Theme::scrollbar(), LV_PART_SCROLLBAR);
  if (title) {
    lv_obj_t *t = label(box, title, Theme::title());
    lv_obj_set_style_pad_bottom(t, 4, 0);
  }
  lv_anim_t a;
  lv_anim_init(&a);
  lv_anim_set_var(&a, box);
  lv_anim_set_values(&a, 480, 480 - height + 20);
  lv_anim_set_time(&a, 180);
  lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
  lv_anim_set_exec_cb(&a, [](void *o, int32_t v) { lv_obj_set_y(static_cast<lv_obj_t *>(o), (lv_coord_t)v); });
  lv_anim_start(&a);
  return box;
}

} // namespace Ui
