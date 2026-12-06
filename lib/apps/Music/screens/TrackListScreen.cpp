// Track lists: Songs, Favourites, Recently played, Recently added, a
// playlist, an album, a folder, an artist's songs and Search. Header with the
// count, search and sort (Songs); Play / Shuffle; 56 px rows with a cover,
// title, artist, duration, heart and a menu. Rows are made in batches of 40
// as the list scrolls; covers for rows that scrolled away are dropped from
// the worker's queue.
#include <esp_heap_caps.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "AppKit.h"
#include "Music/MusicPlayer.h"
#include "Music/MusicStyle.h"
#include "MusicScreen.h"
#include "Theme.h"
#include "Toast.h"
#include "VectorIcons.h"
#include "os_logic/thumbcache.h"

namespace {

constexpr int kMax = MusicLib::kMaxTracks;
constexpr int kBatch = 40;
constexpr int kRowH = 56;
constexpr int kThumb = 44;
constexpr int kSearchGroups = 6; // albums / artists shown in search results
constexpr int kNear = 48;        // covers asked for after a scroll (rows within a view height)

enum class Sort : uint8_t { Title, Artist, Album, Duration };
Sort s_sort = Sort::Title;
const char *const kSortNames[] = {"Title", "Artist", "Album", "Duration"};
char s_query[48] = ""; // kept while the app is open, so Back to Search shows the same results

int cmpTracks(const void *a, const void *b) {
  int ia = *static_cast<const uint16_t *>(a), ib = *static_cast<const uint16_t *>(b);
  const MusicLib::Track *x = MusicLib::track(ia), *y = MusicLib::track(ib);
  int c = 0;
  switch (s_sort) {
  case Sort::Artist: c = strcasecmp(MusicLib::artistOf(*x), MusicLib::artistOf(*y)); break;
  case Sort::Album: c = strcasecmp(MusicLib::albumOf(*x), MusicLib::albumOf(*y)); break;
  case Sort::Duration: c = x->durMs < y->durMs ? -1 : x->durMs > y->durMs ? 1 : 0; break;
  case Sort::Title: break;
  }
  return c ? c : ia - ib; // ids are in title order
}

class TrackListScreen : public MusicScreen {
public:
  ~TrackListScreen() override {
    heap_caps_free(ids_);
    heap_caps_free(rows_);
    heap_caps_free(hashes_);
  }

  void build(lv_obj_t *parent, const ScreenArgs &a, MusicNav &nav) override {
    nav_ = &nav;
    args_ = a;
    ids_ = static_cast<uint16_t *>(heap_caps_malloc(sizeof(uint16_t) * kMax, MALLOC_CAP_SPIRAM));
    rows_ = static_cast<lv_obj_t **>(heap_caps_calloc(kMax, sizeof(lv_obj_t *), MALLOC_CAP_SPIRAM));
    hashes_ = static_cast<uint32_t *>(heap_caps_malloc(sizeof(uint32_t) * kMax, MALLOC_CAP_SPIRAM));
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    MStyle::topGlow(parent);
    bool search = a.list == ListKind::Search;
    if (!search) n_ = ids_ ? collect() : 0;
    head_ = MStyle::header(parent, a.text[0] ? a.text : "Songs", nullptr, true,
                           [](void *ud) { static_cast<MusicNav *>(ud)->back(); }, &nav);
    lv_obj_t *act = MStyle::headerActions(head_);
    if (!search)
      MStyle::iconButton(act, IconId::Search, 40,
                         [](void *ud) {
                           static_cast<MusicNav *>(ud)->open(screenArgs(ScreenId::Tracks, ListKind::Search, 0, "Search"));
                         },
                         &nav);
    if (a.list == ListKind::Songs)
      MStyle::iconButton(act, IconId::Sort, 40, [](void *ud) { static_cast<TrackListScreen *>(ud)->sortMenu(); }, this);
    body_ = MusicUi::body(parent);
    lv_obj_add_event_cb(body_, onScroll, LV_EVENT_SCROLL, this);
    lv_obj_add_event_cb(body_, onScrollEnd, LV_EVENT_SCROLL_END, this);
    if (!ids_ || !rows_ || !hashes_) {
      Ui::emptyState(body_, IconId::Music, "Not enough memory for this list.");
      return;
    }
    if (search) {
      buildSearch();
      return;
    }
    setCountLine();
    if (a.list == ListKind::Album && n_) albumHeader();
    if (!n_) {
      Ui::emptyState(body_, a.list == ListKind::Favourites ? IconId::Heart : IconId::Music, emptyText());
      return;
    }
    controls(body_);
    list_ = column(body_);
    fill();
  }

  void tick(uint32_t) override {
    uint32_t c = MusicPlayer::changes();
    int cur = MusicPlayer::current();
    if (c == changes_ && cur == playing_) return;
    changes_ = c;
    for (int i = 0; i < shown_; ++i)
      if (ids_[i] == playing_ || ids_[i] == cur) paint(i, ids_[i] == cur);
    playing_ = cur;
  }

  void onArt(int trackId, ArtSize s) override {
    if (s == ArtSize::Media && albumCover_ && args_.list == ListKind::Album && n_ && trackId == ids_[0])
      MusicWorker::show(albumCover_, trackId, ArtSize::Media);
    if (s != ArtSize::Row) return;
    for (int i = 0; i < shown_; ++i)
      if (ids_[i] == trackId && rows_[i]) MusicWorker::show(lv_obj_get_child(rows_[i], 0), trackId, ArtSize::Row);
  }

  // A favourite, a playlist edit or a rescan: rebuild only when what this list
  // shows changed (a heart tap in Songs must not jump the list to the top).
  void onLibraryChanged() override {
    bool listOfLists = args_.list == ListKind::Favourites || args_.list == ListKind::Playlist ||
                       args_.list == ListKind::Recent || args_.list == ListKind::RecentlyAdded;
    bool moved = false;
    for (int i = 0; i < shown_ && !moved; ++i) {
      const MusicLib::Track *t = MusicLib::track(ids_[i]);
      moved = !t || t->hash != hashes_[i];
    }
    if (moved || (listOfLists && countNow() != n_)) {
      nav_->reload();
      return;
    }
    for (int i = 0; i < shown_; ++i) paintHeart(i);
  }

private:
  // ---------------------------------------------------------------- data
  int collect() {
    int key = args_.param;
    switch (args_.list) {
    case ListKind::Favourites: return MusicLib::favorites(ids_, kMax);
    case ListKind::Recent: return MusicLib::recent(ids_, kMax);
    case ListKind::RecentlyAdded: return MusicLib::recentlyAdded(ids_, kMax);
    case ListKind::Playlist: return MusicLib::playlistTracks(key, ids_, kMax);
    case ListKind::Album: return MusicLib::members(MusicLib::Group::Album, key, ids_, kMax);
    case ListKind::Artist: return MusicLib::members(MusicLib::Group::Artist, key, ids_, kMax);
    case ListKind::Folder: return MusicLib::members(MusicLib::Group::Folder, key, ids_, kMax);
    case ListKind::Songs:
    case ListKind::Search: break;
    }
    int n = MusicLib::count();
    for (int i = 0; i < n; ++i) ids_[i] = (uint16_t)i;
    if (s_sort != Sort::Title) qsort(ids_, (size_t)n, sizeof(uint16_t), cmpTracks);
    return n;
  }

  int countNow() {
    uint16_t *tmp = static_cast<uint16_t *>(heap_caps_malloc(sizeof(uint16_t) * kMax, MALLOC_CAP_SPIRAM));
    if (!tmp) return n_;
    uint16_t *keep = ids_;
    ids_ = tmp;
    int n = collect();
    ids_ = keep;
    heap_caps_free(tmp);
    return n;
  }

  const char *emptyText() const {
    switch (args_.list) {
    case ListKind::Favourites: return "Tap the heart next to a song to add it to your favourites.";
    case ListKind::Recent: return "Songs you play show up here.";
    case ListKind::RecentlyAdded: return "New music you copy to the card shows up here.";
    case ListKind::Playlist: return "Add songs with the menu next to a song.";
    default: return MusicLib::scanning() ? "Still scanning for music..." : "No songs here yet.";
    }
  }

  void setCountLine() {
    uint32_t total = 0;
    for (int i = 0; i < n_; ++i) {
      const MusicLib::Track *t = MusicLib::track(ids_[i]);
      if (t) total += t->durMs;
    }
    char d[16], s[48];
    MusicLib::fmtDuration(total, d, sizeof(d));
    if (args_.list == ListKind::Songs && s_sort != Sort::Title)
      snprintf(s, sizeof(s), "%d %s  \xE2\x80\xA2  by %s", n_, n_ == 1 ? "track" : "tracks", kSortNames[(int)s_sort]);
    else
      snprintf(s, sizeof(s), "%d %s  \xE2\x80\xA2  %s", n_, n_ == 1 ? "track" : "tracks", d);
    lv_label_set_text(MStyle::headerSub(head_), s);
  }

  // ---------------------------------------------------------------- layout
  static lv_obj_t *column(lv_obj_t *parent) {
    lv_obj_t *c = Ui::plain(parent);
    lv_obj_set_size(c, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, 4, 0);
    return c;
  }

  void controls(lv_obj_t *parent) {
    lv_obj_t *r = Ui::row(parent, 8);
    lv_obj_set_width(r, lv_pct(100));
    lv_obj_t *p = Ui::button(r, LV_SYMBOL_PLAY " Play", true, [](void *ud) { static_cast<TrackListScreen *>(ud)->play(false); },
                             this);
    lv_obj_set_flex_grow(p, 1);
    lv_obj_t *s = Ui::button(r, LV_SYMBOL_SHUFFLE " Shuffle", false,
                             [](void *ud) { static_cast<TrackListScreen *>(ud)->play(true); }, this);
    lv_obj_set_flex_grow(s, 1);
  }

  void albumHeader() {
    const MusicLib::Track *t = MusicLib::track(ids_[0]);
    lv_obj_t *card = MStyle::card(body_);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(card, 12, 0);
    albumCover_ = MStyle::cover(card, 96);
    MusicWorker::show(albumCover_, ids_[0], ArtSize::Media);
    lv_obj_t *col = Ui::plain(card);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 4, 0);
    lv_obj_t *al = Ui::labelWrap(col, MusicLib::albumOf(*t), nullptr);
    lv_obj_set_style_text_font(al, Theme::font16(), 0);
    Ui::labelWrap(col, MusicLib::artistOf(*t), MStyle::sub());
    char s[32];
    if (t->year) snprintf(s, sizeof(s), "%u  \xE2\x80\xA2  %d songs", t->year, n_);
    else snprintf(s, sizeof(s), "%d songs", n_);
    Ui::label(col, s, MStyle::muted());
  }

  lv_obj_t *makeRow(lv_obj_t *parent, int pos, const MusicLib::Track &track) {
    int id = ids_[pos];
    const MusicLib::Track *t = &track;
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    lv_obj_add_style(r, Theme::btnPressed(), LV_STATE_PRESSED);
    lv_obj_set_size(r, lv_pct(100), kRowH);
    lv_obj_set_style_radius(r, 12, 0);
    lv_obj_set_style_pad_hor(r, 6, 0);
    lv_obj_set_style_pad_column(r, 8, 0);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(r, (void *)(intptr_t)pos);
    lv_obj_add_event_cb(r, [](lv_event_t *e) { self(e)->tapped(posOf(e)); }, LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(
        r,
        [](lv_event_t *e) {
          lv_indev_wait_release(lv_indev_get_act());
          self(e)->menu(posOf(e));
        },
        LV_EVENT_LONG_PRESSED, this);

    lv_obj_t *cv = MStyle::cover(r, kThumb); // child 0
    MusicWorker::show(cv, id, ArtSize::Row);
    lv_obj_t *col = Ui::plain(r); // child 1
    lv_obj_set_width(col, 10);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 2, 0);
    lv_obj_t *tl = Ui::label(col, t->title, nullptr);
    lv_label_set_long_mode(tl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(tl, lv_pct(100));
    lv_obj_t *al = Ui::label(col, MusicLib::artistOf(*t), MStyle::sub());
    lv_label_set_long_mode(al, LV_LABEL_LONG_DOT);
    lv_obj_set_width(al, lv_pct(100));
    char d[16];
    MusicLib::fmtDuration(t->durMs, d, sizeof(d));
    Ui::label(r, d, MStyle::muted()); // child 2
    lv_obj_t *heart = VectorIcons::create(r, IconId::Heart, 20, MStyle::iconText()); // child 3
    lv_obj_add_flag(heart, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(heart, 10);
    lv_obj_set_user_data(heart, (void *)(intptr_t)pos);
    lv_obj_add_event_cb(heart, [](lv_event_t *e) { self(e)->toggleFav(posOf(e)); }, LV_EVENT_CLICKED, this);
    lv_obj_t *more = VectorIcons::create(r, IconId::More, 20, MStyle::iconText()); // child 4
    lv_obj_add_flag(more, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(more, 12);
    lv_obj_set_user_data(more, (void *)(intptr_t)pos);
    lv_obj_add_event_cb(more, [](lv_event_t *e) { self(e)->menu(posOf(e)); }, LV_EVENT_CLICKED, this);
    return r;
  }

  void paintHeart(int pos) {
    lv_obj_t *r = rows_[pos];
    const MusicLib::Track *t = MusicLib::track(ids_[pos]);
    if (!r || !t) return;
    lv_obj_t *h = lv_obj_get_child(r, 3);
    VectorIcons::setIcon(h, t->fav ? IconId::HeartFilled : IconId::Heart, 20);
    lv_obj_remove_style(h, MStyle::iconText(), 0);
    lv_obj_remove_style(h, MStyle::iconAccent(), 0);
    lv_obj_add_style(h, t->fav ? MStyle::iconAccent() : MStyle::iconText(), 0);
  }

  void paint(int pos, bool playing) {
    lv_obj_t *r = rows_[pos];
    if (!r) return;
    lv_obj_remove_style(r, MStyle::glassSelected(), 0);
    if (playing) lv_obj_add_style(r, MStyle::glassSelected(), 0);
    lv_obj_set_style_pad_hor(r, 6, 0);
    lv_obj_set_style_radius(r, 12, 0);
    lv_obj_t *tl = lv_obj_get_child(lv_obj_get_child(r, 1), 0);
    lv_obj_set_style_text_color(tl, playing ? Theme::pal().accent : Theme::pal().text, 0);
  }

  void fill() {
    if (!list_) return;
    int end = shown_ + kBatch < n_ ? shown_ + kBatch : n_;
    int cur = MusicPlayer::current();
    int i = shown_;
    for (; i < end; ++i) {
      const MusicLib::Track *t = MusicLib::track(ids_[i]);
      if (!t) break; // the library changed under us: the reload is on its way
      rows_[i] = makeRow(list_, i, *t);
      hashes_[i] = t->hash;
      paintHeart(i);
      if (ids_[i] == cur) paint(i, true);
    }
    shown_ = i;
    playing_ = cur;
    changes_ = MusicPlayer::changes();
  }

  // ---------------------------------------------------------------- scrolling
  static TrackListScreen *self(lv_event_t *e) { return static_cast<TrackListScreen *>(lv_event_get_user_data(e)); }
  static int posOf(lv_event_t *e) { return (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e)); }

  static void onScroll(lv_event_t *e) {
    TrackListScreen *s = self(e);
    if (s->shown_ < s->n_ && lv_obj_get_scroll_bottom(s->body_) < 4 * kRowH) s->fill();
  }

  // Covers near the view show (again); rows far off release theirs, so the
  // cache never fills with pinned rows; queued covers for them are dropped.
  static void onScrollEnd(lv_event_t *e) {
    TrackListScreen *s = self(e);
    if (!s->list_ || !s->shown_) return;
    lv_area_t view;
    lv_obj_get_coords(s->body_, &view);
    int vis[kNear], n = 0;
    for (int i = 0; i < s->shown_; ++i) {
      if (!s->rows_[i]) continue;
      lv_obj_t *cv = lv_obj_get_child(s->rows_[i], 0);
      lv_area_t a;
      lv_obj_get_coords(s->rows_[i], &a);
      if (!oslogic::nearView(a.y1, a.y2, view.y1, view.y2)) {
        MusicWorker::release(cv);
        continue;
      }
      if (n < kNear) vis[n++] = s->ids_[i];
      if (!MusicWorker::showing(cv)) MusicWorker::show(cv, s->ids_[i], ArtSize::Row);
    }
    MusicWorker::keepOnly(vis, n, ArtSize::Row);
  }

  // ---------------------------------------------------------------- actions
  void play(bool shuffle) {
    if (!n_) return;
    MusicPlayer::playIds(ids_, n_, shuffle ? (int)Kit::randBelow((uint32_t)n_) : 0, shuffle);
    MusicUi::openNowPlaying(*nav_);
  }

  void tapped(int pos) {
    if (pos < 0 || pos >= n_) return;
    MusicPlayer::playIds(ids_, n_, pos, false);
  }

  void toggleFav(int pos) {
    if (pos < 0 || pos >= shown_) return;
    const MusicLib::Track *t = MusicLib::track(ids_[pos]);
    if (!t) return;
    MusicLib::setFav(ids_[pos], !t->fav);
    paintHeart(pos);
  }

  void menu(int pos) {
    if (pos < 0 || pos >= n_) return;
    bool inList = args_.list == ListKind::Playlist;
    MusicUi::trackMenu(ids_[pos], *nav_, false, inList ? args_.param : -1, inList ? pos : -1,
                       [](void *ud) { static_cast<TrackListScreen *>(ud)->nav_->reload(); }, this);
  }

  void sortMenu() {
    Ui::actionSheet("Sort songs by", kSortNames, 4,
                    [](void *ud, int k) {
                      if (k < 0 || k > 3) return;
                      s_sort = (Sort)k;
                      static_cast<TrackListScreen *>(ud)->nav_->reload();
                    },
                    this);
  }

  // ---------------------------------------------------------------- search
  void buildSearch() {
    lv_obj_t *in = Ui::input(body_, "Songs, artists, albums");
    lv_obj_set_width(in, lv_pct(100));
    if (s_query[0]) lv_textarea_set_text(in, s_query);
    input_ = in;
    Ui::onInputChanged(in, [](void *ud) {
      auto *s = static_cast<TrackListScreen *>(ud);
      strlcpy(s_query, lv_textarea_get_text(s->input_), sizeof(s_query));
      s->searchResults();
    }, this);
    results_ = column(body_);
    searchResults();
  }

  void searchResults() {
    lv_obj_clean(results_);
    list_ = nullptr;
    n_ = shown_ = 0;
    nHits_ = 0; // the old result rows are gone
    if (!s_query[0]) {
      lv_label_set_text(MStyle::headerSub(head_), "");
      Ui::labelWrap(results_, "Search looks at titles, artists and albums.", MStyle::sub());
      return;
    }
    // albums and artists first: a few rows each, above a possibly long song list
    uint16_t *reps = static_cast<uint16_t *>(heap_caps_malloc(sizeof(uint16_t) * 2 * kMax, MALLOC_CAP_SPIRAM));
    if (reps) {
      groupHits(MusicLib::Group::Album, "Albums", reps);
      groupHits(MusicLib::Group::Artist, "Artists", reps);
      heap_caps_free(reps);
    }
    for (int i = 0; i < MusicLib::count() && n_ < kMax; ++i) {
      const MusicLib::Track *t = MusicLib::track(i);
      if (Kit::containsNoCase(t->title, s_query) || Kit::containsNoCase(t->artist, s_query) ||
          Kit::containsNoCase(t->album, s_query))
        ids_[n_++] = (uint16_t)i;
    }
    char s[32];
    snprintf(s, sizeof(s), "%d %s", n_, n_ == 1 ? "song" : "songs");
    lv_label_set_text(MStyle::headerSub(head_), s);
    if (!n_) {
      Ui::labelWrap(results_, "No songs match.", MStyle::sub());
      return;
    }
    Ui::sectionTitle(results_, "Songs");
    list_ = column(results_);
    fill();
  }

  void groupHits(MusicLib::Group g, const char *title, uint16_t *reps) {
    int n = MusicLib::groups(g, reps, reps + kMax, kMax);
    int hits = 0;
    lv_obj_t *box = nullptr;
    for (int i = 0; i < n && hits < kSearchGroups; ++i) {
      const MusicLib::Track *t = MusicLib::track(reps[i]);
      const char *name = g == MusicLib::Group::Album ? MusicLib::albumOf(*t) : MusicLib::artistOf(*t);
      if (!Kit::containsNoCase(name, s_query)) continue;
      if (!box) {
        Ui::sectionTitle(results_, title);
        box = column(results_);
      }
      Ui::RowOpts o;
      o.icon = g == MusicLib::Group::Album ? IconId::Disc : IconId::Person;
      o.accentIcon = true;
      char sub[24];
      snprintf(sub, sizeof(sub), "%u songs", (unsigned)reps[kMax + i]);
      o.subtitle = g == MusicLib::Group::Album ? MusicLib::artistOf(*t) : sub;
      o.chevron = true;
      GroupHit *h = hit(g, reps[i]);
      lv_obj_t *r = Ui::listRow(box, name, o,
                                [](void *ud) {
                                  GroupHit *x = static_cast<GroupHit *>(ud);
                                  const MusicLib::Track *tt = MusicLib::track(x->id);
                                  if (!tt) return;
                                  if (x->album)
                                    x->self->nav_->open(screenArgs(ScreenId::Tracks, ListKind::Album, x->id, MusicLib::albumOf(*tt)));
                                  else
                                    x->self->nav_->open(screenArgs(ScreenId::Artist, ListKind::Artist, x->id, MusicLib::artistOf(*tt)));
                                },
                                h);
      if (!h) lv_obj_clear_flag(r, LV_OBJ_FLAG_CLICKABLE);
      ++hits;
    }
  }

  struct GroupHit {
    TrackListScreen *self;
    int id;
    bool album;
  };
  GroupHit hits_[2 * kSearchGroups] = {};
  int nHits_ = 0;
  GroupHit *hit(MusicLib::Group g, int id) {
    if (nHits_ >= 2 * kSearchGroups) return nullptr;
    hits_[nHits_] = {this, id, g == MusicLib::Group::Album};
    return &hits_[nHits_++];
  }

  ScreenArgs args_{};
  uint16_t *ids_ = nullptr;
  lv_obj_t **rows_ = nullptr;
  uint32_t *hashes_ = nullptr;
  int n_ = 0, shown_ = 0;
  lv_obj_t *head_ = nullptr, *body_ = nullptr, *list_ = nullptr, *results_ = nullptr, *input_ = nullptr;
  lv_obj_t *albumCover_ = nullptr;
  uint32_t changes_ = 0;
  int playing_ = -1;
};

} // namespace

MusicScreen *newTrackListScreen() { return new (std::nothrow) TrackListScreen(); }
