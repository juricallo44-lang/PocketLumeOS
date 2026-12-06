// Playlists: Favourites and Recently played pinned at the top, then the
// user's playlists with their counts; a round + button floats above the mini
// player; each playlist's menu offers Play, Shuffle, Rename and Delete.
#include <esp_heap_caps.h>
#include <new>
#include <stdio.h>
#include <string.h>

#include "AppKit.h"
#include "Music/MusicPlayer.h"
#include "Music/MusicStyle.h"
#include "MusicScreen.h"
#include "Theme.h"
#include "Toast.h"
#include "VectorIcons.h"

namespace {

class PlaylistsScreen : public MusicScreen {
public:
  void build(lv_obj_t *parent, const ScreenArgs &, MusicNav &nav) override {
    nav_ = &nav;
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    MStyle::topGlow(parent);
    int n = MusicLib::playlistCount();
    lv_obj_t *h = MStyle::header(parent, "Playlists", nullptr, true, [](void *ud) { static_cast<MusicNav *>(ud)->back(); },
                                 &nav);
    char s[24];
    snprintf(s, sizeof(s), "%d %s", n, n == 1 ? "playlist" : "playlists");
    lv_label_set_text(MStyle::headerSub(h), s);
    lv_obj_t *body = MusicUi::body(parent);

    uint16_t *tmp = static_cast<uint16_t *>(heap_caps_malloc(sizeof(uint16_t) * MusicLib::kMaxTracks, MALLOC_CAP_SPIRAM));
    int favs = tmp ? MusicLib::favorites(tmp, MusicLib::kMaxTracks) : 0;
    int recent = tmp ? MusicLib::recent(tmp, MusicLib::kMaxTracks) : 0;
    heap_caps_free(tmp);

    lv_obj_t *pinned = MStyle::card(body);
    lv_obj_set_flex_flow(pinned, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_ver(pinned, 4, 0);
    pinnedRow(pinned, IconId::Heart, "Favourites", favs, ListKind::Favourites);
    pinnedRow(pinned, IconId::Clock, "Recently played", recent, ListKind::Recent);

    if (!n) {
      Ui::emptyState(body, IconId::Playlist, "No playlists yet. Tap + to make one, then add songs from any song's menu.");
    } else {
      Ui::sectionTitle(body, "Your playlists");
      for (int i = 0; i < n && i < MusicLib::kMaxPlaylists; ++i) playlistRow(body, i);
    }
    lv_obj_t *pad = Ui::plain(body); // room under the last row for the + button
    lv_obj_set_size(pad, 10, 60);

    lv_obj_t *add = lv_btn_create(parent);
    lv_obj_remove_style_all(add);
    lv_obj_add_flag(add, LV_OBJ_FLAG_FLOATING);
    lv_obj_set_size(add, 56, 56);
    lv_obj_set_style_radius(add, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(add, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(add, Theme::pal().accent, 0);
    lv_obj_set_style_shadow_color(add, Theme::pal().accent, 0);
    lv_obj_set_style_shadow_width(add, Theme::pal().dark ? 18 : 6, 0);
    lv_obj_set_style_shadow_opa(add, LV_OPA_50, 0);
    lv_obj_add_style(add, Theme::btnPressed(), LV_STATE_PRESSED);
    lv_obj_align(add, LV_ALIGN_BOTTOM_RIGHT, -14, -10);
    lv_obj_t *ic = VectorIcons::create(add, IconId::Plus, 26, Theme::iconInk());
    lv_obj_center(ic);
    lv_obj_add_event_cb(add, [](lv_event_t *e) { static_cast<PlaylistsScreen *>(lv_event_get_user_data(e))->create(); },
                        LV_EVENT_CLICKED, this);
  }

private:
  struct Pin {
    MusicNav *nav;
    ListKind kind;
    const char *title;
  };
  Pin pins_[2] = {};
  int nPins_ = 0;
  struct Item {
    PlaylistsScreen *self;
    int index;
  };
  Item items_[MusicLib::kMaxPlaylists] = {};
  int menuFor_ = -1;

  void pinnedRow(lv_obj_t *parent, IconId icon, const char *title, int count, ListKind k) {
    Pin *p = &pins_[nPins_++];
    *p = {nav_, k, title};
    Ui::RowOpts o;
    o.icon = icon;
    o.accentIcon = true;
    char c[12];
    snprintf(c, sizeof(c), "%d", count);
    o.right = c;
    o.chevron = true;
    Ui::listRow(parent, title, o,
                [](void *ud) {
                  Pin *x = static_cast<Pin *>(ud);
                  x->nav->open(screenArgs(ScreenId::Tracks, x->kind, 0, x->title));
                },
                p);
  }

  void playlistRow(lv_obj_t *parent, int i) {
    items_[i] = {this, i};
    char sub[32];
    int c = MusicLib::playlistSize(i);
    snprintf(sub, sizeof(sub), "%d %s", c, c == 1 ? "song" : "songs");
    lv_obj_t *card = MStyle::card(parent);
    lv_obj_set_style_pad_ver(card, 2, 0);
    Ui::RowOpts o;
    o.icon = IconId::Playlist;
    o.accentIcon = true;
    o.subtitle = sub;
    lv_obj_t *r = Ui::listRow(card, MusicLib::playlistName(i), o,
                              [](void *ud) {
                                Item *x = static_cast<Item *>(ud);
                                x->self->nav_->open(screenArgs(ScreenId::Tracks, ListKind::Playlist, x->index,
                                                               MusicLib::playlistName(x->index)));
                              },
                              &items_[i]);
    lv_obj_add_event_cb(
        r,
        [](lv_event_t *e) {
          lv_indev_wait_release(lv_indev_get_act());
          Item *x = static_cast<Item *>(lv_event_get_user_data(e));
          x->self->menu(x->index);
        },
        LV_EVENT_LONG_PRESSED, &items_[i]);
    lv_obj_t *more = VectorIcons::create(r, IconId::More, 20, MStyle::iconText());
    lv_obj_add_flag(more, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(more, 12);
    lv_obj_add_event_cb(
        more,
        [](lv_event_t *e) {
          Item *x = static_cast<Item *>(lv_event_get_user_data(e));
          x->self->menu(x->index);
        },
        LV_EVENT_CLICKED, &items_[i]);
  }

  void create() {
    Ui::prompt("New playlist", "", "Create",
               [](void *ud, const char *name) {
                 if (MusicLib::playlistCreate(name) < 0) {
                   Toast::show(ToastKind::Error, name[0] ? "Too many playlists" : "Enter a name");
                   return;
                 }
                 static_cast<PlaylistsScreen *>(ud)->nav_->reload();
               },
               this);
  }

  void play(int i, bool shuffle) {
    uint16_t *ids = static_cast<uint16_t *>(heap_caps_malloc(sizeof(uint16_t) * MusicLib::kMaxPlaylistTracks, MALLOC_CAP_SPIRAM));
    if (!ids) return;
    int n = MusicLib::playlistTracks(i, ids, MusicLib::kMaxPlaylistTracks);
    if (n) {
      MusicPlayer::playIds(ids, n, shuffle ? (int)Kit::randBelow((uint32_t)n) : 0, shuffle);
      MusicUi::openNowPlaying(*nav_);
    } else {
      Toast::show(ToastKind::Info, "This playlist is empty");
    }
    heap_caps_free(ids);
  }

  void menu(int i) {
    menuFor_ = i;
    static const char *const items[] = {"Play", "Shuffle", "Rename", "Delete"};
    Ui::actionSheet(MusicLib::playlistName(i), items, 4,
                    [](void *ud, int k) {
                      auto *s = static_cast<PlaylistsScreen *>(ud);
                      int p = s->menuFor_;
                      if (p < 0 || p >= MusicLib::playlistCount()) return;
                      if (k == 0 || k == 1) {
                        s->play(p, k == 1);
                      } else if (k == 2) {
                        Ui::prompt("Rename playlist", MusicLib::playlistName(p), "Rename",
                                   [](void *u, const char *name) {
                                     auto *x = static_cast<PlaylistsScreen *>(u);
                                     if (MusicLib::playlistRename(x->menuFor_, name)) x->nav_->reload();
                                     else Toast::show(ToastKind::Error, "Enter a name");
                                   },
                                   s);
                      } else if (k == 3) {
                        Ui::confirm("Delete playlist", "Delete this playlist? The songs stay on the device.", "Delete",
                                    [](void *u) {
                                      auto *x = static_cast<PlaylistsScreen *>(u);
                                      MusicLib::playlistDelete(x->menuFor_);
                                      x->nav_->reload();
                                    },
                                    s, true);
                      }
                    },
                    this);
  }
};

} // namespace

MusicScreen *newPlaylistsScreen() { return new (std::nothrow) PlaylistsScreen(); }
