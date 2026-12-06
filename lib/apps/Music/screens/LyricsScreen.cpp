// Lyrics: synced (.lrc) lyrics follow the song with the current line large
// and in the accent, kept in the middle; tap a line to jump there. Plain text
// scrolls; with none, a note says where a .lrc file goes. A small seek bar
// and the transport sit at the bottom.
#include <esp_heap_caps.h>
#include <new>
#include <stdio.h>
#include <string.h>

#include "AudioService.h"
#include "Music/MusicPlayer.h"
#include "Music/MusicStyle.h"
#include "MusicScreen.h"
#include "Theme.h"
#include "os_logic/lrc.h"

namespace {

constexpr int kMaxLines = 300;

class LyricsScreen : public MusicScreen {
public:
  ~LyricsScreen() override { release(); }

  void build(lv_obj_t *parent, const ScreenArgs &, MusicNav &nav) override {
    nav_ = &nav;
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    MStyle::topGlow(parent);
    lv_obj_t *h = MStyle::header(parent, "Lyrics", nullptr, true, [](void *ud) { static_cast<MusicNav *>(ud)->back(); }, &nav);
    sub_ = MStyle::headerSub(h);
    lv_label_set_long_mode(sub_, LV_LABEL_LONG_SCROLL_CIRCULAR);
    body_ = MusicUi::body(parent);
    lv_obj_set_flex_align(body_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(body_, 10, 0);
    lv_obj_t *foot = Ui::plain(parent);
    lv_obj_set_size(foot, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(foot, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(foot, 12, 0);
    lv_obj_set_style_pad_bottom(foot, 6, 0);
    seek_ = MusicUi::seekBar(foot, true);
    tr_ = MusicUi::transport(foot, 48);
    load();
  }

  void tick(uint32_t) override {
    int cur = MusicPlayer::radio() ? -1 : MusicPlayer::current();
    if (cur != track_ || MusicPlayer::radio() != radio_) {
      load();
      return;
    }
    MusicUi::updateSeek(seek_);
    MusicUi::updateTransport(tr_);
    if (!n_ || !labels_) return;
    int i = oslogic::lrcIndexAt(lines_, n_, AudioService::positionMs());
    if (i == shown_) return;
    if (shown_ >= 0 && shown_ < n_) highlight(shown_, false);
    shown_ = i;
    if (i >= 0) {
      highlight(i, true);
      lv_obj_update_layout(body_);
      lv_coord_t y = lv_obj_get_y(labels_[i]) + lv_obj_get_height(labels_[i]) / 2 - lv_obj_get_height(body_) / 2;
      lv_obj_scroll_to_y(body_, y < 0 ? 0 : y, LV_ANIM_ON);
    }
  }

  void onLyrics(int trackId, char *text, int kind) override {
    if (trackId != track_) {
      heap_caps_free(text);
      return;
    }
    release();
    text_ = text;
    lv_obj_clean(body_);
    shown_ = -1;
    if (kind == 1 && text_) {
      lines_ = static_cast<oslogic::LrcLine *>(heap_caps_malloc(sizeof(oslogic::LrcLine) * kMaxLines, MALLOC_CAP_SPIRAM));
      labels_ = static_cast<lv_obj_t **>(heap_caps_calloc(kMaxLines, sizeof(lv_obj_t *), MALLOC_CAP_SPIRAM));
      if (lines_ && labels_) n_ = oslogic::parseLrc(text_, strlen(text_), lines_, kMaxLines);
    }
    if (n_ > 0) {
      lv_obj_t *pad = Ui::plain(body_); // lets the first line reach the middle
      lv_obj_set_size(pad, 10, 80);
      for (int i = 0; i < n_; ++i) {
        char *s = text_ + lines_[i].off;
        s[lines_[i].len] = 0; // lines point into text_; each line ends at its own newline
        lv_obj_t *l = Ui::labelWrap(body_, s[0] ? s : "\xE2\x80\xA2", nullptr);
        lv_obj_set_width(l, lv_pct(100));
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_add_flag(l, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(l, (void *)(intptr_t)i);
        lv_obj_add_event_cb(
            l,
            [](lv_event_t *e) {
              auto *s = static_cast<LyricsScreen *>(lv_event_get_user_data(e));
              int k = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e));
              if (k >= 0 && k < s->n_) AudioService::seekMs(s->lines_[k].ms);
            },
            LV_EVENT_CLICKED, this);
        labels_[i] = l;
        highlight(i, false);
      }
      lv_obj_t *pad2 = Ui::plain(body_);
      lv_obj_set_size(pad2, 10, 120);
      return;
    }
    if (kind >= 0 && text_ && text_[0]) { // plain text (or an .lrc without time stamps)
      lv_obj_t *l = Ui::labelWrap(body_, text_, nullptr);
      lv_obj_set_width(l, lv_pct(100));
      lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
      lv_obj_set_style_text_line_space(l, 6, 0);
      return;
    }
    note("No lyrics for this song",
         "Put a .lrc file with the same name next to the song, or in /music/lyrics on the SD card.");
  }

  bool showsMiniPlayer() const override { return false; }

private:
  void load() {
    radio_ = MusicPlayer::radio();
    track_ = radio_ ? -1 : MusicPlayer::current();
    release();
    lv_obj_clean(body_);
    shown_ = -1;
    const MusicLib::Track *t = MusicLib::track(track_);
    if (radio_) {
      lv_label_set_text(sub_, "");
      note("Lyrics aren't available for radio", "");
      return;
    }
    if (!t) {
      lv_label_set_text(sub_, "");
      note("Nothing playing", "Play a song to see its lyrics.");
      return;
    }
    char s[140];
    snprintf(s, sizeof(s), "%s  \xE2\x80\xA2  %s", t->title, MusicLib::artistOf(*t));
    lv_label_set_text(sub_, s);
    Ui::label(body_, "Loading lyrics...", MStyle::sub());
    MusicWorker::loadLyrics(track_);
  }

  void note(const char *title, const char *text) {
    lv_obj_t *l = Ui::labelWrap(body_, title, nullptr);
    lv_obj_set_style_text_font(l, Theme::font16(), 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(l, lv_pct(100));
    if (text[0]) {
      lv_obj_t *t = Ui::labelWrap(body_, text, MStyle::sub());
      lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
      lv_obj_set_width(t, lv_pct(100));
    }
  }

  void highlight(int i, bool on) {
    lv_obj_t *l = labels_[i];
    if (!l) return;
    lv_obj_set_style_text_font(l, on ? Theme::font20() : Theme::font16(), 0);
    lv_obj_set_style_text_color(l, on ? Theme::pal().accent : Theme::pal().muted, 0);
  }

  void release() {
    heap_caps_free(text_);
    heap_caps_free(lines_);
    heap_caps_free(labels_);
    text_ = nullptr;
    lines_ = nullptr;
    labels_ = nullptr;
    n_ = 0;
  }

  lv_obj_t *body_ = nullptr, *sub_ = nullptr;
  MusicUi::SeekBar seek_{};
  MusicUi::Transport tr_{};
  char *text_ = nullptr;
  oslogic::LrcLine *lines_ = nullptr;
  lv_obj_t **labels_ = nullptr;
  int n_ = 0, shown_ = -1, track_ = -2;
  bool radio_ = false;
};

} // namespace

MusicScreen *newLyricsScreen() { return new (std::nothrow) LyricsScreen(); }
