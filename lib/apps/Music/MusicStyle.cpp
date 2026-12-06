#include "MusicStyle.h"

#include "Theme.h"

namespace {

bool s_inited = false;
lv_style_t s_glass, s_glassSel, s_chip, s_title, s_sub, s_muted, s_iconText, s_iconAccent, s_iconInk;

struct TileCb {
  Ui::Cb cb;
  void *ud;
};

struct Hdr {
  lv_obj_t *title;
  lv_obj_t *sub;
  lv_obj_t *actions;
};

int iconSize(const lv_obj_t *btn) { return lv_obj_get_style_width(btn, 0) * 11 / 20; }

} // namespace

namespace MStyle {

void begin() {
  if (!s_inited) {
    lv_style_t *all[] = {&s_glass, &s_glassSel, &s_chip, &s_title, &s_sub, &s_muted, &s_iconText, &s_iconAccent,
                         &s_iconInk};
    for (lv_style_t *s : all) lv_style_init(s);
    s_inited = true;
  }
  const Palette &p = Theme::pal();
  lv_style_set_bg_color(&s_glass, p.tile);
  lv_style_set_bg_opa(&s_glass, 217); // ~85 %
  lv_style_set_border_color(&s_glass, p.accent);
  lv_style_set_border_opa(&s_glass, 89); // ~35 %
  lv_style_set_border_width(&s_glass, 1);
  lv_style_set_radius(&s_glass, 16);
  lv_style_set_pad_all(&s_glass, 12);
  lv_style_set_text_color(&s_glass, p.text);

  lv_style_set_bg_color(&s_glassSel, p.accent);
  lv_style_set_bg_opa(&s_glassSel, 64); // ~25 %
  lv_style_set_border_color(&s_glassSel, p.accent);
  lv_style_set_border_opa(&s_glassSel, LV_OPA_COVER);
  lv_style_set_shadow_color(&s_glassSel, p.accent);
  lv_style_set_shadow_width(&s_glassSel, p.dark ? 14 : 0);
  lv_style_set_shadow_opa(&s_glassSel, LV_OPA_40);

  lv_style_set_radius(&s_chip, LV_RADIUS_CIRCLE);
  lv_style_set_border_color(&s_chip, p.accent);
  lv_style_set_border_width(&s_chip, 1);
  lv_style_set_border_opa(&s_chip, LV_OPA_COVER);
  lv_style_set_bg_color(&s_chip, p.accent);
  lv_style_set_bg_opa(&s_chip, 26); // a hint of accent inside the pill
  lv_style_set_pad_hor(&s_chip, 9);
  lv_style_set_pad_ver(&s_chip, 3);
  lv_style_set_text_font(&s_chip, Theme::font12());
  lv_style_set_text_color(&s_chip, p.text);

  lv_style_set_text_color(&s_title, p.text);
  lv_style_set_text_font(&s_title, Theme::font20());
  lv_style_set_text_color(&s_sub, p.muted);
  lv_style_set_text_font(&s_sub, Theme::font14());
  lv_style_set_text_color(&s_muted, p.muted);
  lv_style_set_text_font(&s_muted, Theme::font12());

  lv_style_set_img_recolor(&s_iconText, p.text);
  lv_style_set_img_recolor_opa(&s_iconText, LV_OPA_COVER);
  lv_style_set_img_recolor(&s_iconAccent, p.accent);
  lv_style_set_img_recolor_opa(&s_iconAccent, LV_OPA_COVER);
  lv_style_set_img_recolor(&s_iconInk, p.ink);
  lv_style_set_img_recolor_opa(&s_iconInk, LV_OPA_COVER);
}

lv_style_t *glass() { return &s_glass; }
lv_style_t *glassSelected() { return &s_glassSel; }
lv_style_t *chipStyle() { return &s_chip; }
lv_style_t *title() { return &s_title; }
lv_style_t *sub() { return &s_sub; }
lv_style_t *muted() { return &s_muted; }
lv_style_t *iconText() { return &s_iconText; }
lv_style_t *iconAccent() { return &s_iconAccent; }

lv_obj_t *topGlow(lv_obj_t *parent) {
  const Palette &p = Theme::pal();
  lv_obj_t *g = lv_obj_create(parent);
  lv_obj_remove_style_all(g);
  lv_obj_add_flag(g, LV_OBJ_FLAG_FLOATING);
  lv_obj_clear_flag(g, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(g, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(g, lv_pct(100), 140);
  lv_obj_set_pos(g, 0, 0);
  if (p.dark) {
    lv_obj_set_style_bg_color(g, lv_color_mix(p.accent, p.bg, 46), 0);
    lv_obj_set_style_bg_grad_color(g, p.bg, 0);
    lv_obj_set_style_bg_grad_dir(g, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(g, LV_OPA_COVER, 0);
  } else {
    lv_obj_add_flag(g, LV_OBJ_FLAG_HIDDEN);
  }
  lv_obj_move_background(g);
  return g;
}

lv_obj_t *card(lv_obj_t *parent) {
  lv_obj_t *c = lv_obj_create(parent);
  lv_obj_remove_style_all(c);
  lv_obj_add_style(c, &s_glass, 0);
  lv_obj_set_size(c, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(c, LV_OBJ_FLAG_CLICKABLE);
  return c;
}

lv_obj_t *header(lv_obj_t *parent, const char *titleText, const char *subText, bool back, Ui::Cb onBack, void *ud) {
  lv_obj_t *h = Ui::plain(parent);
  lv_obj_set_size(h, lv_pct(100), 48);
  lv_obj_set_flex_flow(h, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(h, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_hor(h, 6, 0);
  lv_obj_set_style_pad_column(h, 4, 0);
  Hdr *x = static_cast<Hdr *>(lv_mem_alloc(sizeof(Hdr)));
  if (x) {
    lv_obj_set_user_data(h, x);
    lv_obj_add_event_cb(
        h, [](lv_event_t *e) { lv_mem_free(lv_obj_get_user_data(lv_event_get_target(e))); }, LV_EVENT_DELETE, nullptr);
  }
  if (back) iconButton(h, IconId::Back, 40, onBack, ud);
  else lv_obj_set_style_pad_left(h, 12, 0);
  lv_obj_t *col = Ui::plain(h);
  lv_obj_set_flex_grow(col, 1);
  lv_obj_set_height(col, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
  lv_obj_t *t = Ui::label(col, titleText ? titleText : "", &s_title);
  lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
  lv_obj_set_width(t, lv_pct(100));
  lv_obj_t *s = Ui::label(col, subText ? subText : "", &s_muted);
  lv_label_set_long_mode(s, LV_LABEL_LONG_DOT);
  lv_obj_set_width(s, lv_pct(100));
  if (!subText || !subText[0]) lv_obj_add_flag(s, LV_OBJ_FLAG_HIDDEN);
  lv_obj_t *act = Ui::plain(h);
  lv_obj_set_size(act, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(act, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(act, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(act, 2, 0);
  if (x) {
    x->title = t;
    x->sub = s;
    x->actions = act;
  }
  return h;
}

lv_obj_t *headerTitle(lv_obj_t *h) {
  Hdr *x = static_cast<Hdr *>(lv_obj_get_user_data(h));
  return x ? x->title : nullptr;
}

lv_obj_t *headerSub(lv_obj_t *h) {
  Hdr *x = static_cast<Hdr *>(lv_obj_get_user_data(h));
  return x ? x->sub : nullptr;
}

lv_obj_t *headerActions(lv_obj_t *h) {
  Hdr *x = static_cast<Hdr *>(lv_obj_get_user_data(h));
  return x ? x->actions : h;
}

lv_obj_t *iconButton(lv_obj_t *parent, IconId id, int size, Ui::Cb cb, void *ud) {
  lv_obj_t *b = Ui::vecButton(parent, id, cb, ud, (lv_coord_t)size);
  lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(b, 0, 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_20, LV_STATE_PRESSED);
  lv_obj_set_ext_click_area(b, 4);
  lv_obj_t *img = lv_obj_get_child(b, 0);
  if (img) lv_obj_add_style(img, &s_iconText, 0);
  return b;
}

void setIcon(lv_obj_t *btn, IconId id) {
  lv_obj_t *img = btn ? lv_obj_get_child(btn, 0) : nullptr;
  if (img) VectorIcons::setIcon(img, id, iconSize(btn));
}

lv_obj_t *playButton(lv_obj_t *parent, int size, Ui::Cb cb, void *ud) {
  const Palette &p = Theme::pal();
  lv_obj_t *b = Ui::vecButton(parent, IconId::Play, cb, ud, (lv_coord_t)size, true);
  lv_obj_set_style_bg_color(b, p.accent, 0);
  lv_obj_set_style_bg_grad_color(b, lv_color_mix(p.accent, lv_color_black(), 170), 0);
  lv_obj_set_style_bg_grad_dir(b, LV_GRAD_DIR_VER, 0);
  if (p.dark) {
    lv_obj_set_style_shadow_color(b, p.accent, 0);
    lv_obj_set_style_shadow_width(b, size / 3, 0);
    lv_obj_set_style_shadow_opa(b, LV_OPA_50, 0);
  }
  lv_obj_t *img = lv_obj_get_child(b, 0);
  if (img) {
    VectorIcons::setIcon(img, IconId::Play, size * 9 / 20);
    lv_obj_set_size(img, size * 9 / 20, size * 9 / 20);
    lv_obj_center(img);
    lv_obj_add_style(img, &s_iconInk, 0);
  }
  return b;
}

void setPlaying(lv_obj_t *btn, bool playing) {
  lv_obj_t *img = btn ? lv_obj_get_child(btn, 0) : nullptr;
  if (img) VectorIcons::setIcon(img, playing ? IconId::Pause : IconId::Play, lv_obj_get_style_width(btn, 0) * 9 / 20);
}

void setActive(lv_obj_t *btn, bool on) {
  lv_obj_t *img = btn ? lv_obj_get_child(btn, 0) : nullptr;
  if (!img) return;
  lv_obj_remove_style(img, &s_iconText, 0);
  lv_obj_remove_style(img, &s_iconAccent, 0);
  lv_obj_add_style(img, on ? &s_iconAccent : &s_iconText, 0);
}

lv_obj_t *slider(lv_obj_t *parent, int w) {
  const Palette &p = Theme::pal();
  lv_obj_t *s = lv_slider_create(parent);
  lv_obj_remove_style_all(s);
  lv_obj_set_size(s, w, 6);
  lv_obj_set_ext_click_area(s, 12);
  lv_obj_set_style_bg_color(s, p.divider, LV_PART_MAIN);
  lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_radius(s, 3, LV_PART_MAIN);
  lv_obj_set_style_bg_color(s, lv_color_mix(p.accent, p.bg, 170), LV_PART_INDICATOR);
  lv_obj_set_style_bg_grad_color(s, p.accent, LV_PART_INDICATOR);
  lv_obj_set_style_bg_grad_dir(s, LV_GRAD_DIR_HOR, LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_INDICATOR);
  lv_obj_set_style_radius(s, 3, LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(s, p.dark ? p.text : lv_color_white(), LV_PART_KNOB);
  lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_KNOB);
  lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_KNOB);
  lv_obj_set_style_pad_all(s, 5, LV_PART_KNOB); // 6 + 2 x 5 = 16 px
  lv_obj_set_style_border_color(s, p.accent, LV_PART_KNOB);
  lv_obj_set_style_border_width(s, p.dark ? 0 : 1, LV_PART_KNOB);
  if (p.dark) {
    lv_obj_set_style_shadow_color(s, p.accent, LV_PART_KNOB);
    lv_obj_set_style_shadow_width(s, 10, LV_PART_KNOB);
    lv_obj_set_style_shadow_opa(s, LV_OPA_60, LV_PART_KNOB);
  }
  return s;
}

lv_obj_t *chip(lv_obj_t *parent, const char *text) {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_add_style(l, &s_chip, 0);
  lv_label_set_text(l, text ? text : "");
  return l;
}

lv_obj_t *tile(lv_obj_t *parent, IconId icon, const char *titleText, const char *subText, Ui::Cb cb, void *ud) {
  const Palette &p = Theme::pal();
  lv_obj_t *t = lv_btn_create(parent);
  lv_obj_remove_style_all(t);
  lv_obj_add_style(t, &s_glass, 0);
  lv_obj_add_style(t, &s_glassSel, LV_STATE_PRESSED);
  lv_obj_set_style_pad_all(t, 10, 0);
  lv_obj_clear_flag(t, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(t, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(t, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(t, 8, 0);
  lv_obj_t *disc = Ui::plain(t);
  lv_obj_set_size(disc, 34, 34);
  lv_obj_set_style_radius(disc, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(disc, p.accent, 0);
  lv_obj_set_style_bg_opa(disc, 64, 0);
  lv_obj_t *ic = VectorIcons::create(disc, icon, 20, &s_iconAccent);
  lv_obj_center(ic);
  lv_obj_t *col = Ui::plain(t);
  lv_obj_set_flex_grow(col, 1);
  lv_obj_set_height(col, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
  lv_obj_t *tl = Ui::label(col, titleText ? titleText : "", nullptr);
  lv_obj_set_style_text_font(tl, Theme::font14(), 0);
  lv_obj_set_style_text_color(tl, p.text, 0);
  lv_label_set_long_mode(tl, LV_LABEL_LONG_DOT);
  lv_obj_set_width(tl, lv_pct(100));
  lv_obj_t *sl = Ui::label(col, subText ? subText : "", &s_muted);
  lv_label_set_long_mode(sl, LV_LABEL_LONG_DOT);
  lv_obj_set_width(sl, lv_pct(100));
  if (!subText || !subText[0]) lv_obj_add_flag(sl, LV_OBJ_FLAG_HIDDEN);
  TileCb *tc = static_cast<TileCb *>(lv_mem_alloc(sizeof(TileCb)));
  if (tc) {
    tc->cb = cb;
    tc->ud = ud;
    lv_obj_add_event_cb(
        t, [](lv_event_t *e) {
          TileCb *x = static_cast<TileCb *>(lv_event_get_user_data(e));
          if (x->cb) x->cb(x->ud);
        },
        LV_EVENT_CLICKED, tc);
    lv_obj_add_event_cb(
        t, [](lv_event_t *e) { lv_mem_free(lv_event_get_user_data(e)); }, LV_EVENT_DELETE, tc);
  }
  return t;
}

lv_obj_t *tileSub(lv_obj_t *t) {
  // children: disc, column(title, sub)
  lv_obj_t *col = t ? lv_obj_get_child(t, 1) : nullptr;
  return col ? lv_obj_get_child(col, 1) : nullptr;
}

lv_obj_t *cover(lv_obj_t *parent, int size) {
  const Palette &p = Theme::pal();
  lv_obj_t *c = Ui::plain(parent);
  lv_obj_set_size(c, size, size);
  lv_obj_set_style_radius(c, size >= 96 ? 16 : 10, 0);
  lv_obj_set_style_clip_corner(c, true, 0);
  lv_obj_set_style_bg_color(c, p.accent, 0);
  lv_obj_set_style_bg_grad_color(c, lv_color_mix(p.accent, p.bg, 110), 0);
  lv_obj_set_style_bg_grad_dir(c, LV_GRAD_DIR_VER, 0);
  lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
  lv_obj_t *note = VectorIcons::create(c, IconId::Music, size / 2, &s_iconInk);
  lv_obj_center(note);
  lv_obj_t *img = lv_img_create(c);
  lv_obj_add_flag(img, LV_OBJ_FLAG_HIDDEN);
  lv_obj_clear_flag(img, LV_OBJ_FLAG_CLICKABLE);
  return c;
}

void setCover(lv_obj_t *c, const lv_img_dsc_t *img) {
  if (!c) return;
  lv_obj_t *note = lv_obj_get_child(c, 0);
  lv_obj_t *im = lv_obj_get_child(c, 1);
  if (!note || !im) return;
  if (!img || !img->header.w) {
    lv_obj_add_flag(im, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(note, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  lv_img_set_src(im, img);
  lv_coord_t size = lv_obj_get_style_width(c, 0);
  lv_obj_set_size(im, img->header.w, img->header.h);
  lv_img_set_zoom(im, img->header.w == size ? LV_IMG_ZOOM_NONE : (uint16_t)(256 * size / img->header.w));
  lv_obj_center(im);
  lv_obj_clear_flag(im, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_flag(note, LV_OBJ_FLAG_HIDDEN);
}

lv_obj_t *divider(lv_obj_t *parent) {
  lv_obj_t *d = Ui::plain(parent);
  lv_obj_set_size(d, lv_pct(100), 1);
  lv_obj_set_style_bg_color(d, Theme::pal().divider, 0);
  lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
  return d;
}

} // namespace MStyle
