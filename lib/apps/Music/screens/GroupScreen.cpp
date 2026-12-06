// Albums (2-column grid of covers, or a list; sort by name, artist or year),
// Artists and Folders (lists with a count and a thumbnail). Album and folder
// open their track list, an artist the Artist page. Items are made in batches
// as the list scrolls.
#include <esp_heap_caps.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#include "Music/MusicStyle.h"
#include "MusicScreen.h"
#include "Theme.h"
#include "os_logic/thumbcache.h"

namespace {

constexpr int kMax = MusicLib::kMaxTracks;
constexpr int kBatch = 24;
constexpr int kCard = 144;
constexpr int kNear = 48; // covers asked for after a scroll (rows within a view height)

enum class Sort : uint8_t { Name, Artist, Year };
Sort s_sort = Sort::Name;
bool s_grid = true;
const char *const kSortNames[] = {"Name", "Artist", "Year"};

int cmpAlbums(const void *a, const void *b) {
  int ia = *static_cast<const uint16_t *>(a), ib = *static_cast<const uint16_t *>(b);
  const MusicLib::Track *x = MusicLib::track(ia), *y = MusicLib::track(ib);
  int c = 0;
  if (s_sort == Sort::Artist) c = strcasecmp(MusicLib::artistOf(*x), MusicLib::artistOf(*y));
  else if (s_sort == Sort::Year) c = (int)y->year - (int)x->year; // newest first
  if (!c) c = strcasecmp(MusicLib::albumOf(*x), MusicLib::albumOf(*y));
  return c ? c : ia - ib;
}

class GroupScreen : public MusicScreen {
public:
  ~GroupScreen() override {
    heap_caps_free(reps_);
    heap_caps_free(items_);
  }

  void build(lv_obj_t *parent, const ScreenArgs &a, MusicNav &nav) override {
    nav_ = &nav;
    kind_ = a.list;
    group_ = kind_ == ListKind::Album ? MusicLib::Group::Album
             : kind_ == ListKind::Artist ? MusicLib::Group::Artist
                                         : MusicLib::Group::Folder;
    grid_ = kind_ == ListKind::Album && s_grid;
    reps_ = static_cast<uint16_t *>(heap_caps_malloc(sizeof(uint16_t) * 2 * kMax, MALLOC_CAP_SPIRAM));
    items_ = static_cast<lv_obj_t **>(heap_caps_calloc(kMax, sizeof(lv_obj_t *), MALLOC_CAP_SPIRAM));
    if (reps_ && items_) {
      n_ = MusicLib::groups(group_, reps_, reps_ + kMax, kMax);
      if (kind_ == ListKind::Album && s_sort != Sort::Name) sortAlbums();
    }
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    MStyle::topGlow(parent);
    const char *title = kind_ == ListKind::Album ? "Albums" : kind_ == ListKind::Artist ? "Artists" : "Folders";
    lv_obj_t *h = MStyle::header(parent, title, nullptr, true, [](void *ud) { static_cast<MusicNav *>(ud)->back(); }, &nav);
    char s[24];
    snprintf(s, sizeof(s), "%d %s", n_, kind_ == ListKind::Album ? "albums" : kind_ == ListKind::Artist ? "artists" : "folders");
    lv_label_set_text(MStyle::headerSub(h), s);
    if (kind_ == ListKind::Album) {
      lv_obj_t *act = MStyle::headerActions(h);
      MStyle::iconButton(act, grid_ ? IconId::List : IconId::Grid, 40,
                         [](void *ud) {
                           s_grid = !s_grid;
                           static_cast<GroupScreen *>(ud)->nav_->reload();
                         },
                         this);
      MStyle::iconButton(act, IconId::Sort, 40, [](void *ud) { static_cast<GroupScreen *>(ud)->sortMenu(); }, this);
    }
    body_ = MusicUi::body(parent);
    lv_obj_add_event_cb(body_, onScroll, LV_EVENT_SCROLL, this);
    lv_obj_add_event_cb(body_, onScrollEnd, LV_EVENT_SCROLL_END, this);
    if (!reps_ || !items_) {
      Ui::emptyState(body_, IconId::Music, "Not enough memory for this list.");
      return;
    }
    if (!n_) {
      Ui::emptyState(body_, IconId::Music, MusicLib::scanning() ? "Still scanning for music..." : "No music yet.");
      return;
    }
    box_ = Ui::plain(body_);
    lv_obj_set_size(box_, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(box_, grid_ ? LV_FLEX_FLOW_ROW_WRAP : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(box_, grid_ ? 12 : 4, 0);
    lv_obj_set_style_pad_column(box_, 8, 0);
    fill();
  }

  void onArt(int trackId, ArtSize s) override {
    ArtSize want = grid_ ? ArtSize::Grid : ArtSize::Row;
    if (s != want) return;
    for (int i = 0; i < shown_; ++i)
      if (reps_[i] == trackId && items_[i]) MusicWorker::show(coverOf(i), trackId, want);
  }

  // favourites and playlists do not change groups; only a rescan does
  void onLibraryChanged() override {
    for (int i = 0; i < shown_; ++i) {
      if (!MusicLib::track(reps_[i]) || hashOf(i) != MusicLib::track(reps_[i])->hash) {
        nav_->reload();
        return;
      }
    }
    if (MusicLib::count() != count_) nav_->reload();
  }

private:
  uint32_t hashOf(int i) const { return (uint32_t)(uintptr_t)lv_obj_get_user_data(items_[i]); }

  lv_obj_t *coverOf(int i) const {
    return grid_ ? MusicUi::albumCardCover(items_[i]) : lv_obj_get_child(items_[i], 0);
  }

  void sortAlbums() {
    // each entry carries its song count in the high half, so counts move with their albums
    uint32_t *pairs = static_cast<uint32_t *>(heap_caps_malloc(sizeof(uint32_t) * (size_t)n_, MALLOC_CAP_SPIRAM));
    if (!pairs) return;
    for (int i = 0; i < n_; ++i) pairs[i] = ((uint32_t)reps_[kMax + i] << 16) | reps_[i];
    qsort(pairs, (size_t)n_, sizeof(uint32_t), cmpPairs);
    for (int i = 0; i < n_; ++i) {
      reps_[i] = (uint16_t)(pairs[i] & 0xFFFF);
      reps_[kMax + i] = (uint16_t)(pairs[i] >> 16);
    }
    heap_caps_free(pairs);
  }

  static int cmpPairs(const void *a, const void *b) {
    uint16_t x = (uint16_t)(*static_cast<const uint32_t *>(a) & 0xFFFF);
    uint16_t y = (uint16_t)(*static_cast<const uint32_t *>(b) & 0xFFFF);
    return cmpAlbums(&x, &y);
  }

  void sortMenu() {
    Ui::actionSheet("Sort albums by", kSortNames, 3,
                    [](void *ud, int k) {
                      if (k < 0 || k > 2) return;
                      s_sort = (Sort)k;
                      static_cast<GroupScreen *>(ud)->nav_->reload();
                    },
                    this);
  }

  void fill() {
    int end = shown_ + kBatch < n_ ? shown_ + kBatch : n_;
    int i = shown_;
    for (; i < end; ++i) {
      const MusicLib::Track *t = MusicLib::track(reps_[i]);
      if (!t) break; // the library changed under us: the reload is on its way
      lv_obj_t *o = grid_ ? MusicUi::albumCard(box_, reps_[i], kCard, onTap, this) : listItem(i);
      lv_obj_set_user_data(o, (void *)(uintptr_t)t->hash);
      items_[i] = o;
    }
    shown_ = i;
    count_ = MusicLib::count();
  }

  lv_obj_t *listItem(int i) {
    const MusicLib::Track *t = MusicLib::track(reps_[i]);
    lv_obj_t *r = lv_obj_create(box_);
    lv_obj_remove_style_all(r);
    lv_obj_add_style(r, Theme::btnPressed(), LV_STATE_PRESSED);
    lv_obj_set_size(r, lv_pct(100), 56);
    lv_obj_set_style_radius(r, 12, 0);
    lv_obj_set_style_pad_hor(r, 6, 0);
    lv_obj_set_style_pad_column(r, 10, 0);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(r, onTap, LV_EVENT_CLICKED, this);
    lv_obj_t *cv = MStyle::cover(r, 44);
    if (kind_ == ListKind::Artist) lv_obj_set_style_radius(cv, LV_RADIUS_CIRCLE, 0);
    MusicWorker::show(cv, reps_[i], ArtSize::Row);
    lv_obj_t *col = Ui::plain(r);
    lv_obj_set_width(col, 10);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 2, 0);
    char name[64], sub[96];
    if (kind_ == ListKind::Folder) MusicLib::folderOf(*t, name, sizeof(name));
    else strlcpy(name, kind_ == ListKind::Album ? MusicLib::albumOf(*t) : MusicLib::artistOf(*t), sizeof(name));
    unsigned n = reps_[kMax + i];
    if (kind_ == ListKind::Album) snprintf(sub, sizeof(sub), "%s  \xE2\x80\xA2  %u songs", MusicLib::artistOf(*t), n);
    else snprintf(sub, sizeof(sub), "%u %s", n, n == 1 ? "song" : "songs");
    lv_obj_t *tl = Ui::label(col, name, nullptr);
    lv_label_set_long_mode(tl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(tl, lv_pct(100));
    lv_obj_t *sl = Ui::label(col, sub, MStyle::sub());
    lv_label_set_long_mode(sl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(sl, lv_pct(100));
    Ui::label(r, LV_SYMBOL_RIGHT, MStyle::muted());
    return r;
  }

  int indexOf(lv_obj_t *o) const {
    for (int i = 0; i < shown_; ++i)
      if (items_[i] == o) return i;
    return -1;
  }

  static void onTap(lv_event_t *e) {
    GroupScreen *s = static_cast<GroupScreen *>(lv_event_get_user_data(e));
    int i = s->indexOf(lv_event_get_current_target(e));
    if (i < 0) return;
    int id = s->reps_[i];
    const MusicLib::Track *t = MusicLib::track(id);
    if (!t) return;
    if (s->kind_ == ListKind::Album) {
      s->nav_->open(screenArgs(ScreenId::Tracks, ListKind::Album, id, MusicLib::albumOf(*t)));
    } else if (s->kind_ == ListKind::Artist) {
      s->nav_->open(screenArgs(ScreenId::Artist, ListKind::Artist, id, MusicLib::artistOf(*t)));
    } else {
      char name[48];
      MusicLib::folderOf(*t, name, sizeof(name));
      s->nav_->open(screenArgs(ScreenId::Tracks, ListKind::Folder, id, name));
    }
  }

  static void onScroll(lv_event_t *e) {
    GroupScreen *s = static_cast<GroupScreen *>(lv_event_get_user_data(e));
    if (s->box_ && s->shown_ < s->n_ && lv_obj_get_scroll_bottom(s->body_) < 300) s->fill();
  }

  static void onScrollEnd(lv_event_t *e) {
    GroupScreen *s = static_cast<GroupScreen *>(lv_event_get_user_data(e));
    if (!s->box_) return;
    // covers near the view show (again); far off ones are released, so the cache never fills with pinned rows
    ArtSize want = s->grid_ ? ArtSize::Grid : ArtSize::Row;
    lv_area_t view;
    lv_obj_get_coords(s->body_, &view);
    int vis[kNear], n = 0;
    for (int i = 0; i < s->shown_; ++i) {
      lv_obj_t *cv = s->items_[i] ? s->coverOf(i) : nullptr;
      if (!cv) continue;
      lv_area_t a;
      lv_obj_get_coords(s->items_[i], &a);
      if (!oslogic::nearView(a.y1, a.y2, view.y1, view.y2)) {
        MusicWorker::release(cv);
        continue;
      }
      if (n < kNear) vis[n++] = s->reps_[i];
      if (!MusicWorker::showing(cv)) MusicWorker::show(cv, s->reps_[i], want);
    }
    MusicWorker::keepOnly(vis, n, want);
  }

  ListKind kind_ = ListKind::Album;
  MusicLib::Group group_ = MusicLib::Group::Album;
  bool grid_ = false;
  uint16_t *reps_ = nullptr; // [0, kMax) representatives, [kMax, 2 kMax) song counts
  lv_obj_t **items_ = nullptr;
  int n_ = 0, shown_ = 0, count_ = 0;
  lv_obj_t *body_ = nullptr, *box_ = nullptr;
};

} // namespace

MusicScreen *newGroupScreen() { return new (std::nothrow) GroupScreen(); }
