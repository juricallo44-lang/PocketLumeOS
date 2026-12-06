// Library hub: six glass tiles with counts (Songs, Albums, Artists,
// Playlists, Folders, Search), then Favourites, Recently played, Recently
// added and Rescan; a scan line while the indexer runs and a note when the
// card holds more files than the library can list.
#include <esp_heap_caps.h>
#include <new>
#include <stdio.h>

#include "Music/MusicStyle.h"
#include "MusicScreen.h"
#include "Theme.h"
#include "Toast.h"

namespace {

class LibraryScreen : public MusicScreen {
public:
  void build(lv_obj_t *parent, const ScreenArgs &, MusicNav &nav) override {
    nav_ = &nav;
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    MStyle::topGlow(parent);
    lv_obj_t *h = MStyle::header(parent, "Library", nullptr, true, [](void *ud) { static_cast<MusicNav *>(ud)->back(); },
                                 &nav);
    MStyle::iconButton(MStyle::headerActions(h), IconId::Search, 40,
                       [](void *ud) { static_cast<LibraryScreen *>(ud)->go(ScreenId::Tracks, ListKind::Search, "Search"); },
                       this);
    lv_obj_t *body = MusicUi::body(parent);
    status_ = Ui::label(body, "", MStyle::muted());
    lv_obj_set_style_text_color(status_, Theme::pal().accent, 0);
    limit_ = Ui::labelWrap(body, "", MStyle::muted());

    int albums = 0, artists = 0, folders = 0;
    uint16_t *a = static_cast<uint16_t *>(heap_caps_malloc(sizeof(uint16_t) * 2 * MusicLib::kMaxTracks, MALLOC_CAP_SPIRAM));
    if (a) {
      albums = MusicLib::groups(MusicLib::Group::Album, a, a + MusicLib::kMaxTracks, MusicLib::kMaxTracks);
      artists = MusicLib::groups(MusicLib::Group::Artist, a, a + MusicLib::kMaxTracks, MusicLib::kMaxTracks);
      folders = MusicLib::groups(MusicLib::Group::Folder, a, a + MusicLib::kMaxTracks, MusicLib::kMaxTracks);
    }
    int favs = a ? MusicLib::favorites(a, MusicLib::kMaxTracks) : 0;
    int recent = a ? MusicLib::recent(a, MusicLib::kMaxTracks) : 0;
    int added = a ? MusicLib::recentlyAdded(a, MusicLib::kMaxTracks) : 0;
    heap_caps_free(a);

    lv_obj_t *grid = Ui::plain(body);
    lv_obj_set_size(grid, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(grid, 8, 0);
    lv_obj_set_style_pad_column(grid, 8, 0);
    char s[6][24];
    snprintf(s[0], sizeof(s[0]), "%d songs", MusicLib::count());
    snprintf(s[1], sizeof(s[1]), "%d albums", albums);
    snprintf(s[2], sizeof(s[2]), "%d artists", artists);
    snprintf(s[3], sizeof(s[3]), "%d playlists", MusicLib::playlistCount());
    snprintf(s[4], sizeof(s[4]), "%d folders", folders);
    snprintf(s[5], sizeof(s[5]), "Find music");
    tile(grid, IconId::Music, "Songs", s[0], {ScreenId::Tracks, ListKind::Songs, "Songs"});
    tile(grid, IconId::Disc, "Albums", s[1], {ScreenId::Groups, ListKind::Album, "Albums"});
    tile(grid, IconId::Person, "Artists", s[2], {ScreenId::Groups, ListKind::Artist, "Artists"});
    tile(grid, IconId::Playlist, "Playlists", s[3], {ScreenId::Playlists, ListKind::Songs, "Playlists"});
    tile(grid, IconId::Folder, "Folders", s[4], {ScreenId::Groups, ListKind::Folder, "Folders"});
    tile(grid, IconId::Search, "Search", s[5], {ScreenId::Tracks, ListKind::Search, "Search"});

    lv_obj_t *list = MStyle::card(body);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list, 2, 0);
    lv_obj_set_style_pad_ver(list, 4, 0);
    row(list, IconId::Heart, "Favourites", favs, {ScreenId::Tracks, ListKind::Favourites, "Favourites"});
    row(list, IconId::Clock, "Recently played", recent, {ScreenId::Tracks, ListKind::Recent, "Recently played"});
    row(list, IconId::Plus, "Recently added", added, {ScreenId::Tracks, ListKind::RecentlyAdded, "Recently added"});
    row(list, IconId::Count, "Rescan library", -1, {ScreenId::Library, ListKind::Songs, nullptr});
    tick(0);
  }

  void tick(uint32_t) override {
    char b[64];
    if (MusicLib::scanning()) {
      snprintf(b, sizeof(b), "Scanning... %d files", MusicLib::scanned());
      lv_label_set_text(status_, b);
      lv_obj_clear_flag(status_, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(status_, LV_OBJ_FLAG_HIDDEN);
    }
    int skipped = MusicLib::skippedOverLimit();
    if (skipped > 0) {
      snprintf(b, sizeof(b), "Showing %d of %d files (the library holds %d).", MusicLib::count(),
               MusicLib::count() + skipped, MusicLib::kMaxTracks);
      lv_label_set_text(limit_, b);
      lv_obj_clear_flag(limit_, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(limit_, LV_OBJ_FLAG_HIDDEN);
    }
  }

private:
  struct Target {
    ScreenId id;
    ListKind list;
    const char *title; // nullptr = rescan
  };
  struct Slot {
    LibraryScreen *self;
    Target t;
  };
  Slot slots_[12] = {};
  int nSlots_ = 0;

  void go(ScreenId id, ListKind k, const char *title) { nav_->open(screenArgs(id, k, 0, title)); }

  static void fire(void *ud) {
    Slot *s = static_cast<Slot *>(ud);
    if (!s->t.title) {
      MusicLib::rescan();
      Toast::show(ToastKind::Info, "Rescanning the library");
      return;
    }
    s->self->go(s->t.id, s->t.list, s->t.title);
  }

  Slot *slot(const Target &t) {
    if (nSlots_ >= 12) return nullptr;
    slots_[nSlots_] = {this, t};
    return &slots_[nSlots_++];
  }

  void tile(lv_obj_t *grid, IconId icon, const char *title, const char *sub, const Target &t) {
    lv_obj_t *o = MStyle::tile(grid, icon, title, sub, fire, slot(t));
    lv_obj_set_width(o, 145);
  }

  lv_obj_t *row(lv_obj_t *parent, IconId icon, const char *title, int count, const Target &t) {
    Ui::RowOpts o;
    if (count >= 0) o.icon = icon;
    else o.symbol = LV_SYMBOL_REFRESH;
    o.accentIcon = true;
    char c[16] = "";
    if (count >= 0) snprintf(c, sizeof(c), "%d", count);
    o.right = count >= 0 ? c : nullptr;
    o.chevron = count >= 0;
    return Ui::listRow(parent, title, o, fire, slot(t));
  }

  lv_obj_t *status_ = nullptr, *limit_ = nullptr;
};

} // namespace

MusicScreen *newLibraryScreen() { return new (std::nothrow) LibraryScreen(); }
