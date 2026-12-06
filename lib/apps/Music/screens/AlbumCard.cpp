// Album card for the grids (Albums, Artist page): a square cover at Grid
// size with the album title and artist under it.
#include "Music/MusicStyle.h"
#include "MusicScreen.h"
#include "Theme.h"

namespace MusicUi {

lv_obj_t *albumCard(lv_obj_t *parent, int repId, int w, lv_event_cb_t onTap, void *ud) {
  const MusicLib::Track *t = MusicLib::track(repId);
  lv_obj_t *c = Ui::plain(parent);
  lv_obj_set_size(c, w, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(c, 4, 0);
  lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_style(c, Theme::btnPressed(), LV_STATE_PRESSED);
  lv_obj_set_style_radius(c, 12, 0);
  lv_obj_add_event_cb(c, onTap, LV_EVENT_CLICKED, ud);
  lv_obj_t *cv = MStyle::cover(c, w); // child 0
  lv_obj_clear_flag(cv, LV_OBJ_FLAG_CLICKABLE);
  if (t) MusicWorker::show(cv, repId, ArtSize::Grid);
  lv_obj_t *tl = Ui::label(c, t ? MusicLib::albumOf(*t) : "", nullptr);
  lv_label_set_long_mode(tl, LV_LABEL_LONG_DOT);
  lv_obj_set_width(tl, lv_pct(100));
  lv_obj_t *ar = Ui::label(c, t ? MusicLib::artistOf(*t) : "", MStyle::muted());
  lv_label_set_long_mode(ar, LV_LABEL_LONG_DOT);
  lv_obj_set_width(ar, lv_pct(100));
  return c;
}

lv_obj_t *albumCardCover(lv_obj_t *card) { return lv_obj_get_child(card, 0); }

} // namespace MusicUi
