// Now Playing: big cover (swipe left or the lyrics button -> Lyrics), title,
// artist, heart, format chip, a 32-bar spectrum (tap -> Visualizer), seek bar
// with -remaining, transport and volume. Radio: station, stream title, LIVE
// chip, a buffer meter in place of the seek bar and the stream's state.
#include <new>
#include <stdio.h>
#include <string.h>

#include "AudioService.h"
#include "MediaSession.h"
#include "Music/MusicPlayer.h"
#include "Music/MusicStyle.h"
#include "Music/RadioStore.h"
#include "MusicScreen.h"
#include "RadioStream.h"
#include "Settings.h"
#include "Theme.h"
#include "VectorIcons.h"

namespace {

constexpr int kCover = 180;

class NowPlayingScreen : public MusicScreen {
public:
  void build(lv_obj_t *parent, const ScreenArgs &, MusicNav &nav) override {
    nav_ = &nav;
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    MStyle::topGlow(parent);
    lv_obj_t *h = MStyle::header(parent, "Now Playing", nullptr, true,
                                 [](void *ud) { static_cast<MusicNav *>(ud)->back(); }, &nav);
    MStyle::iconButton(MStyle::headerActions(h), IconId::More, 40,
                       [](void *ud) { static_cast<NowPlayingScreen *>(ud)->menu(); }, this);
    lv_obj_t *body = MusicUi::body(parent);
    lv_obj_set_scroll_dir(body, LV_DIR_VER);
    lv_obj_set_flex_align(body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    cover_ = MStyle::cover(body, kCover);
    lv_obj_add_flag(cover_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(cover_, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(
        cover_,
        [](lv_event_t *e) {
          if (lv_indev_get_gesture_dir(lv_indev_get_act()) == LV_DIR_LEFT)
            static_cast<NowPlayingScreen *>(lv_event_get_user_data(e))->openLyrics();
        },
        LV_EVENT_GESTURE, this);

    // title + heart
    lv_obj_t *tr = Ui::plain(body);
    lv_obj_set_size(tr, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(tr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(tr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *col = Ui::plain(tr);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 2, 0);
    title_ = Ui::label(col, "", MStyle::title());
    lv_label_set_long_mode(title_, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_width(title_, lv_pct(100));
    sub_ = Ui::label(col, "", MStyle::sub());
    lv_label_set_long_mode(sub_, LV_LABEL_LONG_DOT);
    lv_obj_set_width(sub_, lv_pct(100));
    heart_ = MStyle::iconButton(tr, IconId::Heart, 44, [](void *ud) { static_cast<NowPlayingScreen *>(ud)->toggleFav(); },
                                this);

    // chips: LIVE (radio) + format
    lv_obj_t *chips = Ui::row(body, 6);
    lv_obj_set_width(chips, lv_pct(100));
    live_ = MStyle::chip(chips, "LIVE");
    lv_obj_set_style_text_color(live_, Theme::pal().error, 0);
    lv_obj_set_style_border_color(live_, Theme::pal().error, 0);
    fmt_ = MStyle::chip(chips, "");
    state_ = Ui::label(chips, "", MStyle::muted());
    lv_label_set_long_mode(state_, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(state_, 1);

    spec_ = MusicUi::spectrum(body, MusicUi::SpecStyle::Bars, Theme::pal().accent);
    lv_obj_set_size(spec_, lv_pct(100), 44);
    lv_obj_add_flag(spec_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        spec_, [](lv_event_t *e) { static_cast<MusicNav *>(lv_event_get_user_data(e))->open(screenArgs(ScreenId::Visualizer)); },
        LV_EVENT_CLICKED, &nav);

    seek_ = MusicUi::seekBar(body, true);
    buf_ = Ui::plain(body); // radio: buffer meter
    lv_obj_set_size(buf_, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(buf_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(buf_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(buf_, 8, 0);
    Ui::label(buf_, "Buffer", MStyle::muted());
    bufBar_ = lv_bar_create(buf_);
    lv_obj_set_flex_grow(bufBar_, 1);
    lv_obj_set_height(bufBar_, 6);
    lv_bar_set_range(bufBar_, 0, 100);
    lv_obj_set_style_bg_color(bufBar_, Theme::pal().divider, LV_PART_MAIN);
    lv_obj_set_style_bg_color(bufBar_, Theme::pal().accent, LV_PART_INDICATOR);
    bufPct_ = Ui::label(buf_, "0%", MStyle::muted());

    tr_ = MusicUi::transport(body, 64);

    // volume, lyrics, up next
    lv_obj_t *vr = Ui::plain(body);
    lv_obj_set_size(vr, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(vr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(vr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(vr, 6, 0);
    VectorIcons::create(vr, IconId::Speaker, 20, MStyle::iconText());
    vol_ = MStyle::slider(vr, 10);
    lv_obj_set_flex_grow(vol_, 1);
    lv_slider_set_range(vol_, 0, 100);
    lv_slider_set_value(vol_, AudioService::volume(), LV_ANIM_OFF);
    lv_obj_add_event_cb(
        vol_,
        [](lv_event_t *e) {
          lv_obj_t *s = lv_event_get_target(e);
          int v = lv_slider_get_value(s);
          if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) AudioService::setVolume((uint8_t)v);
          else if (lv_event_get_code(e) == LV_EVENT_RELEASED) Settings::update([v](SysSettings &st) { st.vol = (uint8_t)v; });
        },
        LV_EVENT_ALL, nullptr);
    lyricsBtn_ = MStyle::iconButton(vr, IconId::Lyrics, 40, [](void *ud) { static_cast<NowPlayingScreen *>(ud)->openLyrics(); },
                                    this);
    MStyle::iconButton(vr, IconId::Queue, 40,
                       [](void *ud) { static_cast<MusicNav *>(ud)->open(screenArgs(ScreenId::Queue)); }, &nav);
    resume();
    refresh(true);
  }

  void tick(uint32_t) override { refresh(false); }

  void onArt(int trackId, ArtSize s) override {
    if (s == ArtSize::Cover && !MusicPlayer::radio() && trackId == MusicPlayer::current())
      MusicWorker::show(cover_, trackId, ArtSize::Cover);
  }

  // a favourite or a rescan: redraw in place (rebuilding would restart the spectrum)
  void onLibraryChanged() override { refresh(true); }
  bool showsMiniPlayer() const override { return false; }
  void pause() override { stopSpectrum(); }
  void resume() override {
    if (specTimer_) return;
    AudioService::spectrumEnable(true);
    specTimer_ = lv_timer_create([](lv_timer_t *t) { MusicUi::spectrumUpdate(static_cast<lv_obj_t *>(t->user_data)); }, 33,
                                 spec_);
  }
  void destroy() override { stopSpectrum(); }

private:
  void stopSpectrum() {
    if (!specTimer_) return;
    lv_timer_del(specTimer_);
    specTimer_ = nullptr;
    AudioService::spectrumEnable(false);
  }

  static void setHidden(lv_obj_t *o, bool hidden) {
    if (hidden) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
  }

  void refresh(bool force) {
    bool radio = MusicPlayer::radio();
    int cur = MusicPlayer::current();
    if (!radio && cur < 0) { // stopped: say so; back or a song from the lists leaves
      if (force || cur_ != cur) {
        cur_ = cur;
        radio_ = false;
        lv_label_set_text(title_, "Nothing playing");
        lv_label_set_text(sub_, "");
        lv_label_set_text(state_, "");
        setHidden(fmt_, true);
        setHidden(live_, true);
        setHidden(buf_, true);
        MusicWorker::show(cover_, -1, ArtSize::Cover);
        paintFav();
      }
      MusicUi::updateSeek(seek_);
      MusicUi::updateTransport(tr_);
      return;
    }
    uint32_t mg = MediaSession::generation(), rg = radio ? RadioStream::generation() : 0;
    if (force || mg != mgen_ || rg != rgen_ || radio != radio_ || cur != cur_) {
      bool coverChanged = force || radio != radio_ || cur != cur_;
      mgen_ = mg;
      rgen_ = rg;
      radio_ = radio;
      cur_ = cur;
      MediaSession::Info i = MediaSession::info();
      lv_label_set_text(title_, i.title);
      char f[40] = "";
      if (radio) {
        // a song plays: the station under it; else the station is the title and the state shows below
        const oslogic::Station *st = MusicPlayer::currentStation();
        lv_label_set_text(sub_, st && strcmp(i.title, st->name) != 0 ? st->name : "Live radio");
        MusicUi::radioFormat(f, sizeof(f));
        lv_label_set_text(state_, radioState());
      } else {
        lv_label_set_text(sub_, i.sub);
        const MusicLib::Track *t = MusicLib::track(cur);
        if (t) MusicUi::formatLine(*t, f, sizeof(f));
        lv_label_set_text(state_, "");
      }
      lv_label_set_text(fmt_, f);
      setHidden(fmt_, !f[0]);
      setHidden(live_, !radio);
      setHidden(seek_.row, radio);
      setHidden(buf_, !radio);
      setHidden(lyricsBtn_, radio);
      if (coverChanged) MusicWorker::show(cover_, radio ? -1 : cur, ArtSize::Cover);
      paintFav();
    }
    if (radio) {
      int p = RadioStream::bufferPct();
      if (p != bufShown_) {
        bufShown_ = p;
        lv_bar_set_value(bufBar_, p, LV_ANIM_OFF);
        char b[8];
        snprintf(b, sizeof(b), "%d%%", p);
        lv_label_set_text(bufPct_, b);
      }
    } else {
      MusicUi::updateSeek(seek_);
    }
    MusicUi::updateTransport(tr_);
    if (!lv_obj_has_state(vol_, LV_STATE_PRESSED) && lv_slider_get_value(vol_) != AudioService::volume())
      lv_slider_set_value(vol_, AudioService::volume(), LV_ANIM_OFF);
  }

  static const char *radioState() {
    switch (RadioStream::state()) {
    case RadioStream::State::Connecting: return "Connecting...";
    case RadioStream::State::Buffering: return "Buffering...";
    case RadioStream::State::Reconnecting: return "Reconnecting...";
    case RadioStream::State::Error: return RadioStream::errorText();
    case RadioStream::State::Idle: return "Stopped";
    case RadioStream::State::Playing: break;
    }
    return "";
  }

  void paintFav() {
    const MusicLib::Track *t = MusicLib::track(cur_);
    const oslogic::Station *st = MusicPlayer::currentStation();
    bool on = radio_ ? st && st->fav : t && t->fav;
    MStyle::setIcon(heart_, on ? IconId::HeartFilled : IconId::Heart);
    MStyle::setActive(heart_, on);
  }

  void toggleFav() {
    if (radio_) { // heart = save the station (favourites are pinned on the Radio screen)
      const oslogic::Station *st = MusicPlayer::currentStation();
      if (st) RadioStore::setFav(MusicPlayer::station(), !st->fav);
      paintFav();
      return;
    }
    const MusicLib::Track *t = MusicLib::track(cur_);
    if (!t) return;
    MusicLib::setFav(cur_, !t->fav);
    paintFav();
  }

  void openLyrics() {
    if (!radio_) nav_->open(screenArgs(ScreenId::Lyrics));
  }

  void menu() {
    if (!radio_) {
      MusicUi::trackMenu(cur_, *nav_, true);
      return;
    }
    static const char *const items[] = {"Stations", "Stream info", "Sleep timer"};
    Ui::actionSheet("Radio", items, 3,
                    [](void *ud, int k) {
                      MusicNav *n = static_cast<MusicNav *>(ud);
                      if (k == 0) n->open(screenArgs(ScreenId::Radio));
                      else if (k == 1) n->open(screenArgs(ScreenId::FileInfo, ListKind::Songs, -1));
                      else if (k == 2) n->open(screenArgs(ScreenId::Sleep));
                    },
                    nav_);
  }

  lv_obj_t *cover_ = nullptr, *title_ = nullptr, *sub_ = nullptr, *heart_ = nullptr, *live_ = nullptr, *fmt_ = nullptr;
  lv_obj_t *state_ = nullptr, *spec_ = nullptr, *buf_ = nullptr, *bufBar_ = nullptr, *bufPct_ = nullptr;
  lv_obj_t *vol_ = nullptr, *lyricsBtn_ = nullptr;
  lv_timer_t *specTimer_ = nullptr;
  MusicUi::SeekBar seek_{};
  MusicUi::Transport tr_{};
  uint32_t mgen_ = 0, rgen_ = 0;
  bool radio_ = false;
  int cur_ = -2;
  int bufShown_ = -1;
};

} // namespace

MusicScreen *newNowPlayingScreen() { return new (std::nothrow) NowPlayingScreen(); }
