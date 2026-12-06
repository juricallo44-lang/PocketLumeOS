// Track actions shared by Now Playing and the lists: the song menu, Add to
// playlist (with New playlist...), and the spectrum view.
#include <string.h>

#include "AudioService.h"
#include "Music/MusicPlayer.h"
#include "Music/MusicStyle.h"
#include "MusicScreen.h"
#include "Theme.h"
#include "Toast.h"
#include "os_logic/musicscan.h"

namespace {

// one action sheet is open at a time
struct MenuState {
  int id;
  MusicNav *nav;
  int playlist; // remove-from-playlist: playlist index, -1 = not offered
  int pos;      // its position in that playlist
  Ui::Cb changed;
  void *changedUd;
  int map[10];  // sheet row -> action
  const char *items[10];
  const char *lists[MusicLib::kMaxPlaylists + 1];
};
MenuState s_m;

enum Action { PlayNext, AddQueue, AddPlaylist, GoAlbum, GoArtist, Info, EditTags, RemoveFromPlaylist, UpNext, Sleep };

void addItem(int &n, Action a, const char *text) {
  s_m.map[n] = a;
  s_m.items[n] = text;
  ++n;
}

void runAction(void *, int k) {
  if (k < 0 || k >= 10) return;
  const MusicLib::Track *t = MusicLib::track(s_m.id);
  if (!t) return;
  MusicNav *nav = s_m.nav;
  switch ((Action)s_m.map[k]) {
  case PlayNext:
    MusicPlayer::playNext(s_m.id);
    Toast::show(ToastKind::Success, "Plays next");
    break;
  case AddQueue:
    MusicPlayer::addToQueue(s_m.id);
    Toast::show(ToastKind::Success, "Added to Up Next");
    break;
  case AddPlaylist: MusicUi::addToPlaylist(s_m.id); break;
  case GoAlbum: nav->open(screenArgs(ScreenId::Tracks, ListKind::Album, s_m.id, MusicLib::albumOf(*t))); break;
  case GoArtist: nav->open(screenArgs(ScreenId::Artist, ListKind::Artist, s_m.id, MusicLib::artistOf(*t))); break;
  case Info: nav->open(screenArgs(ScreenId::FileInfo, ListKind::Songs, s_m.id)); break;
  case EditTags: nav->open(screenArgs(ScreenId::TagEditor, ListKind::Songs, s_m.id)); break;
  case RemoveFromPlaylist:
    if (MusicLib::playlistRemoveAt(s_m.playlist, s_m.pos)) {
      Toast::show(ToastKind::Success, "Removed from playlist");
      if (s_m.changed) s_m.changed(s_m.changedUd);
    }
    break;
  case UpNext: nav->open(screenArgs(ScreenId::Queue)); break;
  case Sleep: nav->open(screenArgs(ScreenId::Sleep)); break;
  }
}

} // namespace

namespace MusicUi {

void trackMenu(int id, MusicNav &nav, bool nowPlaying, int playlist, int pos, Ui::Cb changed, void *changedUd) {
  const MusicLib::Track *t = MusicLib::track(id);
  if (!t) return;
  s_m.id = id;
  s_m.nav = &nav;
  s_m.playlist = playlist;
  s_m.pos = pos;
  s_m.changed = changed;
  s_m.changedUd = changedUd;
  int n = 0;
  if (nowPlaying) {
    addItem(n, UpNext, "Up Next");
  } else {
    addItem(n, PlayNext, "Play next");
    addItem(n, AddQueue, "Add to queue");
  }
  addItem(n, AddPlaylist, "Add to playlist");
  if (playlist >= 0) addItem(n, RemoveFromPlaylist, "Remove from playlist");
  addItem(n, Info, "File info");
  if ((oslogic::MusicExt)t->codec == oslogic::MusicExt::Mp3) addItem(n, EditTags, "Edit tags");
  if (nowPlaying) addItem(n, Sleep, "Sleep timer");
  addItem(n, GoAlbum, "Go to album");
  addItem(n, GoArtist, "Go to artist");
  Ui::actionSheet(t->title, s_m.items, n, runAction, nullptr);
}

void addToPlaylist(int id) {
  s_m.id = id;
  int n = MusicLib::playlistCount();
  for (int i = 0; i < n; ++i) s_m.lists[i] = MusicLib::playlistName(i);
  s_m.lists[n] = "New playlist...";
  Ui::actionSheet("Add to playlist", s_m.lists, n + 1,
                  [](void *, int k) {
                    if (k < MusicLib::playlistCount()) {
                      if (MusicLib::playlistAdd(k, s_m.id)) Toast::show(ToastKind::Success, "Added to playlist");
                      else Toast::show(ToastKind::Error, "The playlist is full");
                      return;
                    }
                    Ui::prompt("New playlist", "", "Create",
                               [](void *, const char *name) {
                                 int p = MusicLib::playlistCreate(name);
                                 if (p < 0) {
                                   Toast::show(ToastKind::Error, name[0] ? "Too many playlists" : "Enter a name");
                                   return;
                                 }
                                 if (s_m.id >= 0) MusicLib::playlistAdd(p, s_m.id);
                                 Toast::show(ToastKind::Success, "Playlist created");
                               },
                               nullptr);
                  },
                  nullptr);
}

// ---------------------------------------------------------------- spectrum view
namespace {
struct Spec {
  uint8_t bands[oslogic::kSpecBands];
  uint8_t peaks[oslogic::kSpecBands];
  SpecStyle style;
  lv_color_t color;
};

void drawSpec(lv_event_t *e) {
  lv_obj_t *o = lv_event_get_target(e);
  Spec *s = static_cast<Spec *>(lv_obj_get_user_data(o));
  if (!s) return;
  lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
  lv_area_t a;
  lv_obj_get_content_coords(o, &a);
  int w = lv_area_get_width(&a), h = lv_area_get_height(&a);
  const int n = oslogic::kSpecBands;
  lv_draw_rect_dsc_t rd;
  lv_draw_rect_dsc_init(&rd);
  rd.bg_color = s->color;
  rd.bg_grad.dir = LV_GRAD_DIR_VER;
  rd.bg_grad.stops_count = 2;
  rd.bg_grad.stops[0].color = s->color;
  rd.bg_grad.stops[0].frac = 0;
  rd.bg_grad.stops[1].color = lv_color_mix(s->color, Theme::pal().bg, 110);
  rd.bg_grad.stops[1].frac = 255;
  rd.radius = 2;
  lv_draw_line_dsc_t ld;
  lv_draw_line_dsc_init(&ld);
  ld.color = s->color;
  ld.width = 2;
  ld.round_start = ld.round_end = 1;
  switch (s->style) {
  case SpecStyle::Bars:
  case SpecStyle::Mirror: {
    int gap = w >= 8 * n ? 3 : 2;
    int bw = (w - gap * (n - 1)) / n;
    if (bw < 1) bw = 1;
    int x = a.x1 + (w - (bw * n + gap * (n - 1))) / 2;
    int mid = a.y1 + h / 2;
    for (int i = 0; i < n; ++i, x += bw + gap) {
      int v = s->bands[i];
      lv_area_t r;
      r.x1 = x;
      r.x2 = x + bw - 1;
      if (s->style == SpecStyle::Bars) {
        int bh = 2 + v * (h - 2) / 255;
        r.y2 = a.y2;
        r.y1 = a.y2 - bh + 1;
      } else {
        int bh = 1 + v * (h / 2 - 1) / 255;
        r.y1 = mid - bh;
        r.y2 = mid + bh;
      }
      lv_draw_rect(ctx, &rd, &r);
      if (s->style == SpecStyle::Bars && s->peaks[i] > 4) { // falling peak caps
        int py = a.y2 - (2 + s->peaks[i] * (h - 2) / 255);
        lv_area_t c = {(lv_coord_t)x, (lv_coord_t)py, (lv_coord_t)(x + bw - 1), (lv_coord_t)(py + 1)};
        lv_draw_rect_dsc_t cd;
        lv_draw_rect_dsc_init(&cd);
        cd.bg_color = Theme::pal().text;
        cd.bg_opa = LV_OPA_80;
        lv_draw_rect(ctx, &cd, &c);
      }
    }
    break;
  }
  case SpecStyle::Circle: {
    int cx = a.x1 + w / 2, cy = a.y1 + h / 2;
    int r0 = (w < h ? w : h) / 4;
    int rmax = (w < h ? w : h) / 2 - 2;
    for (int i = 0; i < 2 * n; ++i) { // the bands twice round the circle, mirrored
      int b = i < n ? i : 2 * n - 1 - i;
      float ang = (float)i * 6.2831853f / (2 * n) - 1.5707963f;
      float c = lv_trigo_cos((int16_t)(ang * 57.29578f)) / 32768.0f;
      float sn = lv_trigo_sin((int16_t)(ang * 57.29578f)) / 32768.0f;
      int len = r0 + s->bands[b] * (rmax - r0) / 255;
      lv_point_t p1 = {(lv_coord_t)(cx + c * r0), (lv_coord_t)(cy + sn * r0)};
      lv_point_t p2 = {(lv_coord_t)(cx + c * len), (lv_coord_t)(cy + sn * len)};
      ld.width = 3;
      lv_draw_line(ctx, &ld, &p1, &p2);
    }
    break;
  }
  case SpecStyle::Wave: {
    int mid = a.y1 + h / 2;
    lv_point_t prev = {(lv_coord_t)a.x1, (lv_coord_t)mid};
    for (int i = 0; i < n; ++i) {
      int x = a.x1 + (i + 1) * (w - 1) / n;
      int amp = s->bands[i] * (h / 2 - 2) / 255;
      lv_point_t p = {(lv_coord_t)x, (lv_coord_t)(mid + ((i & 1) ? amp : -amp))};
      lv_draw_line(ctx, &ld, &prev, &p);
      prev = p;
    }
    break;
  }
  }
}
} // namespace

lv_obj_t *spectrum(lv_obj_t *parent, SpecStyle style, lv_color_t color) {
  lv_obj_t *o = Ui::plain(parent);
  Spec *s = static_cast<Spec *>(lv_mem_alloc(sizeof(Spec)));
  if (s) {
    memset(s, 0, sizeof(Spec));
    s->style = style;
    s->color = color;
    lv_obj_set_user_data(o, s);
    lv_obj_add_event_cb(o, drawSpec, LV_EVENT_DRAW_MAIN, nullptr);
    lv_obj_add_event_cb(
        o, [](lv_event_t *e) { lv_mem_free(lv_obj_get_user_data(lv_event_get_target(e))); }, LV_EVENT_DELETE,
        nullptr);
  }
  return o;
}

void spectrumSet(lv_obj_t *o, SpecStyle style, lv_color_t color) {
  Spec *s = o ? static_cast<Spec *>(lv_obj_get_user_data(o)) : nullptr;
  if (!s) return;
  s->style = style;
  s->color = color;
  lv_obj_invalidate(o);
}

void spectrumUpdate(lv_obj_t *o) {
  Spec *s = o ? static_cast<Spec *>(lv_obj_get_user_data(o)) : nullptr;
  if (!s) return;
  uint8_t b[oslogic::kSpecBands];
  if (!AudioService::spectrumBands(b) || !MusicPlayer::playing()) memset(b, 0, sizeof(b));
  bool changed = false;
  for (int i = 0; i < oslogic::kSpecBands; ++i) {
    uint8_t pk = s->peaks[i] > 6 ? (uint8_t)(s->peaks[i] - 6) : 0;
    if (b[i] > pk) pk = b[i];
    if (b[i] != s->bands[i] || pk != s->peaks[i]) changed = true;
    s->bands[i] = b[i];
    s->peaks[i] = pk;
  }
  if (changed) lv_obj_invalidate(o);
}

} // namespace MusicUi
