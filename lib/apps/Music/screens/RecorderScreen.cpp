// Recorder: 16 kHz mono WAV voice memos with a live input level, saved in
// /sd/recordings (or internal storage without a card); restyled from the old app.
#include <esp_heap_caps.h>
#include <new>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "AudioService.h"
#include "Music/MusicPlayer.h"
#include "Music/MusicStyle.h"
#include "MusicScreen.h"
#include "Storage.h"
#include "Theme.h"
#include "TimeService.h"
#include "Toast.h"

namespace {

constexpr int kMaxRecs = 40;

const char *recDir() { return Storage::sdMounted() ? SD_ROOT "/recordings" : FS_ROOT "/recordings"; }

class RecorderScreen : public MusicScreen {
public:
  ~RecorderScreen() override { heap_caps_free(recs_); }

  void build(lv_obj_t *parent, const ScreenArgs &, MusicNav &nav) override {
    recs_ = static_cast<DirEntry *>(heap_caps_calloc(kMaxRecs, sizeof(DirEntry), MALLOC_CAP_SPIRAM));
    AudioService::micMonitor(true);
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    MStyle::header(parent, "Recorder", "Voice memos", true, [](void *ud) { static_cast<MusicNav *>(ud)->back(); },
                   &nav);
    lv_obj_t *body = MusicUi::body(parent);
    lv_obj_t *card = MStyle::card(body);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(card, 10, 0);
    time_ = Ui::label(card, "0:00", Theme::big());
    level_ = Ui::progressBar(card, 240, 10);
    lv_bar_set_range(level_, 0, 100);
    btn_ = Ui::button(card, LV_SYMBOL_AUDIO " Record", true,
                      [](void *ud) { static_cast<RecorderScreen *>(ud)->toggleRecord(); }, this);
    lv_obj_set_width(btn_, 200);
    char where[80];
    snprintf(where, sizeof(where), "16 kHz mono WAV in %s", recDir());
    Ui::label(card, where, MStyle::muted());
    list_ = Ui::plain(body);
    lv_obj_set_size(list_, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(list_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list_, 6, 0);
    fill();
  }

  void tick(uint32_t) override {
    if (!level_) return;
    lv_bar_set_value(level_, AudioService::inputLevel(), LV_ANIM_ON);
    bool rec = AudioService::state() == AudioPlayState::Recording;
    char t[16];
    MusicLib::fmtDuration(rec ? AudioService::recordedMs() : 0, t, sizeof(t));
    if (strcmp(t, lv_label_get_text(time_)) != 0) lv_label_set_text(time_, t);
    if (rec != shownRec_) {
      shownRec_ = rec;
      lv_obj_set_style_text_color(time_, rec ? Theme::pal().error : Theme::pal().text, 0);
      Ui::setButtonText(btn_, rec ? LV_SYMBOL_STOP " Stop" : LV_SYMBOL_AUDIO " Record");
    }
  }

  void onLibraryChanged() override {}
  void pause() override { AudioService::micMonitor(false); }
  void resume() override {
    AudioService::micMonitor(true);
    fill();
  }
  void destroy() override {
    lv_async_call_cancel(asyncFill, this);
    if (AudioService::state() != AudioPlayState::Recording) AudioService::micMonitor(false);
  }

private:
  DirEntry *recs_ = nullptr;
  int n_ = 0;
  int menuIdx_ = -1;
  bool shownRec_ = false;
  lv_obj_t *time_ = nullptr, *level_ = nullptr, *btn_ = nullptr, *list_ = nullptr;

  static void asyncFill(void *ud) { static_cast<RecorderScreen *>(ud)->fill(); }

  void fill() {
    if (!list_ || !recs_) return;
    lv_obj_clean(list_);
    n_ = Storage::listDir(recDir(), recs_, kMaxRecs);
    int shown = 0;
    for (int i = n_ - 1; i >= 0; --i) { // names are timestamps: newest first
      const DirEntry &e = recs_[i];
      if (e.isDir || !Storage::hasExt(e.name, "wav")) continue;
      char p[200], sub[48], d[12];
      Storage::joinPath(p, sizeof(p), recDir(), e.name);
      AudioService::WavInfo wi;
      uint32_t ms = AudioService::probeWav(p, wi) && wi.rate && wi.bits
                        ? (uint32_t)((uint64_t)wi.dataBytes * 1000 / (wi.rate * wi.channels * (wi.bits / 8)))
                        : 0;
      MusicLib::fmtDuration(ms, d, sizeof(d));
      snprintf(sub, sizeof(sub), "%s  \xE2\x80\xA2  %lu KB", d, (unsigned long)((e.size + 1023) / 1024));
      lv_obj_t *row = MStyle::card(list_);
      lv_obj_set_style_pad_all(row, 10, 0);
      lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
      lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
      lv_obj_set_style_pad_column(row, 10, 0);
      lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_add_style(row, MStyle::glassSelected(), LV_STATE_PRESSED);
      VectorIcons::create(row, IconId::Play, 20, MStyle::iconAccent());
      lv_obj_t *col = Ui::plain(row);
      lv_obj_set_flex_grow(col, 1);
      lv_obj_set_height(col, LV_SIZE_CONTENT);
      lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
      lv_obj_t *t = Ui::label(col, e.name, nullptr);
      lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
      lv_obj_set_width(t, lv_pct(100));
      Ui::label(col, sub, MStyle::muted());
      lv_obj_set_user_data(row, (void *)(intptr_t)i);
      lv_obj_add_event_cb(
          row, [](lv_event_t *ev) { self(ev)->play(idx(ev)); }, LV_EVENT_CLICKED, this);
      lv_obj_add_event_cb(
          row, [](lv_event_t *ev) {
            lv_indev_wait_release(lv_indev_get_act());
            self(ev)->menu(idx(ev));
          },
          LV_EVENT_LONG_PRESSED, this);
      ++shown;
    }
    if (!shown) Ui::emptyState(list_, IconId::Mic, "No recordings yet. Long-press a recording to delete it.");
  }

  static RecorderScreen *self(lv_event_t *e) { return static_cast<RecorderScreen *>(lv_event_get_user_data(e)); }
  static int idx(lv_event_t *e) { return (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e)); }

  void play(int i) {
    if (i < 0 || i >= n_) return;
    char p[200];
    Storage::joinPath(p, sizeof(p), recDir(), recs_[i].name);
    MusicPlayer::release();
    AudioService::playWav(p);
  }

  void menu(int i) {
    menuIdx_ = i;
    static const char *const items[] = {"Play", "Delete"};
    Ui::actionSheet(recs_[i].name, items, 2,
                    [](void *ud, int k) {
                      auto *s = static_cast<RecorderScreen *>(ud);
                      if (k == 0) {
                        s->play(s->menuIdx_);
                        return;
                      }
                      Ui::confirm("Delete recording", "Delete this recording permanently?", "Delete",
                                  [](void *u) {
                                    auto *r = static_cast<RecorderScreen *>(u);
                                    char p[200];
                                    Storage::joinPath(p, sizeof(p), recDir(), r->recs_[r->menuIdx_].name);
                                    if (AudioService::mainActive() && !MusicPlayer::active()) AudioService::stop();
                                    if (!Storage::remove(p)) Toast::show(ToastKind::Error, "Delete failed");
                                    lv_async_call(asyncFill, r);
                                  },
                                  s, true);
                    },
                    this);
  }

  void toggleRecord() {
    if (AudioService::state() == AudioPlayState::Recording) {
      AudioService::stopRecord();
      Toast::show(ToastKind::Success, "Recording saved");
      lv_async_call(asyncFill, this);
      return;
    }
    Storage::mkdirs(recDir());
    FsUsage u = Storage::usage(Storage::sdMounted() ? SD_ROOT : FS_ROOT);
    if (u.total && u.total - u.used < 64 * 1024) {
      Toast::show(ToastKind::Error, "Storage is almost full");
      return;
    }
    time_t now = TimeService::now();
    struct tm tm;
    localtime_r(&now, &tm);
    char stamp[24], p[96];
    strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &tm);
    snprintf(p, sizeof(p), "%s/rec_%s.wav", recDir(), stamp);
    MusicPlayer::release();
    AudioService::startRecord(p);
  }
};

} // namespace

MusicScreen *newRecorderScreen() { return new (std::nothrow) RecorderScreen(); }
