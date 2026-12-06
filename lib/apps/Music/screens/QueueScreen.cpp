// Up Next: the playing track (highlighted) and what follows; tap a row to
// play it, move it up or down, or remove it; the menu clears what is still
// to come or saves the queue as a playlist. Rows are relabelled in place when
// the queue changes, so the list keeps its scroll position.
#include <new>
#include <stdio.h>

#include "Music/MusicPlayer.h"
#include "Music/MusicStyle.h"
#include "MusicScreen.h"
#include "Theme.h"
#include "Toast.h"
#include "VectorIcons.h"

namespace {

constexpr int kRows = 100; // the first 100 entries from the current one

class QueueScreen : public MusicScreen {
public:
  void build(lv_obj_t *parent, const ScreenArgs &, MusicNav &nav) override {
    nav_ = &nav;
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    MStyle::topGlow(parent);
    head_ = MStyle::header(parent, "Up Next", nullptr, true, [](void *ud) { static_cast<MusicNav *>(ud)->back(); }, &nav);
    MStyle::iconButton(MStyle::headerActions(head_), IconId::More, 40,
                       [](void *ud) { static_cast<QueueScreen *>(ud)->menu(); }, this);
    body_ = MusicUi::body(parent);
    empty_ = Ui::emptyState(body_, IconId::Queue, "Nothing queued. Play a song or an album, or use Add to queue.");
    list_ = Ui::plain(body_);
    lv_obj_set_size(list_, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(list_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list_, 4, 0);
    refresh();
  }

  void tick(uint32_t) override {
    if (MusicPlayer::changes() != changes_) refresh();
  }

  void onArt(int trackId, ArtSize s) override {
    if (s != ArtSize::Row) return;
    for (int i = 0; i < nRows_; ++i)
      if (ids_[i] == trackId) MusicWorker::show(lv_obj_get_child(rows_[i], 0), trackId, s);
  }

  void onLibraryChanged() override { refresh(); }

private:
  void refresh() {
    changes_ = MusicPlayer::changes();
    const oslogic::PlayQueue &q = MusicPlayer::queue();
    base_ = q.pos() < 0 ? 0 : q.pos();
    int want = q.count() - base_;
    if (want > kRows) want = kRows;
    if (want < 0) want = 0;
    while (nRows_ > want) lv_obj_del(rows_[--nRows_]);
    while (nRows_ < want) {
      rows_[nRows_] = makeRow(nRows_);
      ++nRows_;
    }
    for (int i = 0; i < nRows_; ++i) label(i, q.at(base_ + i));
    char s[40];
    int upcoming = q.count() - base_ - 1;
    if (q.count() == 0) s[0] = 0;
    else snprintf(s, sizeof(s), "%d up next%s", upcoming > 0 ? upcoming : 0, MusicPlayer::shuffle() ? "  \xE2\x80\xA2  shuffle" : "");
    lv_label_set_text(MStyle::headerSub(head_), s);
    if (q.count()) lv_obj_add_flag(empty_, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_clear_flag(empty_, LV_OBJ_FLAG_HIDDEN);
  }

  lv_obj_t *makeRow(int i) {
    lv_obj_t *r = lv_obj_create(list_);
    lv_obj_remove_style_all(r);
    lv_obj_add_style(r, Theme::btnPressed(), LV_STATE_PRESSED);
    lv_obj_set_size(r, lv_pct(100), 56);
    lv_obj_set_style_radius(r, 12, 0);
    lv_obj_set_style_pad_hor(r, 6, 0);
    lv_obj_set_style_pad_column(r, 6, 0);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(r, (void *)(intptr_t)i);
    lv_obj_add_event_cb(r, [](lv_event_t *e) { self(e)->act(posOf(e), 0); }, LV_EVENT_CLICKED, this);
    MStyle::cover(r, 44); // child 0
    lv_obj_t *col = Ui::plain(r); // child 1
    lv_obj_set_width(col, 10);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 2, 0);
    lv_obj_t *tl = Ui::label(col, "", nullptr);
    lv_label_set_long_mode(tl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(tl, lv_pct(100));
    lv_obj_t *al = Ui::label(col, "", MStyle::sub());
    lv_label_set_long_mode(al, LV_LABEL_LONG_DOT);
    lv_obj_set_width(al, lv_pct(100));
    button(r, LV_SYMBOL_UP, i, 1);
    button(r, LV_SYMBOL_DOWN, i, 2);
    button(r, LV_SYMBOL_CLOSE, i, 3);
    return r;
  }

  void button(lv_obj_t *row, const char *sym, int i, int action) {
    lv_obj_t *b = Ui::label(row, sym, MStyle::sub());
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(b, 8);
    lv_obj_set_user_data(b, (void *)(intptr_t)(i * 4 + action));
    lv_obj_add_event_cb(
        b,
        [](lv_event_t *e) {
          int v = posOf(e);
          self(e)->act(v / 4, v % 4);
        },
        LV_EVENT_CLICKED, this);
  }

  void label(int i, int id) {
    ids_[i] = id;
    lv_obj_t *r = rows_[i];
    const MusicLib::Track *t = MusicLib::track(id);
    lv_obj_t *col = lv_obj_get_child(r, 1);
    lv_label_set_text(lv_obj_get_child(col, 0), t ? t->title : "");
    lv_label_set_text(lv_obj_get_child(col, 1), t ? MusicLib::artistOf(*t) : "");
    MusicWorker::show(lv_obj_get_child(r, 0), t ? id : -1, ArtSize::Row);
    bool cur = i == 0;
    lv_obj_remove_style(r, MStyle::glassSelected(), 0);
    if (cur) lv_obj_add_style(r, MStyle::glassSelected(), 0);
    lv_obj_set_style_pad_hor(r, 6, 0);
    lv_obj_set_style_radius(r, 12, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(col, 0), cur ? Theme::pal().accent : Theme::pal().text, 0);
    // the playing row cannot move up past itself or be removed from here
    for (int k = 2; k <= 4; ++k) {
      lv_obj_t *b = lv_obj_get_child(r, k);
      bool hide = cur || (k == 2 && i == 1);
      if (hide) lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
      else lv_obj_clear_flag(b, LV_OBJ_FLAG_HIDDEN);
    }
  }

  void act(int i, int action) {
    if (i < 0 || i >= nRows_) return;
    int qp = base_ + i;
    int n = MusicPlayer::queue().count();
    switch (action) {
    case 0:
      if (i) MusicPlayer::jump(qp);
      break;
    case 1:
      if (i > 1) MusicPlayer::queueMove(qp, qp - 1);
      break;
    case 2:
      if (qp + 1 < n) MusicPlayer::queueMove(qp, qp + 1);
      break;
    case 3: MusicPlayer::queueRemove(qp); break;
    }
    refresh();
  }

  void menu() {
    static const char *const items[] = {"Clear upcoming", "Save as playlist"};
    Ui::actionSheet("Up Next", items, 2,
                    [](void *ud, int k) {
                      auto *s = static_cast<QueueScreen *>(ud);
                      if (k == 0) {
                        MusicPlayer::queueClearUpcoming();
                        s->refresh();
                        return;
                      }
                      Ui::prompt("Save as playlist", "Up Next", "Save",
                                 [](void *, const char *name) {
                                   int p = MusicLib::playlistCreate(name);
                                   if (p < 0) {
                                     Toast::show(ToastKind::Error, name[0] ? "Too many playlists" : "Enter a name");
                                     return;
                                   }
                                   const oslogic::PlayQueue &q = MusicPlayer::queue();
                                   int added = 0;
                                   for (int i = 0; i < q.count(); ++i)
                                     if (MusicLib::playlistAdd(p, q.at(i))) ++added;
                                   char t[40];
                                   snprintf(t, sizeof(t), "Saved %d songs", added);
                                   Toast::show(ToastKind::Success, t);
                                 },
                                 nullptr);
                    },
                    this);
  }

  static QueueScreen *self(lv_event_t *e) { return static_cast<QueueScreen *>(lv_event_get_user_data(e)); }
  static int posOf(lv_event_t *e) { return (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e)); }

  lv_obj_t *head_ = nullptr, *body_ = nullptr, *list_ = nullptr, *empty_ = nullptr;
  lv_obj_t *rows_[kRows] = {};
  int ids_[kRows] = {};
  int nRows_ = 0, base_ = 0;
  uint32_t changes_ = 0;
};

} // namespace

MusicScreen *newQueueScreen() { return new (std::nothrow) QueueScreen(); }
