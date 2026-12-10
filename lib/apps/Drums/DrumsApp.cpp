#include "DrumsApp.h"

#include <ArduinoJson.h>
#include <new>
#include <stdio.h>
#include <string.h>

#include "AppKit.h"
#include "AudioService.h"
#include "Storage.h"
#include "Theme.h"
#include "Toast.h"
#include "Widgets.h"

namespace {

constexpr const char *kSavedBeatPath = FS_ROOT "/drum_beat.json";

constexpr uint8_t kBassScale[7] = {0, 36, 39, 41, 43, 46, 48}; // Off, C2, D#2, F2, G2, A#2, C3
constexpr const char *kBassNames[7] = {"", "C2", "Eb", "F2", "G2", "Bb", "C3"};

struct BeatPreset {
  const char *name;
  uint8_t bpm;
  uint16_t mask[4];   // bit 0..15 for Kick, Snare, Hat, Clap
  uint8_t bass[16];   // index into kBassScale (0..6)
};

constexpr BeatPreset kPresets[5] = {
    {
        "Hip-Hop (92 BPM)",
        92,
        {0x0501, 0x1010, 0x5555, 0x1000},
        {1, 0, 0, 1, 0, 0, 4, 0, 3, 0, 0, 0, 4, 0, 2, 0},
    },
    {
        "House (124 BPM)",
        124,
        {0x1111, 0x1010, 0x4444, 0x1010},
        {1, 0, 1, 0, 0, 2, 0, 3, 1, 0, 1, 0, 4, 0, 5, 0},
    },
    {
        "Trap (140 BPM)",
        140,
        {0x0481, 0x0100, 0xFFFF, 0x0100},
        {1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 2, 0, 0, 0, 4, 0},
    },
    {
        "Techno (132 BPM)",
        132,
        {0x1111, 0x0000, 0xEEEE, 0x1010},
        {1, 1, 0, 1, 1, 0, 4, 0, 1, 1, 0, 1, 5, 0, 4, 0},
    },
    {
        "Breakbeat (112 BPM)",
        112,
        {0x0401, 0x1010, 0xAAAA, 0x8000},
        {1, 0, 0, 0, 0, 0, 3, 0, 0, 0, 4, 0, 5, 0, 2, 0},
    },
};

constexpr uint32_t kTrackHex[5] = {0xE84A3C, 0x3B82F6, 0xEAB308, 0xA855F7, 0x10B981};
constexpr const char *kTrackTag[5] = {"KCK", "SNR", "HAT", "CLP", "BAS"};
constexpr const char *kPadTag[5] = {"KICK", "SNARE", "HAT", "CLAP", "BASS"};

int bassIdxForMidi(uint8_t midi) {
  for (int i = 0; i < 7; ++i)
    if (kBassScale[i] == midi) return i;
  return 0;
}

class DrumsApp : public AppBase {
public:
  AppId id() const override { return AppId::Drums; }
  const char *title() const override { return "Drums"; }

  void onCreate(lv_obj_t *root, const Intent &) override {
    root_ = root;
    loadPreset(1); // Start with a catchy House groove ready to play!
    buildUi();
    timer_ = lv_timer_create([](lv_timer_t *t) { static_cast<DrumsApp *>(t->user_data)->tick(); }, 45, this);
  }

  void onPause() override {
    if (playing_) stopSeq();
    if (timer_) lv_timer_pause(timer_);
  }

  void onResume() override {
    if (timer_) lv_timer_resume(timer_);
  }

  void onDestroy() override {
    if (playing_) stopSeq();
    if (timer_) {
      lv_timer_del(timer_);
      timer_ = nullptr;
    }
    root_ = nullptr;
  }

private:
  lv_obj_t *root_ = nullptr;
  DrumPattern pat_{};
  bool playing_ = false;
  int page_ = 0; // 0 = steps 0..7, 1 = steps 8..15
  int lastStep_ = -1;

  lv_obj_t *playBtn_ = nullptr;
  lv_obj_t *bpmLbl_ = nullptr;
  lv_obj_t *pageBtns_[2] = {nullptr};
  lv_obj_t *leds_[16] = {nullptr};
  lv_obj_t *cells_[5][8] = {{nullptr}};
  lv_obj_t *cellLbls_[5][8] = {{nullptr}};
  lv_timer_t *timer_ = nullptr;

  struct CellCtx {
    DrumsApp *self;
    int track;
    int col;
  };
  CellCtx cellCtx_[5][8];

  struct TrackCtx {
    DrumsApp *self;
    int track;
  };
  TrackCtx trackCtx_[5];

  void loadPreset(int idx) {
    if (idx < 0 || idx >= 5) idx = 0;
    const BeatPreset &pr = kPresets[idx];
    pat_.bpm = pr.bpm;
    for (int t = 0; t < 4; ++t) {
      for (int s = 0; s < 16; ++s) {
        pat_.steps[t][s] = ((pr.mask[t] >> s) & 1u) ? 1 : 0;
      }
    }
    for (int s = 0; s < 16; ++s) {
      uint8_t bi = pr.bass[s] < 7 ? pr.bass[s] : 0;
      pat_.steps[4][s] = kBassScale[bi];
    }
  }

  void saveBeat() {
    JsonDocument doc(Json::psram());
    doc["bpm"] = pat_.bpm;
    JsonArray tracks = doc["tracks"].to<JsonArray>();
    for (int t = 0; t < 5; ++t) {
      JsonArray row = tracks.add<JsonArray>();
      for (int s = 0; s < 16; ++s) row.add(pat_.steps[t][s]);
    }
    if (Storage::saveJson(kSavedBeatPath, doc)) Toast::success("Beat saved!");
    else Toast::error("Could not save beat");
  }

  void loadSavedBeat() {
    JsonDocument doc(Json::psram());
    if (!Storage::loadJson(kSavedBeatPath, doc)) {
      Toast::info("No saved beat yet");
      return;
    }
    pat_.bpm = (uint8_t)(doc["bpm"] | 120);
    JsonArray tracks = doc["tracks"].as<JsonArray>();
    if (!tracks.isNull()) {
      int t = 0;
      for (JsonArray row : tracks) {
        if (t >= 5) break;
        int s = 0;
        for (JsonVariant v : row) {
          if (s >= 16) break;
          pat_.steps[t][s] = (uint8_t)(v | 0);
          ++s;
        }
        ++t;
      }
    }
    syncAudio();
    refreshGrid();
    Toast::success("Beat loaded!");
  }

  void syncAudio() {
    if (playing_) AudioService::updateDrums(pat_);
  }

  void togglePlay() {
    if (playing_) {
      stopSeq();
    } else {
      playing_ = true;
      lastStep_ = -1;
      AudioService::playDrums(pat_);
      Ui::setButtonText(playBtn_, LV_SYMBOL_STOP " Stop");
      Ui::styleAsAccent(playBtn_, true);
    }
  }

  void stopSeq() {
    playing_ = false;
    lastStep_ = -1;
    AudioService::stop();
    if (playBtn_) {
      Ui::setButtonText(playBtn_, LV_SYMBOL_PLAY " Play");
      Ui::styleAsAccent(playBtn_, true);
    }
    refreshStepHighlight(-1);
  }

  void openMenu() {
    static const char *const kItems[8] = {
        "Hip-Hop (92 BPM)", "House (124 BPM)", "Trap (140 BPM)", "Techno (132 BPM)",
        "Breakbeat (112 BPM)", "Save Beat", "Load Saved Beat", "Clear Pattern",
    };
    Ui::actionSheet("Beat Presets & Tools", kItems, 8,
                    [](void *ud, int idx) {
                      auto *s = static_cast<DrumsApp *>(ud);
                      if (idx >= 0 && idx < 5) {
                        s->loadPreset(idx);
                        s->syncAudio();
                        s->refreshGrid();
                      } else if (idx == 5) {
                        s->saveBeat();
                      } else if (idx == 6) {
                        s->loadSavedBeat();
                      } else if (idx == 7) {
                        memset(s->pat_.steps, 0, sizeof(s->pat_.steps));
                        s->syncAudio();
                        s->refreshGrid();
                      }
                    },
                    this);
  }

  void adjustBpm(int delta) {
    int b = (int)pat_.bpm + delta;
    if (b < 60) b = 60;
    if (b > 200) b = 200;
    pat_.bpm = (uint8_t)b;
    syncAudio();
    refreshHeaderInfo();
  }

  void setPage(int p) {
    page_ = p & 1;
    Ui::styleAsAccent(pageBtns_[0], page_ == 0);
    Ui::styleAsAccent(pageBtns_[1], page_ == 1);
    refreshGrid();
  }

  void buildUi() {
    Ui::header(root_, "Drum Machine", LV_SYMBOL_LIST,
               [](void *ud) { static_cast<DrumsApp *>(ud)->openMenu(); }, this);

    // Transport bar (y=52, h=36)
    lv_obj_t *tr = Ui::plain(root_);
    lv_obj_set_size(tr, 308, 36);
    lv_obj_set_pos(tr, 6, 52);

    playBtn_ = Ui::button(tr, LV_SYMBOL_PLAY " Play", true,
                          [](void *ud) { static_cast<DrumsApp *>(ud)->togglePlay(); }, this);
    lv_obj_set_size(playBtn_, 78, 34);
    lv_obj_set_style_pad_all(playBtn_, 2, 0);
    lv_obj_set_pos(playBtn_, 0, 1);

    lv_obj_t *bm = Ui::button(tr, "-", false, [](void *ud) { static_cast<DrumsApp *>(ud)->adjustBpm(-4); }, this);
    lv_obj_set_size(bm, 30, 34);
    lv_obj_set_style_pad_all(bm, 0, 0);
    lv_obj_set_pos(bm, 84, 1);

    bpmLbl_ = lv_label_create(tr);
    lv_obj_add_style(bpmLbl_, Theme::text(), 0);
    lv_obj_set_style_text_font(bpmLbl_, Theme::font14(), 0);
    lv_obj_set_width(bpmLbl_, 56);
    lv_obj_set_style_text_align(bpmLbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(bpmLbl_, 115, 9);

    lv_obj_t *bp = Ui::button(tr, "+", false, [](void *ud) { static_cast<DrumsApp *>(ud)->adjustBpm(4); }, this);
    lv_obj_set_size(bp, 30, 34);
    lv_obj_set_style_pad_all(bp, 0, 0);
    lv_obj_set_pos(bp, 172, 1);

    pageBtns_[0] = Ui::button(tr, "1-8", true, [](void *ud) { static_cast<DrumsApp *>(ud)->setPage(0); }, this);
    lv_obj_set_size(pageBtns_[0], 48, 34);
    lv_obj_set_style_pad_all(pageBtns_[0], 0, 0);
    lv_obj_set_pos(pageBtns_[0], 208, 1);

    pageBtns_[1] = Ui::button(tr, "9-16", false, [](void *ud) { static_cast<DrumsApp *>(ud)->setPage(1); }, this);
    lv_obj_set_size(pageBtns_[1], 48, 34);
    lv_obj_set_style_pad_all(pageBtns_[1], 0, 0);
    lv_obj_set_pos(pageBtns_[1], 260, 1);

    // 16-step mini playhead LED bar (y=93, h=12)
    lv_obj_t *ledBar = Ui::plain(root_);
    lv_obj_set_size(ledBar, 266, 12);
    lv_obj_set_pos(ledBar, 48, 94);
    for (int s = 0; s < 16; ++s) {
      lv_obj_t *d = lv_obj_create(ledBar);
      lv_obj_remove_style_all(d);
      lv_obj_set_size(d, 13, 8);
      lv_obj_set_pos(d, s * 16 + (s >= 8 ? 6 : 0), 2);
      lv_obj_set_style_radius(d, 3, 0);
      lv_obj_set_style_bg_color(d, Theme::pal().tile, 0);
      lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
      leds_[s] = d;
    }

    // 5-track x 8-step sequencer grid (y=112..342, 46px per row)
    for (int t = 0; t < 5; ++t) {
      lv_coord_t y = (lv_coord_t)(112 + t * 46);
      trackCtx_[t] = {this, t};
      lv_obj_t *tl = lv_obj_create(root_);
      lv_obj_remove_style_all(tl);
      lv_obj_set_size(tl, 40, 40);
      lv_obj_set_pos(tl, 6, y);
      lv_obj_set_style_radius(tl, 8, 0);
      lv_obj_set_style_bg_color(tl, lv_color_hex(kTrackHex[t]), 0);
      lv_obj_set_style_bg_opa(tl, LV_OPA_30, 0);
      lv_obj_add_flag(tl, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_add_event_cb(
          tl,
          [](lv_event_t *e) {
            auto *tx = static_cast<TrackCtx *>(lv_event_get_user_data(e));
            AudioService::triggerDrum((uint8_t)tx->track, 36);
          },
          LV_EVENT_CLICKED, &trackCtx_[t]);
      lv_obj_t *tLbl = lv_label_create(tl);
      lv_obj_set_style_text_font(tLbl, Theme::font12(), 0);
      lv_obj_set_style_text_color(tLbl, lv_color_hex(kTrackHex[t]), 0);
      lv_label_set_text(tLbl, kTrackTag[t]);
      lv_obj_center(tLbl);

      for (int c = 0; c < 8; ++c) {
        lv_obj_t *pad = lv_obj_create(root_);
        lv_obj_remove_style_all(pad);
        lv_obj_set_size(pad, 31, 40);
        lv_obj_set_pos(pad, 50 + c * 33 + (c >= 4 ? 3 : 0), y);
        lv_obj_set_style_radius(pad, 7, 0);
        lv_obj_set_style_bg_opa(pad, LV_OPA_COVER, 0);
        lv_obj_add_flag(pad, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(pad, LV_OBJ_FLAG_SCROLLABLE);

        cellCtx_[t][c] = {this, t, c};
        lv_obj_add_event_cb(
            pad,
            [](lv_event_t *e) {
              auto *cx = static_cast<CellCtx *>(lv_event_get_user_data(e));
              cx->self->onStepTap(cx->track, cx->col);
            },
            LV_EVENT_CLICKED, &cellCtx_[t][c]);

        lv_obj_t *cl = lv_label_create(pad);
        lv_obj_set_style_text_font(cl, Theme::font12(), 0);
        lv_obj_set_style_text_color(cl, lv_color_white(), 0);
        lv_obj_center(cl);
        cells_[t][c] = pad;
        cellLbls_[t][c] = cl;
      }
    }

    // Bottom Live Finger-Drum Pads (y=352, h=70)
    lv_obj_t *padRow = Ui::row(root_, 6);
    lv_obj_set_size(padRow, 308, 70);
    lv_obj_set_pos(padRow, 6, 352);
    for (int t = 0; t < 5; ++t) {
      lv_obj_t *p = lv_obj_create(padRow);
      lv_obj_remove_style_all(p);
      lv_obj_set_flex_grow(p, 1);
      lv_obj_set_height(p, 66);
      lv_obj_set_style_radius(p, 12, 0);
      lv_obj_set_style_bg_color(p, lv_color_hex(kTrackHex[t]), 0);
      lv_obj_set_style_bg_opa(p, LV_OPA_80, 0);
      lv_obj_set_style_bg_opa(p, LV_OPA_COVER, LV_STATE_PRESSED);
      lv_obj_set_style_border_color(p, lv_color_white(), LV_STATE_PRESSED);
      lv_obj_set_style_border_width(p, 2, LV_STATE_PRESSED);
      lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
      lv_obj_add_event_cb(
          p,
          [](lv_event_t *e) {
            auto *tx = static_cast<TrackCtx *>(lv_event_get_user_data(e));
            AudioService::triggerDrum((uint8_t)tx->track, 36);
          },
          LV_EVENT_PRESSED, &trackCtx_[t]);
      lv_obj_t *pl = lv_label_create(p);
      lv_obj_set_style_text_font(pl, Theme::font12(), 0);
      lv_obj_set_style_text_color(pl, lv_color_white(), 0);
      lv_label_set_text(pl, kPadTag[t]);
      lv_obj_center(pl);
    }

    refreshGrid();
  }

  void onStepTap(int track, int col) {
    int step = page_ * 8 + col;
    if (track == 4) {
      int bi = (bassIdxForMidi(pat_.steps[4][step]) + 1) % 7;
      pat_.steps[4][step] = kBassScale[bi];
      if (pat_.steps[4][step]) AudioService::triggerDrum(4, pat_.steps[4][step]);
    } else {
      pat_.steps[track][step] ^= 1;
      if (pat_.steps[track][step]) AudioService::triggerDrum((uint8_t)track, 0);
    }
    syncAudio();
    refreshGrid();
  }

  void refreshHeaderInfo() {
    char b[16];
    snprintf(b, sizeof(b), "%u BPM", (unsigned)pat_.bpm);
    lv_label_set_text(bpmLbl_, b);
  }

  void refreshGrid() {
    refreshHeaderInfo();
    for (int t = 0; t < 5; ++t) {
      lv_color_t activeCol = lv_color_hex(kTrackHex[t]);
      for (int c = 0; c < 8; ++c) {
        int step = page_ * 8 + c;
        uint8_t v = pat_.steps[t][step];
        lv_obj_set_style_bg_color(cells_[t][c], v ? activeCol : Theme::pal().tile, 0);
        if (t == 4 && v) {
          lv_label_set_text(cellLbls_[t][c], kBassNames[bassIdxForMidi(v)]);
        } else {
          lv_label_set_text(cellLbls_[t][c], "");
        }
      }
    }
    refreshStepHighlight(playing_ ? lastStep_ : -1);
  }

  void refreshStepHighlight(int curStep) {
    for (int s = 0; s < 16; ++s) {
      bool on = (s == curStep);
      bool inPage = (s / 8 == page_);
      lv_obj_set_style_bg_color(leds_[s], on ? Theme::pal().accent : (inPage ? Theme::pal().muted : Theme::pal().tile),
                                0);
      lv_obj_set_style_bg_opa(leds_[s], on ? LV_OPA_COVER : (inPage ? LV_OPA_50 : LV_OPA_COVER), 0);
    }
    for (int t = 0; t < 5; ++t) {
      for (int c = 0; c < 8; ++c) {
        bool active = (curStep >= 0 && curStep == page_ * 8 + c);
        lv_obj_set_style_border_color(cells_[t][c], lv_color_white(), 0);
        lv_obj_set_style_border_width(cells_[t][c], active ? 2 : 0, 0);
      }
    }
  }

  void tick() {
    if (!playing_) return;
    int st = AudioService::patternStep();
    if (st != lastStep_ && st >= 0 && st < 16) {
      lastStep_ = st;
      refreshStepHighlight(st);
    }
  }
};

} // namespace

AppBase *createDrumsApp() { return new (std::nothrow) DrumsApp(); }
