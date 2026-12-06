// Home: the Now Playing card (cover, title, format, seek, transport) or, before
// anything has played, Play all / Shuffle all; then tiles for every part of the app.
#include <esp_heap_caps.h>
#include <new>
#include <stdio.h>

#include "AppKit.h"
#include "MediaSession.h"
#include "Music/MusicPlayer.h"
#include "Music/MusicStyle.h"
#include "MusicScreen.h"
#include "Theme.h"

namespace {

class HomeScreen : public MusicScreen {
public:
  void build(lv_obj_t *parent, const ScreenArgs &, MusicNav &nav) override {
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_t *h = MStyle::header(parent, "Music", nullptr, false, nullptr, nullptr);
    MStyle::iconButton(MStyle::headerActions(h), IconId::Search, 40,
                       [](void *ud) {
                         static_cast<MusicNav *>(ud)->open(screenArgs(ScreenId::Tracks, ListKind::Search, 0, "Search"));
                       },
                       &nav);
    lv_obj_t *body = MusicUi::body(parent);

    // ---- Now Playing card
    lv_obj_t *card = MStyle::card(body);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, 6, 0);
    lv_obj_t *cap = Ui::label(card, LV_SYMBOL_PLAY "  Now Playing", MStyle::muted());
    lv_obj_set_style_text_color(cap, Theme::pal().accent, 0);

    playing_ = Ui::plain(card);
    lv_obj_set_size(playing_, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(playing_, LV_FLEX_FLOW_COLUMN);
    lv_obj_t *top = Ui::plain(playing_);
    lv_obj_set_size(top, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(top, 10, 0);
    cover_ = MStyle::cover(top, 96);
    lv_obj_add_flag(cover_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        cover_, [](lv_event_t *e) { MusicUi::openNowPlaying(*static_cast<MusicNav *>(lv_event_get_user_data(e))); },
        LV_EVENT_CLICKED, &nav);
    lv_obj_t *col = Ui::plain(top);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 4, 0);
    title_ = Ui::label(col, "", nullptr);
    lv_obj_set_style_text_font(title_, Theme::font16(), 0);
    lv_label_set_long_mode(title_, LV_LABEL_LONG_DOT);
    lv_obj_set_width(title_, lv_pct(100));
    sub_ = Ui::label(col, "", MStyle::sub());
    lv_label_set_long_mode(sub_, LV_LABEL_LONG_DOT);
    lv_obj_set_width(sub_, lv_pct(100));
    fmt_ = MStyle::chip(col, "");
    seek_ = MusicUi::seekBar(playing_, false);
    tr_ = MusicUi::transport(playing_, 56);

    idle_ = Ui::plain(card);
    lv_obj_set_size(idle_, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(idle_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(idle_, 8, 0);
    char n[64];
    if (MusicLib::count()) snprintf(n, sizeof(n), "%d songs ready to play", MusicLib::count());
    else snprintf(n, sizeof(n), "No music yet. Copy MP3, AAC or WAV files to the SD card.");
    Ui::labelWrap(idle_, n, MStyle::sub());
    lv_obj_t *br = Ui::row(idle_, 8);
    lv_obj_t *pa = Ui::button(br, LV_SYMBOL_PLAY " Play all", true, [](void *ud) { playAll(ud, false); }, &nav);
    lv_obj_set_flex_grow(pa, 1);
    lv_obj_t *sa = Ui::button(br, LV_SYMBOL_SHUFFLE " Shuffle all", false, [](void *ud) { playAll(ud, true); }, &nav);
    lv_obj_set_flex_grow(sa, 1);

    status_ = Ui::label(body, "", MStyle::muted());

    // ---- tiles, two per row
    lv_obj_t *grid = Ui::plain(body);
    lv_obj_set_size(grid, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(grid, 8, 0);
    lv_obj_set_style_pad_column(grid, 8, 0);
    char songs[24], lists[24];
    snprintf(songs, sizeof(songs), "%d songs", MusicLib::count());
    snprintf(lists, sizeof(lists), "%d playlists", MusicLib::playlistCount());
    tile(grid, IconId::Disc, "Library", songs, ScreenId::Library, nav);
    tile(grid, IconId::Playlist, "Playlists", lists, ScreenId::Playlists, nav);
    tile(grid, IconId::Radio, "Radio", "Internet radio", ScreenId::Radio, nav);
    tile(grid, IconId::Sliders, "Equalizer", "7 bands, effects", ScreenId::Equalizer, nav);
    tile(grid, IconId::Visualizer, "Visualizer", "Spectrum", ScreenId::Visualizer, nav);
    sleepTile_ = tile(grid, IconId::Timer, "Sleep", "Off", ScreenId::Sleep, nav);
    tile(grid, IconId::Mic, "Recorder", "Voice memos", ScreenId::Recorder, nav);
    tile(grid, IconId::Game2048, "Chiptune", "Songs, sequencer", ScreenId::Chiptune, nav);
    tick(0);
  }

  void tick(uint32_t nowMs) override {
    bool has = MusicPlayer::current() >= 0 || MusicPlayer::radio();
    setHidden(playing_, !has);
    setHidden(idle_, has);
    if (has) {
      uint32_t gen = MediaSession::generation();
      if (gen != gen_) {
        gen_ = gen;
        MediaSession::Info i = MediaSession::info();
        lv_label_set_text(title_, i.title);
        lv_label_set_text(sub_, i.sub);
        char f[40] = "";
        const MusicLib::Track *t = MusicLib::track(MusicPlayer::current());
        if (MusicPlayer::radio()) MusicUi::radioFormat(f, sizeof(f));
        else if (t) MusicUi::formatLine(*t, f, sizeof(f));
        lv_label_set_text(fmt_, f);
        setHidden(fmt_, !f[0]);
        setHidden(seek_.row, MusicPlayer::radio());
        MusicWorker::show(cover_, MusicPlayer::radio() ? -1 : MusicPlayer::current(), ArtSize::Media);
      }
      MusicUi::updateSeek(seek_);
      MusicUi::updateTransport(tr_);
    }
    if (MusicLib::scanning()) {
      char s[48];
      snprintf(s, sizeof(s), "Scanning for music... %d files", MusicLib::scanned());
      lv_label_set_text(status_, s);
      setHidden(status_, false);
    } else {
      setHidden(status_, true);
    }
    if ((int32_t)(nowMs - lastSleep_) >= 1000 || !nowMs) {
      lastSleep_ = nowMs;
      char s[24];
      if (MusicPlayer::sleepEndOfTrack()) snprintf(s, sizeof(s), "End of track");
      else if (MusicPlayer::sleepOn()) snprintf(s, sizeof(s), "%lu min left", (unsigned long)((MusicPlayer::sleepLeftMs() + 59999) / 60000));
      else snprintf(s, sizeof(s), "Off");
      lv_obj_t *l = MStyle::tileSub(sleepTile_);
      if (l) {
        lv_label_set_text(l, s);
        lv_obj_clear_flag(l, LV_OBJ_FLAG_HIDDEN);
      }
    }
  }

  void onArt(int trackId, ArtSize s) override {
    if (s == ArtSize::Media && trackId == MusicPlayer::current() && !MusicPlayer::radio())
      MusicWorker::show(cover_, trackId, ArtSize::Media);
  }

  bool showsMiniPlayer() const override { return false; }

private:
  lv_obj_t *playing_ = nullptr, *idle_ = nullptr, *cover_ = nullptr, *title_ = nullptr, *sub_ = nullptr;
  lv_obj_t *fmt_ = nullptr, *status_ = nullptr, *sleepTile_ = nullptr;
  MusicUi::Transport tr_{};
  MusicUi::SeekBar seek_{};
  uint32_t gen_ = 0;
  uint32_t lastSleep_ = 0;

  struct TileTarget {
    MusicNav *nav;
    ScreenId id;
  };
  TileTarget targets_[8] = {};
  int nTargets_ = 0;

  static void setHidden(lv_obj_t *o, bool hide) {
    if (hide == lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
    if (hide) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
  }

  lv_obj_t *tile(lv_obj_t *grid, IconId icon, const char *title, const char *sub, ScreenId id, MusicNav &nav) {
    TileTarget *t = nTargets_ < 8 ? &targets_[nTargets_++] : nullptr;
    if (t) *t = {&nav, id};
    lv_obj_t *o = MStyle::tile(grid, icon, title, sub,
                               [](void *ud) {
                                 TileTarget *x = static_cast<TileTarget *>(ud);
                                 x->nav->open(screenArgs(x->id));
                               },
                               t);
    lv_obj_set_width(o, 145);
    return o;
  }

  static void playAll(void *ud, bool shuffle) {
    int n = MusicLib::count();
    if (!n) return;
    uint16_t *ids = static_cast<uint16_t *>(heap_caps_malloc(sizeof(uint16_t) * (size_t)n, MALLOC_CAP_SPIRAM));
    if (!ids) return;
    for (int i = 0; i < n; ++i) ids[i] = (uint16_t)i;
    MusicPlayer::playIds(ids, n, shuffle ? (int)Kit::randBelow((uint32_t)n) : 0, shuffle);
    heap_caps_free(ids);
    MusicUi::openNowPlaying(*static_cast<MusicNav *>(ud));
  }
};

} // namespace

MusicScreen *newHomeScreen() { return new (std::nothrow) HomeScreen(); }
