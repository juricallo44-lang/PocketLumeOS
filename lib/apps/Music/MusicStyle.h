// MusicStyle (MStyle) — the Music app's glass look, built from the system
// theme (Theme::pal()): glass cards with an accent edge, accent glow on dark
// themes, the round gradient play button, themed sliders, chips, tiles and
// cover placeholders. MStyle::begin() rebuilds every style after a theme
// change; widgets made from these styles follow it. UI task only.
#pragma once
#include <lvgl.h>

#include "VectorIcons.h"
#include "Widgets.h"

namespace MStyle {

void begin(); // (re)build all styles from Theme::pal()

lv_style_t *glass();         // tile colour ~85 %, accent border ~35 %, radius 16, padding 12
lv_style_t *glassSelected(); // accent fill ~25 %, accent border, accent glow on dark themes
lv_style_t *chipStyle();     // pill, accent border, 12 px text
lv_style_t *title();         // 20 px text
lv_style_t *sub();           // 14 px muted
lv_style_t *muted();         // 12 px muted
lv_style_t *iconText();
lv_style_t *iconAccent();

lv_obj_t *topGlow(lv_obj_t *parent);            // faint accent fade at the top (dark themes; nothing on light)
lv_obj_t *card(lv_obj_t *parent);               // glass card, full width, LV_SIZE_CONTENT height
lv_obj_t *header(lv_obj_t *parent, const char *title, const char *sub, bool back, Ui::Cb onBack, void *ud);
lv_obj_t *headerTitle(lv_obj_t *header);        // the title label, for live updates
lv_obj_t *headerSub(lv_obj_t *header);          // the subtitle label (empty when none)
lv_obj_t *headerActions(lv_obj_t *header);      // right-aligned flex row for icon buttons
lv_obj_t *iconButton(lv_obj_t *parent, IconId id, int size, Ui::Cb cb, void *ud);
void setIcon(lv_obj_t *iconButton, IconId id);  // change an iconButton's icon
lv_obj_t *playButton(lv_obj_t *parent, int size, Ui::Cb cb, void *ud); // gradient circle + glow (dark themes)
void setPlaying(lv_obj_t *playButton, bool playing);
void setActive(lv_obj_t *iconButton, bool on);  // accent tint for shuffle/repeat/heart
lv_obj_t *slider(lv_obj_t *parent, int w);      // themed track/indicator/knob
lv_obj_t *chip(lv_obj_t *parent, const char *text);
lv_obj_t *tile(lv_obj_t *parent, IconId icon, const char *title, const char *sub, Ui::Cb cb, void *ud);
lv_obj_t *tileSub(lv_obj_t *tile);              // a tile's subtitle label, for live counts
lv_obj_t *cover(lv_obj_t *parent, int size);    // rounded image with a note-icon placeholder
void setCover(lv_obj_t *cover, const lv_img_dsc_t *img); // nullptr = placeholder
lv_obj_t *divider(lv_obj_t *parent);

} // namespace MStyle
