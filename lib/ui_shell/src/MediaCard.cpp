#include "MediaCard.h"

#include <new>
#include <string.h>

#include "MediaSession.h"
#include "Theme.h"
#include "VectorIcons.h"

namespace {

struct State {
  lv_obj_t *coverBox;
  lv_obj_t *img;
  lv_obj_t *note;
  lv_obj_t *title;
  lv_obj_t *sub;
  lv_obj_t *play;
  lv_obj_t *bar;
  lv_img_dsc_t dsc;
  uint32_t gen;
  bool progress;
  Ui::Cb onOpen;
  void *ud;
};

State *stateOf(lv_obj_t *card) { return static_cast<State *>(lv_obj_get_user_data(card)); }

void send(void *ud) { MediaSession::command(static_cast<MediaSession::Cmd>((intptr_t)ud)); }

void openTapped(lv_event_t *e) {
  State *st = static_cast<State *>(lv_event_get_user_data(e));
  if (st && st->onOpen) st->onOpen(st->ud);
}

void makeOpenable(lv_obj_t *o, State *st) {
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(o, openTapped, LV_EVENT_CLICKED, st);
}

lv_obj_t *ctrl(lv_obj_t *parent, const char *symbol, MediaSession::Cmd c, lv_coord_t size, bool accent) {
  lv_obj_t *b = Ui::iconButton(parent, symbol, send, (void *)(intptr_t)c, size);
  if (!accent) {
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(b, 0, 0);
  } else {
    Ui::styleAsAccent(b, true);
  }
  lv_obj_set_ext_click_area(b, 4);
  return b;
}

} // namespace

namespace MediaCard {

lv_obj_t *create(lv_obj_t *parent, const Opts &o) {
  State *st = new (std::nothrow) State();
  lv_obj_t *card = Ui::card(parent);
  lv_obj_clear_flag(card, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_width(card, lv_pct(100));
  lv_obj_set_height(card, LV_SIZE_CONTENT);
  lv_obj_set_style_pad_all(card, 10, 0);
  lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(card, 8, 0);
  if (!st) return card; // an empty card: update() does nothing
  lv_obj_set_user_data(card, st);
  lv_obj_add_event_cb(
      card, [](lv_event_t *e) { delete static_cast<State *>(lv_event_get_user_data(e)); }, LV_EVENT_DELETE, st);
  st->progress = o.progress;
  st->onOpen = o.onOpen;
  st->ud = o.ud;
  st->gen = 0;

  // cover: a kCover image scaled down to o.cover, or a note icon on an accent square
  lv_coord_t cs = o.cover;
  if (cs > MediaSession::kCover) cs = MediaSession::kCover;
  st->coverBox = Ui::plain(card);
  lv_obj_set_size(st->coverBox, cs, cs);
  lv_obj_set_style_radius(st->coverBox, 10, 0);
  lv_obj_set_style_clip_corner(st->coverBox, true, 0);
  lv_obj_add_style(st->coverBox, Theme::accent(), 0);
  st->note = VectorIcons::create(st->coverBox, IconId::Music, cs / 2, Theme::iconInk());
  lv_obj_center(st->note);
  memset(&st->dsc, 0, sizeof(st->dsc));
  st->dsc.header.cf = LV_IMG_CF_TRUE_COLOR;
  st->dsc.header.w = MediaSession::kCover;
  st->dsc.header.h = MediaSession::kCover;
  st->dsc.data_size = MediaSession::kCover * MediaSession::kCover * LV_COLOR_SIZE / 8;
  st->img = lv_img_create(st->coverBox);
  lv_obj_set_size(st->img, MediaSession::kCover, MediaSession::kCover);
  lv_obj_center(st->img);
  lv_img_set_zoom(st->img, (uint16_t)(256 * cs / MediaSession::kCover));
  lv_obj_add_flag(st->img, LV_OBJ_FLAG_HIDDEN);
  if (o.onOpen) makeOpenable(st->coverBox, st);

  // title and subtitle
  lv_obj_t *txt = Ui::plain(card);
  lv_obj_set_flex_grow(txt, 1);
  lv_obj_set_height(txt, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(txt, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(txt, 2, 0);
  st->title = Ui::label(txt, "", Theme::text());
  lv_obj_set_style_text_font(st->title, Theme::font16(), 0);
  lv_label_set_long_mode(st->title, LV_LABEL_LONG_DOT);
  lv_obj_set_width(st->title, lv_pct(100));
  st->sub = Ui::label(txt, "", Theme::muted());
  lv_label_set_long_mode(st->sub, LV_LABEL_LONG_DOT);
  lv_obj_set_width(st->sub, lv_pct(100));
  if (o.onOpen) makeOpenable(txt, st);

  // controls
  lv_obj_t *btns = Ui::plain(card);
  lv_obj_set_size(btns, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(btns, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(btns, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(btns, 2, 0);
  ctrl(btns, LV_SYMBOL_PREV, MediaSession::Cmd::Prev, 30, false);
  st->play = ctrl(btns, LV_SYMBOL_PLAY, MediaSession::Cmd::PlayPause, 38, true);
  ctrl(btns, LV_SYMBOL_NEXT, MediaSession::Cmd::Next, 30, false);

  // progress line along the bottom edge (files only)
  st->bar = Ui::progressBar(card, lv_pct(100), 3);
  lv_obj_add_flag(st->bar, LV_OBJ_FLAG_FLOATING);
  lv_obj_align(st->bar, LV_ALIGN_BOTTOM_MID, 0, 8);
  lv_bar_set_range(st->bar, 0, 1000);
  lv_obj_add_flag(st->bar, LV_OBJ_FLAG_HIDDEN);

  update(card);
  return card;
}

void update(lv_obj_t *card) {
  State *st = card ? stateOf(card) : nullptr;
  if (!st) return;
  MediaSession::Info i = MediaSession::info();
  if (st->gen != MediaSession::generation()) {
    st->gen = MediaSession::generation();
    lv_label_set_text(st->title, i.title);
    lv_label_set_text(st->sub, i.sub);
    Ui::setButtonText(st->play, i.playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
    const uint16_t *cv = MediaSession::cover();
    if (cv) {
      st->dsc.data = reinterpret_cast<const uint8_t *>(cv);
      lv_img_cache_invalidate_src(&st->dsc);
      lv_img_set_src(st->img, &st->dsc);
      lv_obj_invalidate(st->img);
      lv_obj_clear_flag(st->img, LV_OBJ_FLAG_HIDDEN);
      lv_obj_add_flag(st->note, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(st->img, LV_OBJ_FLAG_HIDDEN);
      lv_obj_clear_flag(st->note, LV_OBJ_FLAG_HIDDEN);
    }
  }
  bool bar = st->progress && i.source == MediaSession::Source::File && i.durMs > 0;
  if (bar) {
    uint32_t pos = i.posMs < i.durMs ? i.posMs : i.durMs;
    lv_bar_set_value(st->bar, (int32_t)((uint64_t)pos * 1000 / i.durMs), LV_ANIM_OFF);
    lv_obj_clear_flag(st->bar, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(st->bar, LV_OBJ_FLAG_HIDDEN);
  }
}

bool hasMedia() { return MediaSession::info().source != MediaSession::Source::None; }

} // namespace MediaCard
