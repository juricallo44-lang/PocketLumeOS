// Theme — four runtime-switchable palettes. Every widget uses the shared
// lv_style_t objects below; switching mutates them in place and calls
// lv_obj_report_style_change(NULL), so nothing is rebuilt. Vector icons are
// A8 masks recoloured by the icon styles, so they follow the theme too.
#pragma once
#include <lvgl.h>
#include <stdint.h>

struct Palette {
  const char *name;
  lv_color_t bg;
  lv_color_t tile;
  lv_color_t tileBorder;
  lv_color_t accent;
  lv_color_t text;
  lv_color_t muted;
  lv_color_t divider;
  lv_color_t pressed;
  lv_color_t accentPressed;
  lv_color_t ink;      // text/icons on accent
  lv_color_t success;
  lv_color_t warning;
  lv_color_t error;
  bool hasBorder;
  bool dark;
};

namespace Theme {
constexpr int kCount = 4; // 0 Obsidian, 1 Ember, 2 Light, 3 Neon
void begin(uint8_t idx);
void apply(uint8_t idx);       // live switch + persist is the caller's job
uint8_t current();
const Palette &pal();
const char *name(int idx);
lv_color_t avatarColor(uint8_t idx); // 1..8 contact palette

// fonts
const lv_font_t *font12();
const lv_font_t *font14();
const lv_font_t *font16();
const lv_font_t *font20();
const lv_font_t *font28();
const lv_font_t *font48();

// shared styles
lv_style_t *screen();      // background + default text
lv_style_t *tile();        // launcher tile / cards / list slabs
lv_style_t *tilePressed();
lv_style_t *accent();      // accent background, ink text
lv_style_t *accentPressed();
lv_style_t *card();        // tile + padding + radius 14
lv_style_t *text();
lv_style_t *muted();
lv_style_t *title();       // 20 px
lv_style_t *big();         // 28 px
lv_style_t *huge();        // 48 px
lv_style_t *small();       // 12 px muted
lv_style_t *accentText();
lv_style_t *divider();
lv_style_t *btn();
lv_style_t *btnPressed();
lv_style_t *input();       // textarea
lv_style_t *inputFocused();
lv_style_t *transparent(); // no bg, no border, no padding
lv_style_t *iconText();    // img recolor = text
lv_style_t *iconInk();     // img recolor = ink
lv_style_t *iconAccent();  // img recolor = accent
lv_style_t *iconMuted();
lv_style_t *knob();
lv_style_t *indicator();   // slider/bar/switch checked part = accent
lv_style_t *scrollbar();
lv_style_t *overlay();     // translucent dim behind sheets
lv_style_t *sheet();       // bottom sheets / dialogs
lv_style_t *success();     // text colour
lv_style_t *warning();
lv_style_t *error();
lv_style_t *bubbleOwn();   // chat bubbles
lv_style_t *bubblePeer();
} // namespace Theme
