// Chiptune: the built-in 4-voice songs and a 16-step, 4-voice sequencer
// (pattern saved in NVS music/pat), restyled from the old Music app.
#include <math.h>
#include <new>
#include <string.h>

#include "AudioService.h"
#include "Music/MusicPlayer.h"
#include "Music/MusicStyle.h"
#include "MusicScreen.h"
#include "Settings.h"
#include "Theme.h"

namespace {

constexpr int kSteps = 16;
constexpr int kVoices = 4;
const char *const kNoteOpts = "C4\nD4\nE4\nG4\nA4\nC5\nD5\nE5\nG5\nA5";
const uint8_t kNotes[10] = {60, 62, 64, 67, 69, 72, 74, 76, 79, 81};

class ChiptuneScreen : public MusicScreen {
public:
  void build(lv_obj_t *parent, const ScreenArgs &, MusicNav &nav) override {
    loadPattern();
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    MStyle::header(parent, "Chiptune", "Original 4-voice songs", true,
                   [](void *ud) { static_cast<MusicNav *>(ud)->back(); }, &nav);
    lv_obj_t *body = MusicUi::body(parent);

    lv_obj_t *songs = MStyle::card(body);
    lv_obj_set_flex_flow(songs, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(songs, 4, 0);
    Ui::label(songs, "Songs", MStyle::muted());
    int n = AudioService::chiptuneCount();
    if (n > 16) n = 16;
    for (int i = 0; i < n; ++i) {
      lv_obj_t *r = Ui::plain(songs);
      lv_obj_set_size(r, lv_pct(100), 40);
      lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
      lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
      lv_obj_set_style_pad_column(r, 8, 0);
      lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_add_style(r, MStyle::glassSelected(), LV_STATE_PRESSED);
      lv_obj_set_style_radius(r, 10, 0);
      VectorIcons::create(r, IconId::Play, 18, MStyle::iconAccent());
      lv_obj_t *l = Ui::label(r, AudioService::chiptuneName(i), nullptr);
      lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
      lv_obj_set_flex_grow(l, 1);
      lv_obj_set_user_data(r, (void *)(intptr_t)i);
      lv_obj_add_event_cb(
          r, [](lv_event_t *e) {
            MusicPlayer::release();
            AudioService::playChiptune((uint8_t)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e)));
          },
          LV_EVENT_CLICKED, nullptr);
    }
    lv_obj_t *stop = Ui::button(songs, LV_SYMBOL_STOP " Stop", false, [](void *) { AudioService::stop(); }, nullptr);
    lv_obj_set_width(stop, lv_pct(100));

    lv_obj_t *seq = MStyle::card(body);
    lv_obj_set_flex_flow(seq, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(seq, 6, 0);
    Ui::label(seq, "Sequencer", MStyle::muted());
    Ui::labelWrap(seq, "Rows: pulse 1, pulse 2, triangle (bass, one octave down), noise. Pick a note, then tap steps.",
                  MStyle::muted());
    lv_obj_t *ctl = Ui::row(seq, 6);
    lv_obj_set_flex_align(ctl, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    Ui::dropdown(ctl, kNoteOpts, noteIdx_, [](void *ud, int i) { static_cast<ChiptuneScreen *>(ud)->noteIdx_ = i; }, this);
    Ui::stepper(ctl, 60, 220, 5, pat_.bpm,
                [](void *ud, int v) {
                  auto *s = static_cast<ChiptuneScreen *>(ud);
                  s->pat_.bpm = (uint8_t)v;
                  s->savePattern();
                  if (AudioService::patternStep() >= 0) AudioService::playPattern(s->pat_, true);
                },
                this);
    Ui::label(ctl, "BPM", MStyle::muted());
    lv_obj_t *grid = Ui::plain(seq);
    lv_obj_set_size(grid, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_gap(grid, 1, 0);
    for (int v = 0; v < kVoices; ++v) {
      for (int s = 0; s < kSteps; ++s) {
        lv_obj_t *c = lv_obj_create(grid);
        lv_obj_remove_style_all(c);
        lv_obj_set_size(c, 15, 24);
        lv_obj_set_style_radius(c, 3, 0);
        lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(c, Theme::pal().accent, 0);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        cells_[v][s] = c;
        lv_obj_set_user_data(c, (void *)(intptr_t)(v * kSteps + s));
        lv_obj_add_event_cb(
            c, [](lv_event_t *e) {
              int k = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e));
              static_cast<ChiptuneScreen *>(lv_event_get_user_data(e))->toggleCell(k / kSteps, k % kSteps);
            },
            LV_EVENT_CLICKED, this);
        paintCell(v, s);
      }
    }
    lv_obj_t *r = Ui::row(seq, 6);
    lv_obj_set_width(r, lv_pct(100));
    patBtn_ = Ui::button(r, LV_SYMBOL_PLAY " Play pattern", true,
                         [](void *ud) { static_cast<ChiptuneScreen *>(ud)->togglePattern(); }, this);
    lv_obj_set_flex_grow(patBtn_, 1);
    Ui::button(r, "Clear", false,
               [](void *ud) {
                 Ui::confirm("Clear pattern", "Remove every note from the sequencer?", "Clear",
                             [](void *u) {
                               auto *s = static_cast<ChiptuneScreen *>(u);
                               memset(s->pat_.notes, 0, sizeof(s->pat_.notes));
                               s->savePattern();
                               for (int v = 0; v < kVoices; ++v)
                                 for (int st = 0; st < kSteps; ++st) s->paintCell(v, st);
                               if (AudioService::patternStep() >= 0) AudioService::playPattern(s->pat_, true);
                             },
                             ud, true);
               },
               this);
  }

  void tick(uint32_t) override {
    if (!patBtn_) return;
    int8_t step = AudioService::patternStep();
    if ((step >= 0) != (lastStep_ >= 0) || !drawn_) {
      drawn_ = true;
      Ui::setButtonText(patBtn_, step >= 0 ? LV_SYMBOL_STOP " Stop pattern" : LV_SYMBOL_PLAY " Play pattern");
    }
    if (step == lastStep_) return;
    for (int v = 0; v < kVoices; ++v) {
      if (lastStep_ >= 0) lv_obj_set_style_border_width(cells_[v][lastStep_], 0, 0);
      if (step >= 0) lv_obj_set_style_border_width(cells_[v][step], 2, 0);
    }
    lastStep_ = step;
  }

  void onLibraryChanged() override {} // nothing here uses track ids

private:
  ChipPattern pat_{};
  lv_obj_t *cells_[kVoices][kSteps] = {};
  int noteIdx_ = 5;
  int8_t lastStep_ = -1;
  bool drawn_ = false;
  lv_obj_t *patBtn_ = nullptr;

  void loadPattern() {
    if (Settings::getBlob("music", "pat", &pat_, sizeof(pat_)) == sizeof(pat_) && pat_.bpm >= 60) return;
    pat_ = ChipPattern{};
    pat_.bpm = 120;
    static const uint8_t lead[kSteps] = {72, 0, 76, 0, 79, 0, 76, 0, 74, 0, 72, 0, 69, 0, 72, 0};
    static const uint8_t bass[kSteps] = {48, 0, 0, 0, 55, 0, 0, 0, 53, 0, 0, 0, 55, 0, 0, 0};
    for (int s = 0; s < kSteps; ++s) {
      pat_.notes[0][s] = lead[s];
      pat_.notes[2][s] = bass[s];
      pat_.notes[3][s] = (s % 4 == 2) ? 1 : 0;
    }
  }

  void savePattern() { Settings::setBlob("music", "pat", &pat_, sizeof(pat_)); }

  void paintCell(int v, int s) {
    lv_obj_t *c = cells_[v][s];
    if (!c) return;
    uint8_t n = pat_.notes[v][s];
    lv_color_t col;
    if (!n) col = s % 4 == 0 ? Theme::pal().pressed : Theme::pal().tile;
    else if (v == 3) col = Theme::pal().text;
    else col = lv_color_hsv_to_rgb((uint16_t)((n % 12) * 30), 75, 95);
    lv_obj_set_style_bg_color(c, col, 0);
  }

  void toggleCell(int v, int s) {
    uint8_t note = v == 3 ? 1 : (uint8_t)(kNotes[noteIdx_] - (v == 2 ? 12 : 0));
    pat_.notes[v][s] = pat_.notes[v][s] == note ? 0 : note;
    if (pat_.notes[v][s] && v != 3)
      AudioService::playTone((uint16_t)(440.0f * powf(2.0f, (note - 69) / 12.0f)), 90, 60, v < 2);
    paintCell(v, s);
    savePattern();
    if (AudioService::patternStep() >= 0) AudioService::playPattern(pat_, true);
  }

  void togglePattern() {
    if (AudioService::patternStep() >= 0) {
      AudioService::stop();
    } else {
      MusicPlayer::release();
      AudioService::playPattern(pat_, true);
    }
  }
};

} // namespace

MusicScreen *newChiptuneScreen() { return new (std::nothrow) ChiptuneScreen(); }
