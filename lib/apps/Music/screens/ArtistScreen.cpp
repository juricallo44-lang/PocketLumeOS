// Artist page: a hero card (the first album's cover scaled to fill and
// darkened, a round avatar with an accent ring, name, "N albums . M songs",
// Play), then tabs Songs / Albums.
#include <esp_heap_caps.h>
#include <new>
#include <stdio.h>
#include <string.h>

#include "AppKit.h"
#include "Music/MusicPlayer.h"
#include "Music/MusicStyle.h"
#include "MusicScreen.h"
#include "Theme.h"
#include "VectorIcons.h"

namespace {

constexpr int kMax = MusicLib::kMaxTracks;
constexpr int kMaxAlbums = 48;
constexpr int kMaxRows = 100; // more songs: "Show all" opens the full list
constexpr int kHeroH = 150;

class ArtistScreen : public MusicScreen {
public:
  ~ArtistScreen() override { heap_caps_free(ids_); }

  void build(lv_obj_t *parent, const ScreenArgs &a, MusicNav &nav) override {
    nav_ = &nav;
    args_ = a;
    ids_ = static_cast<uint16_t *>(heap_caps_malloc(sizeof(uint16_t) * kMax, MALLOC_CAP_SPIRAM));
    const MusicLib::Track *rep = MusicLib::track(a.param);
    if (ids_ && rep) {
      repHash_ = rep->hash;
      n_ = MusicLib::members(MusicLib::Group::Artist, a.param, ids_, kMax);
      for (int i = 0; i < n_ && nAlbums_ < kMaxAlbums; ++i) {
        const MusicLib::Track *t = MusicLib::track(ids_[i]);
        bool seen = false;
        for (int k = 0; k < nAlbums_ && !seen; ++k)
          seen = MusicLib::sameGroup(MusicLib::Group::Album, *MusicLib::track(albums_[k]), *t);
        if (!seen) albums_[nAlbums_++] = ids_[i];
      }
    }
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    MStyle::topGlow(parent);
    lv_obj_t *h = MStyle::header(parent, "Artist", nullptr, true, [](void *ud) { static_cast<MusicNav *>(ud)->back(); }, &nav);
    MStyle::iconButton(MStyle::headerActions(h), IconId::Shuffle, 40,
                       [](void *ud) { static_cast<ArtistScreen *>(ud)->play(true); }, this);
    body_ = MusicUi::body(parent);
    if (!n_) {
      Ui::emptyState(body_, IconId::Person, "This artist has no songs in the library.");
      return;
    }
    hero(rep);
    static const char *const tabs[] = {"Songs", "Albums"};
    Ui::tabs(body_, tabs, 2, s_tab,
             [](void *ud, int k) {
               s_tab = k;
               static_cast<ArtistScreen *>(ud)->showTab();
             },
             this);
    content_ = Ui::plain(body_);
    lv_obj_set_size(content_, lv_pct(100), LV_SIZE_CONTENT);
    showTab();
  }

  void onArt(int trackId, ArtSize s) override {
    if (s == ArtSize::Grid) {
      if (n_ && trackId == albums_[0]) {
        MusicWorker::show(heroImg_, trackId, ArtSize::Grid);
        MusicWorker::show(avatar_, trackId, ArtSize::Grid);
      }
      for (int i = 0; i < nCards_; ++i)
        if (albums_[i] == trackId && cards_[i]) MusicWorker::show(MusicUi::albumCardCover(cards_[i]), trackId, s);
    } else if (s == ArtSize::Row) {
      for (int i = 0; i < nRows_; ++i)
        if (ids_[i] == trackId && rows_[i]) MusicWorker::show(lv_obj_get_child(rows_[i], 0), trackId, s);
    }
  }

  void tick(uint32_t) override {
    int cur = MusicPlayer::current();
    if (cur == playing_) return;
    for (int i = 0; i < nRows_; ++i)
      if (ids_[i] == cur || ids_[i] == playing_) paint(i, ids_[i] == cur);
    playing_ = cur;
  }

  void onLibraryChanged() override { // a rescan moves ids; a favourite does not
    const MusicLib::Track *t = MusicLib::track(args_.param);
    if (!t || t->hash != repHash_ || (n_ && (!MusicLib::track(ids_[0]) || MusicLib::track(ids_[0])->hash != firstHash_)))
      nav_->reload();
  }

private:
  static int s_tab;

  void hero(const MusicLib::Track *rep) {
    lv_obj_t *c = lv_obj_create(body_);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, lv_pct(100), kHeroH);
    lv_obj_set_style_radius(c, 16, 0);
    lv_obj_set_style_clip_corner(c, true, 0);
    lv_obj_set_style_bg_color(c, Theme::pal().tile, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    heroImg_ = MStyle::cover(c, 300);
    lv_obj_set_style_radius(heroImg_, 0, 0);
    lv_obj_center(heroImg_);
    MusicWorker::show(heroImg_, albums_[0], ArtSize::Grid);
    firstHash_ = MusicLib::track(ids_[0])->hash;

    lv_obj_t *shade = lv_obj_create(c); // darkens the art so the text reads on any cover
    lv_obj_remove_style_all(shade);
    lv_obj_set_size(shade, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_opa(shade, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(shade, lv_color_mix(Theme::pal().accent, Theme::pal().bg, 48), 0);
    lv_obj_set_style_bg_grad_color(shade, Theme::pal().bg, 0);
    lv_obj_set_style_bg_grad_dir(shade, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_opa(shade, LV_OPA_70, 0);

    lv_obj_t *row = Ui::plain(c);
    lv_obj_set_size(row, lv_pct(100), lv_pct(100));
    lv_obj_set_style_pad_all(row, 14, 0);
    lv_obj_set_style_pad_column(row, 12, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    avatar_ = MStyle::cover(row, 72);
    lv_obj_set_style_radius(avatar_, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_clip_corner(avatar_, true, 0);
    lv_obj_set_style_border_color(avatar_, Theme::pal().accent, 0);
    lv_obj_set_style_border_width(avatar_, 2, 0);
    MusicWorker::show(avatar_, albums_[0], ArtSize::Grid);
    lv_obj_t *col = Ui::plain(row);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 4, 0);
    lv_obj_t *name = Ui::label(col, MusicLib::artistOf(*rep), MStyle::title());
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
    lv_obj_set_width(name, lv_pct(100));
    char s[40];
    snprintf(s, sizeof(s), "%d %s  \xE2\x80\xA2  %d %s", nAlbums_, nAlbums_ == 1 ? "album" : "albums", n_,
             n_ == 1 ? "song" : "songs");
    Ui::label(col, s, MStyle::sub());
    lv_obj_t *p = Ui::button(col, LV_SYMBOL_PLAY " Play", true, [](void *ud) { static_cast<ArtistScreen *>(ud)->play(false); },
                             this);
    lv_obj_set_width(p, 110);
  }

  void showTab() {
    lv_obj_clean(content_);
    nRows_ = nCards_ = 0;
    memset(rows_, 0, sizeof(rows_));
    memset(cards_, 0, sizeof(cards_));
    if (s_tab == 1) {
      lv_obj_set_flex_flow(content_, LV_FLEX_FLOW_ROW_WRAP);
      lv_obj_set_style_pad_row(content_, 12, 0);
      lv_obj_set_style_pad_column(content_, 8, 0);
      for (int i = 0; i < nAlbums_; ++i) cards_[nCards_++] = MusicUi::albumCard(content_, albums_[i], 144, onAlbum, this);
      return;
    }
    lv_obj_set_flex_flow(content_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(content_, 4, 0);
    int end = n_ < kMaxRows ? n_ : kMaxRows;
    int cur = MusicPlayer::current();
    for (int i = 0; i < end; ++i) {
      rows_[nRows_++] = songRow(i);
      if (ids_[i] == cur) paint(i, true);
    }
    playing_ = cur;
    if (n_ > end) {
      char t[32];
      snprintf(t, sizeof(t), "Show all %d songs", n_);
      lv_obj_t *b = Ui::button(content_, t, false,
                               [](void *ud) {
                                 auto *s = static_cast<ArtistScreen *>(ud);
                                 s->nav_->open(screenArgs(ScreenId::Tracks, ListKind::Artist, s->args_.param, s->args_.text));
                               },
                               this);
      lv_obj_set_width(b, lv_pct(100));
    }
  }

  lv_obj_t *songRow(int pos) {
    const MusicLib::Track *t = MusicLib::track(ids_[pos]);
    lv_obj_t *r = lv_obj_create(content_);
    lv_obj_remove_style_all(r);
    lv_obj_add_style(r, Theme::btnPressed(), LV_STATE_PRESSED);
    lv_obj_set_size(r, lv_pct(100), 56);
    lv_obj_set_style_radius(r, 12, 0);
    lv_obj_set_style_pad_hor(r, 6, 0);
    lv_obj_set_style_pad_column(r, 8, 0);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(r, (void *)(intptr_t)pos);
    lv_obj_add_event_cb(r, [](lv_event_t *e) { self(e)->tapped(posOf(e)); }, LV_EVENT_CLICKED, this);
    lv_obj_t *cv = MStyle::cover(r, 44);
    MusicWorker::show(cv, ids_[pos], ArtSize::Row);
    lv_obj_t *col = Ui::plain(r);
    lv_obj_set_width(col, 10);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 2, 0);
    lv_obj_t *tl = Ui::label(col, t->title, nullptr);
    lv_label_set_long_mode(tl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(tl, lv_pct(100));
    lv_obj_t *al = Ui::label(col, MusicLib::albumOf(*t), MStyle::sub());
    lv_label_set_long_mode(al, LV_LABEL_LONG_DOT);
    lv_obj_set_width(al, lv_pct(100));
    char d[16];
    MusicLib::fmtDuration(t->durMs, d, sizeof(d));
    Ui::label(r, d, MStyle::muted());
    lv_obj_t *more = VectorIcons::create(r, IconId::More, 20, MStyle::iconText());
    lv_obj_add_flag(more, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(more, 12);
    lv_obj_set_user_data(more, (void *)(intptr_t)pos);
    lv_obj_add_event_cb(
        more, [](lv_event_t *e) { MusicUi::trackMenu(self(e)->ids_[posOf(e)], *self(e)->nav_, false); }, LV_EVENT_CLICKED,
        this);
    return r;
  }

  void paint(int pos, bool playing) {
    lv_obj_t *r = rows_[pos];
    if (!r) return;
    lv_obj_remove_style(r, MStyle::glassSelected(), 0);
    if (playing) lv_obj_add_style(r, MStyle::glassSelected(), 0);
    lv_obj_set_style_pad_hor(r, 6, 0);
    lv_obj_set_style_radius(r, 12, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(lv_obj_get_child(r, 1), 0),
                                playing ? Theme::pal().accent : Theme::pal().text, 0);
  }

  static ArtistScreen *self(lv_event_t *e) { return static_cast<ArtistScreen *>(lv_event_get_user_data(e)); }
  static int posOf(lv_event_t *e) { return (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e)); }

  static void onAlbum(lv_event_t *e) {
    ArtistScreen *s = self(e);
    lv_obj_t *o = lv_event_get_current_target(e);
    for (int i = 0; i < s->nCards_; ++i) {
      if (s->cards_[i] != o) continue;
      const MusicLib::Track *t = MusicLib::track(s->albums_[i]);
      if (t) s->nav_->open(screenArgs(ScreenId::Tracks, ListKind::Album, s->albums_[i], MusicLib::albumOf(*t)));
      return;
    }
  }

  void tapped(int pos) {
    if (pos >= 0 && pos < n_) MusicPlayer::playIds(ids_, n_, pos, false);
  }

  void play(bool shuffle) {
    if (!n_) return;
    MusicPlayer::playIds(ids_, n_, shuffle ? (int)Kit::randBelow((uint32_t)n_) : 0, shuffle);
    MusicUi::openNowPlaying(*nav_);
  }

  ScreenArgs args_{};
  uint16_t *ids_ = nullptr;
  int n_ = 0;
  uint16_t albums_[kMaxAlbums] = {};
  int nAlbums_ = 0;
  lv_obj_t *rows_[kMaxRows] = {};
  int nRows_ = 0;
  lv_obj_t *cards_[kMaxAlbums] = {};
  int nCards_ = 0;
  lv_obj_t *body_ = nullptr, *content_ = nullptr, *heroImg_ = nullptr, *avatar_ = nullptr;
  uint32_t repHash_ = 0, firstHash_ = 0;
  int playing_ = -1;
};

int ArtistScreen::s_tab = 0;

} // namespace

MusicScreen *newArtistScreen() { return new (std::nothrow) ArtistScreen(); }
