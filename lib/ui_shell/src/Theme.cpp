#include "Theme.h"

namespace {
lv_color_t hex(uint32_t c) { return lv_color_hex(c); }

Palette makePalettes(int i) {
  Palette p = {};
  switch (i) {
  case 1: // Ember — orange-on-charcoal (the reference palette)
    p.name = "Ember";
    p.bg = hex(0x181818);
    p.tile = hex(0x2C2B2C);
    p.tileBorder = hex(0x373635);
    p.accent = hex(0xFB7040);
    p.text = hex(0xF1ECE3);
    p.muted = hex(0x858081);
    p.divider = hex(0x373635);
    p.pressed = hex(0x454345);
    p.accentPressed = hex(0xD95D34);
    p.ink = hex(0x181818);
    p.success = hex(0x5BC88A);
    p.warning = hex(0xF2C14E);
    p.error = hex(0xF0605A);
    p.hasBorder = false;
    p.dark = true;
    break;
  case 2: // Light
    p.name = "Light";
    p.bg = hex(0xF2F3F7);
    p.tile = hex(0xFFFFFF);
    p.tileBorder = hex(0xD9DCE3);
    p.accent = hex(0xFF6B1A);
    p.text = hex(0x12141A);
    p.muted = hex(0x5B6170);
    p.divider = hex(0xD9DCE3);
    p.pressed = hex(0xE4E6EC);
    p.accentPressed = hex(0xE05A10);
    p.ink = hex(0x12141A);
    p.success = hex(0x1E9E5A);
    p.warning = hex(0xB7791F);
    p.error = hex(0xD93A33);
    p.hasBorder = true;
    p.dark = false;
    break;
  case 3: // Neon — violet on near-black (the music redesign's look)
    p.name = "Neon";
    p.bg = hex(0x0B0814);
    p.tile = hex(0x1A1430);
    p.tileBorder = hex(0x3B2A66);
    p.accent = hex(0xA855F7);
    p.text = hex(0xFFFFFF);
    p.muted = hex(0xB9A8E0);
    p.divider = hex(0x2A2245);
    p.pressed = hex(0x2A2048);
    p.accentPressed = hex(0x8B3FD9);
    p.ink = hex(0xFFFFFF);
    p.success = hex(0x5BC88A);
    p.warning = hex(0xF2C14E);
    p.error = hex(0xF0605A);
    p.hasBorder = true;
    p.dark = true;
    break;
  default: // Obsidian
    p.name = "Obsidian";
    p.bg = hex(0x0D0E12);
    p.tile = hex(0x1B1E26);
    p.tileBorder = hex(0x2A2F3D);
    p.accent = hex(0xFF6B1A);
    p.text = hex(0xF5F7FA);
    p.muted = hex(0x8A90A2);
    p.divider = hex(0x2A2F3D);
    p.pressed = hex(0x252935);
    p.accentPressed = hex(0xE05A10);
    p.ink = hex(0x0D0E12);
    p.success = hex(0x4CC38A);
    p.warning = hex(0xF2C14E);
    p.error = hex(0xF0605A);
    p.hasBorder = true;
    p.dark = true;
    break;
  }
  return p;
}

uint8_t s_idx = 0;
Palette s_pal;
bool s_inited = false;

lv_style_t s_screen, s_tile, s_tilePressed, s_accent, s_accentPressed, s_card, s_text, s_muted, s_title, s_big, s_huge,
    s_small, s_accentText, s_divider, s_btn, s_btnPressed, s_input, s_inputFocused, s_transparent, s_iconText, s_iconInk,
    s_iconAccent, s_iconMuted, s_knob, s_indicator, s_scrollbar, s_overlay, s_sheet, s_success, s_warning, s_error,
    s_bubbleOwn, s_bubblePeer;

lv_style_transition_dsc_t s_pressTrans;
const lv_style_prop_t kPressProps[] = {LV_STYLE_TRANSFORM_WIDTH, LV_STYLE_TRANSFORM_HEIGHT, LV_STYLE_BG_COLOR,
                                       LV_STYLE_PROP_INV};

void initStyles() {
  lv_style_t *all[] = {&s_screen, &s_tile, &s_tilePressed, &s_accent, &s_accentPressed, &s_card, &s_text, &s_muted,
                       &s_title, &s_big, &s_huge, &s_small, &s_accentText, &s_divider, &s_btn, &s_btnPressed, &s_input,
                       &s_inputFocused, &s_transparent, &s_iconText, &s_iconInk, &s_iconAccent, &s_iconMuted, &s_knob,
                       &s_indicator, &s_scrollbar, &s_overlay, &s_sheet, &s_success, &s_warning, &s_error, &s_bubbleOwn,
                       &s_bubblePeer};
  for (lv_style_t *s : all) lv_style_init(s);
  lv_style_transition_dsc_init(&s_pressTrans, kPressProps, lv_anim_path_ease_out, 80, 0, nullptr);
}

void fill() {
  const Palette &p = s_pal;
  // screen
  lv_style_set_bg_color(&s_screen, p.bg);
  lv_style_set_bg_opa(&s_screen, LV_OPA_COVER);
  lv_style_set_text_color(&s_screen, p.text);
  lv_style_set_text_font(&s_screen, &lv_font_montserrat_14);
  lv_style_set_border_width(&s_screen, 0);
  lv_style_set_radius(&s_screen, 0);
  lv_style_set_pad_all(&s_screen, 0);
  // tile
  lv_style_set_bg_color(&s_tile, p.tile);
  lv_style_set_bg_opa(&s_tile, LV_OPA_COVER);
  lv_style_set_radius(&s_tile, 18);
  lv_style_set_border_color(&s_tile, p.tileBorder);
  lv_style_set_border_width(&s_tile, p.hasBorder ? 1 : 0);
  lv_style_set_text_color(&s_tile, p.text);
  lv_style_set_img_recolor(&s_tile, p.text);
  lv_style_set_img_recolor_opa(&s_tile, LV_OPA_COVER);
  lv_style_set_shadow_width(&s_tile, 0);
  lv_style_set_transition(&s_tile, &s_pressTrans);
  lv_style_set_bg_color(&s_tilePressed, p.pressed);
  lv_style_set_transform_width(&s_tilePressed, -2);
  lv_style_set_transform_height(&s_tilePressed, -2);
  // accent
  lv_style_set_bg_color(&s_accent, p.accent);
  lv_style_set_bg_opa(&s_accent, LV_OPA_COVER);
  lv_style_set_border_width(&s_accent, 0);
  lv_style_set_text_color(&s_accent, p.ink);
  lv_style_set_img_recolor(&s_accent, p.ink);
  lv_style_set_img_recolor_opa(&s_accent, LV_OPA_COVER);
  lv_style_set_bg_color(&s_accentPressed, p.accentPressed);
  // card
  lv_style_set_bg_color(&s_card, p.tile);
  lv_style_set_bg_opa(&s_card, LV_OPA_COVER);
  lv_style_set_radius(&s_card, 14);
  lv_style_set_border_color(&s_card, p.tileBorder);
  lv_style_set_border_width(&s_card, p.hasBorder ? 1 : 0);
  lv_style_set_pad_all(&s_card, 12);
  lv_style_set_text_color(&s_card, p.text);
  // text styles
  lv_style_set_text_color(&s_text, p.text);
  lv_style_set_text_color(&s_muted, p.muted);
  lv_style_set_text_color(&s_title, p.text);
  lv_style_set_text_font(&s_title, &lv_font_montserrat_20);
  lv_style_set_text_color(&s_big, p.text);
  lv_style_set_text_font(&s_big, &lv_font_montserrat_28);
  lv_style_set_text_color(&s_huge, p.text);
  lv_style_set_text_font(&s_huge, &lv_font_montserrat_48);
  lv_style_set_text_color(&s_small, p.muted);
  lv_style_set_text_font(&s_small, &lv_font_montserrat_12);
  lv_style_set_text_color(&s_accentText, p.accent);
  lv_style_set_text_color(&s_success, p.success);
  lv_style_set_text_color(&s_warning, p.warning);
  lv_style_set_text_color(&s_error, p.error);
  // divider
  lv_style_set_bg_color(&s_divider, p.divider);
  lv_style_set_bg_opa(&s_divider, LV_OPA_COVER);
  lv_style_set_line_color(&s_divider, p.divider);
  lv_style_set_border_color(&s_divider, p.divider);
  // buttons
  lv_style_set_bg_color(&s_btn, p.tile);
  lv_style_set_bg_opa(&s_btn, LV_OPA_COVER);
  lv_style_set_radius(&s_btn, 12);
  lv_style_set_border_color(&s_btn, p.tileBorder);
  lv_style_set_border_width(&s_btn, p.hasBorder ? 1 : 0);
  lv_style_set_text_color(&s_btn, p.text);
  lv_style_set_img_recolor(&s_btn, p.text);
  lv_style_set_img_recolor_opa(&s_btn, LV_OPA_COVER);
  lv_style_set_shadow_width(&s_btn, 0);
  lv_style_set_pad_hor(&s_btn, 12);
  lv_style_set_pad_ver(&s_btn, 8);
  lv_style_set_transition(&s_btn, &s_pressTrans);
  lv_style_set_bg_color(&s_btnPressed, p.pressed);
  // input
  lv_style_set_bg_color(&s_input, p.tile);
  lv_style_set_bg_opa(&s_input, LV_OPA_COVER);
  lv_style_set_border_color(&s_input, p.divider);
  lv_style_set_border_width(&s_input, 1);
  lv_style_set_radius(&s_input, 10);
  lv_style_set_text_color(&s_input, p.text);
  lv_style_set_pad_all(&s_input, 8);
  lv_style_set_border_color(&s_inputFocused, p.accent);
  lv_style_set_border_width(&s_inputFocused, 2);
  // transparent containers
  lv_style_set_bg_opa(&s_transparent, LV_OPA_TRANSP);
  lv_style_set_border_width(&s_transparent, 0);
  lv_style_set_pad_all(&s_transparent, 0);
  lv_style_set_radius(&s_transparent, 0);
  lv_style_set_shadow_width(&s_transparent, 0);
  // icons
  lv_style_set_img_recolor(&s_iconText, p.text);
  lv_style_set_img_recolor_opa(&s_iconText, LV_OPA_COVER);
  lv_style_set_img_recolor(&s_iconInk, p.ink);
  lv_style_set_img_recolor_opa(&s_iconInk, LV_OPA_COVER);
  lv_style_set_img_recolor(&s_iconAccent, p.accent);
  lv_style_set_img_recolor_opa(&s_iconAccent, LV_OPA_COVER);
  lv_style_set_img_recolor(&s_iconMuted, p.muted);
  lv_style_set_img_recolor_opa(&s_iconMuted, LV_OPA_COVER);
  // slider/switch parts
  lv_style_set_bg_color(&s_knob, p.dark ? p.text : hex(0xFFFFFF));
  lv_style_set_bg_opa(&s_knob, LV_OPA_COVER);
  lv_style_set_radius(&s_knob, LV_RADIUS_CIRCLE);
  lv_style_set_shadow_width(&s_knob, 0);
  lv_style_set_bg_color(&s_indicator, p.accent);
  lv_style_set_bg_opa(&s_indicator, LV_OPA_COVER);
  lv_style_set_bg_color(&s_scrollbar, p.muted);
  lv_style_set_bg_opa(&s_scrollbar, LV_OPA_50);
  lv_style_set_width(&s_scrollbar, 3);
  lv_style_set_radius(&s_scrollbar, 2);
  // overlays
  lv_style_set_bg_color(&s_overlay, hex(0x000000));
  lv_style_set_bg_opa(&s_overlay, LV_OPA_50);
  lv_style_set_border_width(&s_overlay, 0);
  lv_style_set_radius(&s_overlay, 0);
  lv_style_set_pad_all(&s_overlay, 0);
  lv_style_set_bg_color(&s_sheet, p.dark ? lv_color_mix(p.tile, p.bg, 200) : p.tile);
  lv_style_set_bg_opa(&s_sheet, LV_OPA_COVER);
  lv_style_set_radius(&s_sheet, 20);
  lv_style_set_border_color(&s_sheet, p.tileBorder);
  lv_style_set_border_width(&s_sheet, 1);
  lv_style_set_pad_all(&s_sheet, 14);
  lv_style_set_text_color(&s_sheet, p.text);
  // chat bubbles
  lv_style_set_bg_color(&s_bubbleOwn, p.accent);
  lv_style_set_bg_opa(&s_bubbleOwn, LV_OPA_COVER);
  lv_style_set_text_color(&s_bubbleOwn, p.ink);
  lv_style_set_radius(&s_bubbleOwn, 14);
  lv_style_set_pad_all(&s_bubbleOwn, 8);
  lv_style_set_bg_color(&s_bubblePeer, p.tile);
  lv_style_set_bg_opa(&s_bubblePeer, LV_OPA_COVER);
  lv_style_set_text_color(&s_bubblePeer, p.text);
  lv_style_set_radius(&s_bubblePeer, 14);
  lv_style_set_pad_all(&s_bubblePeer, 8);
}
} // namespace

namespace Theme {

void begin(uint8_t idx) {
  if (!s_inited) {
    initStyles();
    s_inited = true;
  }
  s_idx = idx < kCount ? idx : 0;
  s_pal = makePalettes(s_idx);
  fill();
}

void apply(uint8_t idx) {
  begin(idx);
  lv_obj_report_style_change(nullptr);
  lv_obj_invalidate(lv_scr_act());
  lv_obj_invalidate(lv_layer_top());
  lv_obj_invalidate(lv_layer_sys());
}

uint8_t current() { return s_idx; }
const Palette &pal() { return s_pal; }
const char *name(int idx) { return makePalettes(idx).name; }

lv_color_t avatarColor(uint8_t idx) {
  static const uint32_t k[] = {0xFF6B1A, 0x4C8DF6, 0x4CC38A, 0xB46BF2, 0xF2C14E, 0xF0605A, 0x37B8C8, 0x8A90A2};
  return hex(k[(idx ? idx - 1 : 0) % 8]);
}

const lv_font_t *font12() { return &lv_font_montserrat_12; }
const lv_font_t *font14() { return &lv_font_montserrat_14; }
const lv_font_t *font16() { return &lv_font_montserrat_16; }
const lv_font_t *font20() { return &lv_font_montserrat_20; }
const lv_font_t *font28() { return &lv_font_montserrat_28; }
const lv_font_t *font48() { return &lv_font_montserrat_48; }

lv_style_t *screen() { return &s_screen; }
lv_style_t *tile() { return &s_tile; }
lv_style_t *tilePressed() { return &s_tilePressed; }
lv_style_t *accent() { return &s_accent; }
lv_style_t *accentPressed() { return &s_accentPressed; }
lv_style_t *card() { return &s_card; }
lv_style_t *text() { return &s_text; }
lv_style_t *muted() { return &s_muted; }
lv_style_t *title() { return &s_title; }
lv_style_t *big() { return &s_big; }
lv_style_t *huge() { return &s_huge; }
lv_style_t *small() { return &s_small; }
lv_style_t *accentText() { return &s_accentText; }
lv_style_t *divider() { return &s_divider; }
lv_style_t *btn() { return &s_btn; }
lv_style_t *btnPressed() { return &s_btnPressed; }
lv_style_t *input() { return &s_input; }
lv_style_t *inputFocused() { return &s_inputFocused; }
lv_style_t *transparent() { return &s_transparent; }
lv_style_t *iconText() { return &s_iconText; }
lv_style_t *iconInk() { return &s_iconInk; }
lv_style_t *iconAccent() { return &s_iconAccent; }
lv_style_t *iconMuted() { return &s_iconMuted; }
lv_style_t *knob() { return &s_knob; }
lv_style_t *indicator() { return &s_indicator; }
lv_style_t *scrollbar() { return &s_scrollbar; }
lv_style_t *overlay() { return &s_overlay; }
lv_style_t *sheet() { return &s_sheet; }
lv_style_t *success() { return &s_success; }
lv_style_t *warning() { return &s_warning; }
lv_style_t *error() { return &s_error; }
lv_style_t *bubbleOwn() { return &s_bubbleOwn; }
lv_style_t *bubblePeer() { return &s_bubblePeer; }

} // namespace Theme
