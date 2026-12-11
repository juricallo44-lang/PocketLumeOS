#include "MusicApp.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <math.h>
#include <new>
#include <stdio.h>
#include <string.h>

#include "AppKit.h"
#include "AppManager.h"
#include "AudioService.h"
#include "Browser/WebImage.h"
#include "Keyboard.h"
#include "MusicLibrary.h"
#include "MusicPlayer.h"
#include "Settings.h"
#include "Storage.h"
#include "TimeService.h"
#include "Toast.h"
#include "VectorIcons.h"
#include "os_logic/eq.h"

namespace {
using MusicLib::Group;
using oslogic::Repeat;

constexpr int kSteps = 16;
constexpr int kVoices = 4;
constexpr int kMaxRecs = 40;
constexpr int kBatch = 40;          // rows added per "Show more"
constexpr int kMaxIds = MusicLib::kMaxTracks;
constexpr lv_coord_t kMiniH = 62;
constexpr lv_coord_t kArt = 132;
constexpr int kCurvePts = 48;
constexpr lv_coord_t kCurveW = 272;
constexpr lv_coord_t kCurveH = 56;
const char *const kNoteOpts = "C4\nD4\nE4\nG4\nA4\nC5\nD5\nE5\nG5\nA5";
const uint8_t kNotes[10] = {60, 62, 64, 67, 69, 72, 74, 76, 79, 81};
const char *const kPresetOpts = "Flat\nPop\nRock\nJazz\nClassical\nBass\nVocal\nTreble\nCustom";

const char *recDir() { return Storage::sdMounted() ? SD_ROOT "/recordings" : FS_ROOT "/recordings"; }

enum class Page : uint8_t { Home, Now, Library, Tracks, Groups, Playlists, Queue, Eq, Sleep, Chiptune, Recorder };
// what a Tracks page lists
enum class List : uint8_t { All, Favorites, Recent, Album, Artist, Folder, Playlist, Search };

struct Nav {
  Page page;
  List list;
  int param; // representative track (album/artist/folder), playlist index or group kind
  char title[48];
};

const char *pageTitle(Page p) {
  switch (p) {
  case Page::Now: return "Now Playing";
  case Page::Library: return "Library";
  case Page::Playlists: return "Playlists";
  case Page::Queue: return "Up Next";
  case Page::Eq: return "Equalizer";
  case Page::Sleep: return "Sleep Timer";
  case Page::Chiptune: return "Chiptune";
  case Page::Recorder: return "Recorder";
  default: return "Music";
  }
}

void fmtRate(uint32_t hz, char *out, size_t cap) {
  if (hz % 1000 == 0) snprintf(out, cap, "%lu kHz", (unsigned long)(hz / 1000));
  else snprintf(out, cap, "%lu.%lu kHz", (unsigned long)(hz / 1000), (unsigned long)(hz % 1000 / 100));
}

class MusicApp : public AppBase {
public:
  ~MusicApp() override {
    heap_caps_free(ids_);
    heap_caps_free(rows_);
    heap_caps_free(recs_);
    heap_caps_free(grpFirst_);
    heap_caps_free(grpCount_);
  }
  AppId id() const override { return AppId::Music; }
  const char *title() const override { return "Music"; }

  void onCreate(lv_obj_t *root, const Intent &in) override {
    root_ = root;
    MusicPlayer::begin();
    ids_ = static_cast<uint16_t *>(heap_caps_calloc(kMaxIds, sizeof(uint16_t), MALLOC_CAP_SPIRAM));
    rows_ = static_cast<lv_obj_t **>(heap_caps_calloc(kMaxIds, sizeof(lv_obj_t *), MALLOC_CAP_SPIRAM));
    grpFirst_ = static_cast<uint16_t *>(heap_caps_calloc(kMaxIds, sizeof(uint16_t), MALLOC_CAP_SPIRAM));
    grpCount_ = static_cast<uint16_t *>(heap_caps_calloc(kMaxIds, sizeof(uint16_t), MALLOC_CAP_SPIRAM));
    recs_ = static_cast<DirEntry *>(heap_caps_calloc(kMaxRecs, sizeof(DirEntry), MALLOC_CAP_SPIRAM));
    loadPattern();
    hdr_ = Ui::header(root, "Music", "...", [](void *ud) { static_cast<MusicApp *>(ud)->headerAction(); }, this);
    body_ = Ui::body(root);
    buildMiniBar();
    stack_[0] = Nav{Page::Home, List::All, 0, ""};
    depth_ = 1;
    gen_ = MusicLib::generation();
    ui_ = lv_timer_create([](lv_timer_t *t) { static_cast<MusicApp *>(t->user_data)->tick(); }, 200, this);
    build();
    handleIntent(in);
  }

  void onIntent(const Intent &in) override { handleIntent(in); }

  void onPause() override {
    if (ui_) lv_timer_pause(ui_);
    AudioService::micMonitor(false);
  }
  void onResume() override {
    if (ui_) lv_timer_resume(ui_);
    if (top().page == Page::Recorder) {
      AudioService::micMonitor(true);
      fillRecordings();
    }
  }

  void onDestroy() override {
    if (ui_) lv_timer_del(ui_);
    ui_ = nullptr;
    lv_async_call_cancel(asyncBuild, this);
    lv_async_call_cancel(asyncRecs, this);
    lv_async_call_cancel(asyncFillRows, this);
    lv_async_call_cancel(asyncFillGroups, this);
    releaseArt();
    AudioService::micMonitor(false);
    if (AudioService::state() == AudioPlayState::Recording) AudioService::stopRecord();
  }

  bool onBack() override {
    if (depth_ <= 1) return false;
    --depth_;
    go();
    return true;
  }

  bool onThemeChanged() override {
    lv_obj_del(mini_);
    buildMiniBar();
    go();
    return true;
  }

private:
  // ---------------------------------------------------------------- state
  lv_obj_t *root_ = nullptr;
  Ui::Header hdr_{};
  lv_obj_t *body_ = nullptr;
  lv_timer_t *ui_ = nullptr;
  Nav stack_[8] = {};
  int depth_ = 0;
  uint32_t gen_ = 0;
  uint32_t changes_ = 0;
  int shownCur_ = -2;

  // mini player
  lv_obj_t *mini_ = nullptr;
  lv_obj_t *miniTitle_ = nullptr;
  lv_obj_t *miniSub_ = nullptr;
  lv_obj_t *miniPlay_ = nullptr;
  lv_obj_t *miniBar_ = nullptr;

  // lists
  uint16_t *ids_ = nullptr;
  int n_ = 0;
  int shown_ = 0;
  int base_ = 0; // queue page: queue position of the first row
  lv_obj_t **rows_ = nullptr;
  lv_obj_t *listBox_ = nullptr;
  lv_obj_t *moreBtn_ = nullptr;
  uint16_t *grpFirst_ = nullptr;
  uint16_t *grpCount_ = nullptr;
  int nGrp_ = 0;
  int grpShown_ = 0;
  lv_obj_t *status_ = nullptr; // scan progress line
  lv_obj_t *search_ = nullptr;
  lv_obj_t *results_ = nullptr;
  char query_[48] = "";
  int menuId_ = -1;
  int menuPos_ = -1;
  const char *sheetItems_[MusicLib::kMaxPlaylists + 1] = {};

  // now playing
  lv_obj_t *npArt_ = nullptr;
  lv_obj_t *npArtIcon_ = nullptr;
  lv_obj_t *npTitle_ = nullptr;
  lv_obj_t *npSub_ = nullptr;
  lv_obj_t *npChips_ = nullptr;
  lv_obj_t *npSeek_ = nullptr;
  lv_obj_t *npPos_ = nullptr;
  lv_obj_t *npDur_ = nullptr;
  lv_obj_t *npPlay_ = nullptr;
  lv_obj_t *npShuffle_ = nullptr;
  lv_obj_t *npRepeat_ = nullptr;
  lv_obj_t *npFav_ = nullptr;
  bool seeking_ = false;
  uint32_t chipsFor_ = 0;
  WebImage::Job *artJob_ = nullptr;
  lv_color_t *artPx_ = nullptr;
  lv_img_dsc_t artDsc_{};
  int artFor_ = -1;

  // equalizer
  oslogic::EqSettings eq_{};
  oslogic::Equalizer eqView_;
  lv_obj_t *eqSliders_[oslogic::kEqBands] = {};
  lv_obj_t *eqVals_[oslogic::kEqBands] = {};
  lv_obj_t *eqPreset_ = nullptr;
  lv_obj_t *eqLine_ = nullptr;
  lv_point_t curve_[kCurvePts] = {};

  // sleep
  lv_obj_t *sleepBig_ = nullptr;
  lv_obj_t *sleepSub_ = nullptr;

  // chiptune
  ChipPattern pat_{};
  lv_obj_t *cells_[kVoices][kSteps] = {};
  int noteIdx_ = 5;
  int8_t lastStep_ = -1;
  lv_obj_t *patBtn_ = nullptr;

  // recorder
  DirEntry *recs_ = nullptr;
  int nRecs_ = 0;
  lv_obj_t *recBtn_ = nullptr;
  lv_obj_t *recLevel_ = nullptr;
  lv_obj_t *recTime_ = nullptr;
  lv_obj_t *recList_ = nullptr;
  int menuIdx_ = -1;

  static void asyncBuild(void *ud) { static_cast<MusicApp *>(ud)->build(); }
  static void asyncRecs(void *ud) { static_cast<MusicApp *>(ud)->fillRecordings(); }
  static void asyncFillRows(void *ud) { static_cast<MusicApp *>(ud)->fillRows(); }
  static void asyncFillGroups(void *ud) { static_cast<MusicApp *>(ud)->fillGroups(); }
  static MusicApp *self(lv_event_t *e) { return static_cast<MusicApp *>(lv_event_get_user_data(e)); }
  static int posOf(lv_event_t *e) { return (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e)); }

  Nav &top() { return stack_[depth_ - 1]; }

  // ---------------------------------------------------------------- navigation
  void push(Page p, List l = List::All, int param = 0, const char *title = nullptr) {
    if (depth_ >= (int)(sizeof(stack_) / sizeof(stack_[0]))) {
      memmove(&stack_[1], &stack_[2], sizeof(Nav) * (size_t)(depth_ - 2)); // keep Home at the bottom
      --depth_;
    }
    Nav &n = stack_[depth_++];
    n.page = p;
    n.list = l;
    n.param = param;
    strlcpy(n.title, title ? title : pageTitle(p), sizeof(n.title));
    go();
  }

  void go() {
    lv_async_call_cancel(asyncBuild, this);
    lv_async_call(asyncBuild, this); // never rebuild under the widget that fired the event
  }

  void clearPage() {
    lv_async_call_cancel(asyncFillRows, this);
    lv_async_call_cancel(asyncFillGroups, this);
    Keyboard::hide();
    releaseArt();
    if (AudioService::state() != AudioPlayState::Recording) AudioService::micMonitor(false);
    lv_obj_clean(body_);
    lv_obj_scroll_to_y(body_, 0, LV_ANIM_OFF);
    lv_obj_set_style_pad_row(body_, 8, 0);
    lv_obj_set_flex_align(body_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    listBox_ = moreBtn_ = status_ = search_ = results_ = nullptr;
    npArt_ = npArtIcon_ = npTitle_ = npSub_ = npChips_ = npSeek_ = npPos_ = npDur_ = nullptr;
    npPlay_ = npShuffle_ = npRepeat_ = npFav_ = nullptr;
    eqPreset_ = eqLine_ = nullptr;
    memset(eqSliders_, 0, sizeof(eqSliders_));
    memset(eqVals_, 0, sizeof(eqVals_));
    sleepBig_ = sleepSub_ = nullptr;
    recBtn_ = recLevel_ = recTime_ = recList_ = patBtn_ = nullptr;
    memset(cells_, 0, sizeof(cells_));
    lastStep_ = -1;
    n_ = shown_ = base_ = 0;
    nGrp_ = grpShown_ = 0;
    shownCur_ = -2;
    chipsFor_ = 0;
  }

  void build() {
    clearPage();
    const Nav &n = top();
    lv_label_set_text(hdr_.title, n.title[0] ? n.title : pageTitle(n.page));
    bool action = n.page == Page::Now || n.page == Page::Tracks || n.page == Page::Queue || n.page == Page::Library;
    if (hdr_.action) {
      if (action) lv_obj_clear_flag(hdr_.action, LV_OBJ_FLAG_HIDDEN);
      else lv_obj_add_flag(hdr_.action, LV_OBJ_FLAG_HIDDEN);
    }
    switch (n.page) {
    case Page::Now: buildNow(); break;
    case Page::Library: buildLibrary(); break;
    case Page::Tracks: buildTracks(); break;
    case Page::Groups: buildGroups(); break;
    case Page::Playlists: buildPlaylists(); break;
    case Page::Queue: buildQueue(); break;
    case Page::Eq: buildEq(); break;
    case Page::Sleep: buildSleep(); break;
    case Page::Chiptune: buildChiptune(); break;
    case Page::Recorder: buildRecorder(); break;
    default: buildHome(); break;
    }
    updateMini(true);
  }

  void handleIntent(const Intent &in) {
    if (!intentIs(in, "open_path") || !in.str[0]) return;
    if (!AudioService::isPlayable(in.str) || !MusicPlayer::playPath(in.str)) {
      Toast::show(ToastKind::Error, "Only MP3 and PCM WAV files can be played");
      return;
    }
    if (top().page != Page::Now) push(Page::Now);
  }

  void headerAction() {
    const Nav &n = top();
    if (n.page == Page::Now) {
      menuId_ = MusicPlayer::current();
      if (menuId_ < 0) return;
      static const char *const items[] = {"Add to playlist", "Song info", "Go to album", "Go to artist", "Equalizer",
                                          "Sleep timer"};
      Ui::actionSheet("Song", items, 6, [](void *ud, int k) { static_cast<MusicApp *>(ud)->nowMenu(k); }, this);
    } else if (n.page == Page::Queue) {
      static const char *const items[] = {"Save as playlist", "Clear up next"};
      Ui::actionSheet("Up Next", items, 2, [](void *ud, int k) { static_cast<MusicApp *>(ud)->queueMenu(k); }, this);
    } else if (n.page == Page::Library) {
      static const char *const items[] = {"Scan for music again"};
      Ui::actionSheet("Library", items, 1,
                      [](void *ud, int) {
                        MusicLib::rescan();
                        static_cast<MusicApp *>(ud)->go();
                      },
                      this);
    } else if (n.page == Page::Tracks) {
      if (n.list == List::Playlist) {
        static const char *const items[] = {"Shuffle play", "Rename playlist", "Delete playlist"};
        Ui::actionSheet(MusicLib::playlistName(n.param), items, 3,
                        [](void *ud, int k) { static_cast<MusicApp *>(ud)->playlistMenu(k); }, this);
      } else {
        static const char *const items[] = {"Shuffle play", "Add all to up next"};
        Ui::actionSheet(n.title, items, 2, [](void *ud, int k) { static_cast<MusicApp *>(ud)->listMenu(k); }, this);
      }
    }
  }

  // ---------------------------------------------------------------- mini player
  void buildMiniBar() {
    mini_ = lv_obj_create(root_);
    lv_obj_remove_style_all(mini_);
    lv_obj_add_style(mini_, Theme::card(), 0);
    lv_obj_add_style(mini_, Theme::btnPressed(), LV_STATE_PRESSED);
    lv_obj_set_size(mini_, Ui::kW - 16, kMiniH - 6);
    lv_obj_align(mini_, LV_ALIGN_BOTTOM_MID, 0, -4);
    lv_obj_set_style_radius(mini_, 16, 0);
    lv_obj_set_style_pad_all(mini_, 8, 0);
    lv_obj_set_style_pad_column(mini_, 8, 0);
    lv_obj_set_style_border_width(mini_, 1, 0);
    lv_obj_set_style_border_color(mini_, Theme::pal().accent, 0);
    lv_obj_set_flex_flow(mini_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(mini_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(mini_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(mini_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        mini_, [](lv_event_t *e) { self(e)->push(Page::Now); }, LV_EVENT_CLICKED, this);
    lv_obj_t *box = Ui::plain(mini_);
    lv_obj_set_size(box, 38, 38);
    lv_obj_set_style_radius(box, 10, 0);
    lv_obj_add_style(box, Theme::accent(), 0);
    lv_obj_t *ic = VectorIcons::create(box, IconId::Music, 22, Theme::iconInk());
    lv_obj_center(ic);
    lv_obj_t *col = Ui::plain(mini_);
    lv_obj_set_width(col, 10);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 1, 0);
    miniTitle_ = Ui::label(col, "", Theme::text());
    lv_label_set_long_mode(miniTitle_, LV_LABEL_LONG_DOT);
    lv_obj_set_width(miniTitle_, lv_pct(100));
    miniSub_ = Ui::label(col, "", Theme::small());
    lv_label_set_long_mode(miniSub_, LV_LABEL_LONG_DOT);
    lv_obj_set_width(miniSub_, lv_pct(100));
    miniPlay_ = Ui::iconButton(mini_, LV_SYMBOL_PLAY, [](void *) { MusicPlayer::togglePlay(); }, nullptr, 38);
    Ui::styleAsAccent(miniPlay_, true);
    Ui::iconButton(mini_, LV_SYMBOL_NEXT, [](void *) { MusicPlayer::next(); }, nullptr, 38);
    miniBar_ = lv_bar_create(mini_);
    lv_obj_add_flag(miniBar_, LV_OBJ_FLAG_FLOATING);
    lv_obj_set_size(miniBar_, Ui::kW - 56, 3);
    lv_obj_align(miniBar_, LV_ALIGN_BOTTOM_MID, 0, 6);
    lv_obj_set_style_bg_color(miniBar_, Theme::pal().divider, 0);
    lv_obj_set_style_bg_color(miniBar_, Theme::pal().accent, LV_PART_INDICATOR);
    lv_bar_set_range(miniBar_, 0, 1000);
  }

  void updateMini(bool layout) {
    bool show = top().page != Page::Now && MusicPlayer::current() >= 0;
    bool hidden = lv_obj_has_flag(mini_, LV_OBJ_FLAG_HIDDEN);
    if (layout || show == hidden) {
      if (show) lv_obj_clear_flag(mini_, LV_OBJ_FLAG_HIDDEN);
      else lv_obj_add_flag(mini_, LV_OBJ_FLAG_HIDDEN);
      lv_obj_set_height(body_, Ui::kContentH - Ui::kHeaderH - (show ? kMiniH : 0));
    }
    if (!show) return;
    const MusicLib::Track *t = MusicLib::track(MusicPlayer::current());
    if (t && (layout || changes_ != MusicPlayer::changes())) {
      lv_label_set_text(miniTitle_, t->title);
      lv_label_set_text(miniSub_, MusicLib::artistOf(*t));
    }
    Ui::setButtonText(miniPlay_, MusicPlayer::playing() ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
    uint32_t dur = AudioService::durationMs(), pos = AudioService::positionMs();
    lv_bar_set_value(miniBar_, MusicPlayer::active() && dur ? (int32_t)((uint64_t)pos * 1000 / dur) : 0, LV_ANIM_OFF);
  }

  // ---------------------------------------------------------------- home
  lv_obj_t *tile(lv_obj_t *parent, const char *text, IconId icon, bool accent, Page p) {
    lv_obj_t *t = lv_obj_create(parent);
    lv_obj_remove_style_all(t);
    lv_obj_add_style(t, accent ? Theme::accent() : Theme::tile(), 0);
    lv_obj_add_style(t, accent ? Theme::accentPressed() : Theme::tilePressed(), LV_STATE_PRESSED);
    lv_obj_set_size(t, 93, 84);
    lv_obj_set_style_radius(t, 18, 0);
    lv_obj_set_style_pad_all(t, 6, 0);
    lv_obj_set_flex_flow(t, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(t, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(t, 6, 0);
    lv_obj_clear_flag(t, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(t, (void *)(intptr_t)p);
    VectorIcons::create(t, icon, 30, accent ? Theme::iconInk() : Theme::iconText());
    lv_obj_t *l = lv_label_create(t);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, Theme::font12(), 0);
    lv_obj_add_event_cb(
        t,
        [](lv_event_t *e) {
          Page pg = (Page)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e));
          if (pg == Page::Tracks) self(e)->push(Page::Tracks, List::Favorites, 0, "Favorites");
          else self(e)->push(pg);
        },
        LV_EVENT_CLICKED, this);
    return t;
  }

  void buildHome() {
    status_ = Ui::label(body_, "", Theme::small());
    updateStatus();
    lv_obj_t *grid = Ui::plain(body_);
    lv_obj_set_size(grid, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(grid, 8, 0);
    lv_obj_set_style_pad_column(grid, 8, 0);
    tile(grid, "Now Playing", IconId::Music, true, Page::Now);
    tile(grid, "Library", IconId::Files, false, Page::Library);
    tile(grid, "Favorites", IconId::Star, false, Page::Tracks);
    tile(grid, "Playlists", IconId::Bookmarks, false, Page::Playlists);
    tile(grid, "Up Next", IconId::Tasks, false, Page::Queue);
    tile(grid, "Equalizer", IconId::Speaker, false, Page::Eq);
    tile(grid, "Sleep Timer", IconId::Moon, false, Page::Sleep);
    tile(grid, "Chiptune", IconId::Game2048, false, Page::Chiptune);
    tile(grid, "Recorder", IconId::Mic, false, Page::Recorder);
    if (MusicLib::count() == 0 && !MusicLib::scanning())
      Ui::labelWrap(body_, "Copy MP3, FLAC or WAV files to the SD card (sub-folders are fine) or internal storage, "
                           "then open Library > Scan for music again.",
                    Theme::small());
  }

  void updateStatus() {
    if (!status_) return;
    char s[96];
    if (MusicLib::scanning()) {
      snprintf(s, sizeof(s), "Scanning for music... %d files", MusicLib::scanned());
    } else {
      uint32_t total = 0;
      for (int i = 0; i < MusicLib::count(); ++i)
        if (const MusicLib::Track *t = MusicLib::track(i)) total += t->durMs;
      char d[16];
      MusicLib::fmtDuration(total, d, sizeof(d));
      int skipped = MusicLib::skippedUnsupported();
      if (!Storage::sdMounted()) {
        snprintf(s, sizeof(s), "%d songs  \xE2\x80\xA2  %s  \xE2\x80\xA2  no SD card", MusicLib::count(), d);
      } else if (skipped > 0) {
        snprintf(s, sizeof(s), "%d songs  \xE2\x80\xA2  %s  \xE2\x80\xA2  %d unsupported", MusicLib::count(), d, skipped);
      } else {
        snprintf(s, sizeof(s), "%d songs  \xE2\x80\xA2  %s of music", MusicLib::count(), d);
      }
    }
    lv_label_set_text(status_, s);
  }

  // ---------------------------------------------------------------- now playing
  lv_obj_t *chip(lv_obj_t *parent, const char *text) {
    lv_obj_t *c = lv_label_create(parent);
    lv_label_set_text(c, text);
    lv_obj_set_style_text_font(c, Theme::font12(), 0);
    lv_obj_set_style_text_color(c, Theme::pal().text, 0);
    lv_obj_set_style_bg_color(c, Theme::pal().tile, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(c, Theme::pal().tileBorder, 0);
    lv_obj_set_style_border_width(c, 1, 0);
    lv_obj_set_style_radius(c, 10, 0);
    lv_obj_set_style_pad_hor(c, 8, 0);
    lv_obj_set_style_pad_ver(c, 3, 0);
    return c;
  }

  void buildNow() {
    lv_obj_set_style_pad_row(body_, 5, 0);
    lv_obj_set_flex_align(body_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    npArt_ = Ui::plain(body_);
    lv_obj_set_size(npArt_, kArt, kArt);
    lv_obj_set_style_radius(npArt_, 18, 0);
    lv_obj_set_style_clip_corner(npArt_, true, 0);
    lv_obj_add_style(npArt_, Theme::tile(), 0);
    npArtIcon_ = VectorIcons::create(npArt_, IconId::Music, 64, Theme::iconAccent());
    lv_obj_center(npArtIcon_);
    npTitle_ = Ui::label(body_, "", Theme::title());
    lv_label_set_long_mode(npTitle_, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_width(npTitle_, lv_pct(100));
    lv_obj_set_style_text_align(npTitle_, LV_TEXT_ALIGN_CENTER, 0);
    npSub_ = Ui::label(body_, "", Theme::muted());
    lv_label_set_long_mode(npSub_, LV_LABEL_LONG_DOT);
    lv_obj_set_width(npSub_, lv_pct(100));
    lv_obj_set_style_text_align(npSub_, LV_TEXT_ALIGN_CENTER, 0);
    npChips_ = Ui::row(body_, 6);
    lv_obj_set_flex_align(npChips_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_width(npChips_, lv_pct(100));

    npSeek_ = lv_slider_create(body_);
    lv_obj_set_size(npSeek_, lv_pct(94), 6);
    lv_slider_set_range(npSeek_, 0, 1000);
    lv_obj_set_style_bg_color(npSeek_, Theme::pal().divider, LV_PART_MAIN);
    lv_obj_set_style_bg_color(npSeek_, Theme::pal().accent, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(npSeek_, Theme::pal().accent, LV_PART_KNOB);
    lv_obj_set_style_pad_all(npSeek_, 5, LV_PART_KNOB);
    KIT_EVENT(npSeek_, MusicApp, onSeek, LV_EVENT_ALL);
    lv_obj_t *times = Ui::row(body_, 0);
    lv_obj_set_width(times, lv_pct(96));
    lv_obj_set_flex_align(times, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    npPos_ = Ui::label(times, "0:00", Theme::small());
    npDur_ = Ui::label(times, "0:00", Theme::small());

    lv_obj_t *c = Ui::row(body_, 0);
    lv_obj_set_width(c, lv_pct(100));
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    npShuffle_ = Ui::iconButton(c, LV_SYMBOL_SHUFFLE, [](void *ud) {
      MusicPlayer::setShuffle(!MusicPlayer::shuffle());
      static_cast<MusicApp *>(ud)->paintModes();
    }, this, 40);
    Ui::iconButton(c, LV_SYMBOL_PREV, [](void *) { MusicPlayer::prev(); }, nullptr, 46);
    npPlay_ = Ui::iconButton(c, LV_SYMBOL_PLAY, [](void *) { MusicPlayer::togglePlay(); }, nullptr, 60);
    Ui::styleAsAccent(npPlay_, true);
    lv_obj_set_style_radius(npPlay_, LV_RADIUS_CIRCLE, 0);
    Ui::iconButton(c, LV_SYMBOL_NEXT, [](void *) { MusicPlayer::next(); }, nullptr, 46);
    npRepeat_ = Ui::iconButton(c, LV_SYMBOL_LOOP, [](void *ud) {
      Repeat r = MusicPlayer::repeat();
      MusicPlayer::setRepeat(r == Repeat::Off ? Repeat::All : (r == Repeat::All ? Repeat::One : Repeat::Off));
      static_cast<MusicApp *>(ud)->paintModes();
    }, this, 40);

    lv_obj_t *b = Ui::row(body_, 8);
    lv_obj_set_width(b, lv_pct(100));
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    npFav_ = Ui::vecButton(b, IconId::Star, [](void *ud) {
      int id = MusicPlayer::current();
      const MusicLib::Track *t = MusicLib::track(id);
      if (!t) return;
      MusicLib::setFav(id, !t->fav);
      static_cast<MusicApp *>(ud)->paintModes();
    }, this, 40);
    lv_obj_t *vl = Ui::label(b, LV_SYMBOL_VOLUME_MAX, Theme::muted());
    (void)vl;
    lv_obj_t *vol = lv_slider_create(b);
    lv_obj_set_height(vol, 6);
    lv_obj_set_width(vol, 10);
    lv_obj_set_flex_grow(vol, 1);
    lv_slider_set_range(vol, 0, 100);
    lv_slider_set_value(vol, AudioService::volume(), LV_ANIM_OFF);
    lv_obj_set_style_bg_color(vol, Theme::pal().divider, LV_PART_MAIN);
    lv_obj_set_style_bg_color(vol, Theme::pal().text, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(vol, Theme::pal().text, LV_PART_KNOB);
    lv_obj_set_style_pad_all(vol, 4, LV_PART_KNOB);
    lv_obj_add_event_cb(
        vol,
        [](lv_event_t *e) { AudioService::setVolume((uint8_t)lv_slider_get_value(lv_event_get_target(e))); },
        LV_EVENT_VALUE_CHANGED, nullptr);
    lv_obj_add_event_cb(
        vol,
        [](lv_event_t *e) {
          int v = lv_slider_get_value(lv_event_get_target(e));
          Settings::update([v](SysSettings &st) { st.vol = (uint8_t)v; });
        },
        LV_EVENT_RELEASED, nullptr);
    Ui::iconButton(b, LV_SYMBOL_LIST, [](void *ud) { static_cast<MusicApp *>(ud)->push(Page::Queue); }, this, 40);
    paintModes();
    refreshNow(true);
  }

  void paintModes() {
    if (!npShuffle_) return;
    Ui::styleAsAccent(npShuffle_, MusicPlayer::shuffle());
    Repeat r = MusicPlayer::repeat();
    Ui::setButtonText(npRepeat_, r == Repeat::One ? LV_SYMBOL_LOOP "1" : LV_SYMBOL_LOOP);
    Ui::styleAsAccent(npRepeat_, r != Repeat::Off);
    const MusicLib::Track *t = MusicLib::track(MusicPlayer::current());
    Ui::styleAsAccent(npFav_, t && t->fav);
  }

  void refreshNow(bool force) {
    if (!npTitle_) return;
    int cur = MusicPlayer::current();
    const MusicLib::Track *t = MusicLib::track(cur);
    if (force || cur != shownCur_) {
      shownCur_ = cur;
      if (t) {
        lv_label_set_text(npTitle_, t->title);
        char sub[128];
        if (t->album[0]) snprintf(sub, sizeof(sub), "%s  \xE2\x80\x94  %s", MusicLib::artistOf(*t), t->album);
        else strlcpy(sub, MusicLib::artistOf(*t), sizeof(sub));
        lv_label_set_text(npSub_, sub);
      } else {
        lv_label_set_text(npTitle_, "Nothing playing");
        lv_label_set_text(npSub_, MusicLib::count() ? "Pick a song in the Library" : "No music found yet");
      }
      chipsFor_ = 0;
      lv_obj_clean(npChips_);
      paintModes();
      loadArt(cur);
    }
    // format chips once the decoder reports the stream format
    AudioService::TrackFormat f = AudioService::trackFormat();
    uint32_t key = t ? (f.rate ? f.rate ^ (f.bitrate << 1) ^ (uint32_t)cur << 24 : (uint32_t)cur + 1) : 0;
    if (t && key != chipsFor_ && MusicPlayer::active()) {
      chipsFor_ = key;
      lv_obj_clean(npChips_);
      char a[24];
      chip(npChips_, t->mp3 ? "MP3" : (t->flac ? "FLAC" : "WAV"));
      if (t->flac && (f.bits || t->bits)) {
        snprintf(a, sizeof(a), "%u-bit", (unsigned)(f.bits ? f.bits : t->bits));
        chip(npChips_, a);
      }
      uint32_t br = f.rate && f.bitrate ? f.bitrate : t->bitrate;
      if (br) {
        snprintf(a, sizeof(a), "%lu kbps%s", (unsigned long)(br / 1000),
                 (!t->flac && (f.rate ? f.vbr : t->vbr)) ? " VBR" : "");
        chip(npChips_, a);
      }
      uint32_t rate = f.rate ? f.rate : t->rate;
      if (rate) {
        fmtRate(rate, a, sizeof(a));
        chip(npChips_, a);
      }
      uint8_t ch = f.channels ? f.channels : t->channels;
      if (ch) chip(npChips_, ch == 1 ? "Mono" : "Stereo");
    }
    uint32_t pos = MusicPlayer::active() ? AudioService::positionMs() : 0;
    uint32_t dur = MusicPlayer::active() && AudioService::durationMs() ? AudioService::durationMs() : (t ? t->durMs : 0);
    char a[16], b[18];
    MusicLib::fmtDuration(pos, a, sizeof(a));
    b[0] = '-';
    MusicLib::fmtDuration(dur > pos ? dur - pos : 0, b + 1, sizeof(b) - 1);
    lv_label_set_text(npPos_, a);
    lv_label_set_text(npDur_, b);
    if (!seeking_) lv_slider_set_value(npSeek_, dur ? (int32_t)((uint64_t)pos * 1000 / dur) : 0, LV_ANIM_OFF);
    Ui::setButtonText(npPlay_, MusicPlayer::playing() ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
  }

  void onSeek(lv_event_t *e) {
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
      seeking_ = true;
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
      seeking_ = false;
      uint32_t dur = AudioService::durationMs();
      if (MusicPlayer::active() && dur)
        AudioService::seekMs((uint32_t)((uint64_t)dur * (uint32_t)lv_slider_get_value(npSeek_) / 1000));
    }
  }

  void nowMenu(int k) {
    const MusicLib::Track *t = MusicLib::track(menuId_);
    if (!t) return;
    switch (k) {
    case 0: addToPlaylist(menuId_); break;
    case 1: songInfo(menuId_); break;
    case 2: push(Page::Tracks, List::Album, menuId_, MusicLib::albumOf(*t)); break;
    case 3: push(Page::Tracks, List::Artist, menuId_, MusicLib::artistOf(*t)); break;
    case 4: push(Page::Eq); break;
    default: push(Page::Sleep); break;
    }
  }

  // album art: embedded ID3 picture decoded off the UI task
  void releaseArt() {
    if (artJob_) WebImage::release(artJob_);
    artJob_ = nullptr;
    if (artPx_) {
      if (npArt_) {
        lv_obj_t *img = lv_obj_get_child(npArt_, 1);
        if (img) lv_obj_del(img);
      }
      lv_img_cache_invalidate_src(&artDsc_);
      heap_caps_free(artPx_);
      artPx_ = nullptr;
    }
    if (npArtIcon_) lv_obj_clear_flag(npArtIcon_, LV_OBJ_FLAG_HIDDEN);
    artFor_ = -1;
  }

  void loadArt(int id) {
    if (id == artFor_ && (artJob_ || artPx_)) return;
    releaseArt();
    artFor_ = id;
    size_t len = 0;
    uint8_t *data = MusicLib::readArt(id, len);
    if (!data) return;
    const char *why = nullptr;
    artJob_ = WebImage::start(data, len, kArt, kArt, Theme::pal().tile, &why);
  }

  void pollArt() {
    if (!artJob_ || !npArt_) return;
    WebImage::State st = WebImage::state(artJob_);
    if (st == WebImage::State::Running) return;
    if (st == WebImage::State::Done) {
      int w = 0, h = 0;
      artPx_ = WebImage::takePixels(artJob_, w, h);
      if (artPx_) {
        memset(&artDsc_, 0, sizeof(artDsc_));
        artDsc_.header.cf = LV_IMG_CF_TRUE_COLOR;
        artDsc_.header.w = (uint32_t)w;
        artDsc_.header.h = (uint32_t)h;
        artDsc_.data_size = (uint32_t)(w * h * (int)sizeof(lv_color_t));
        artDsc_.data = reinterpret_cast<const uint8_t *>(artPx_);
        lv_obj_t *img = lv_img_create(npArt_);
        lv_img_set_src(img, &artDsc_);
        lv_obj_center(img);
        lv_obj_add_flag(npArtIcon_, LV_OBJ_FLAG_HIDDEN);
      }
    }
    WebImage::release(artJob_);
    artJob_ = nullptr;
  }

  // ---------------------------------------------------------------- library
  void buildLibrary() {
    search_ = Ui::input(body_, "Search songs, artists, albums");
    lv_obj_set_width(search_, lv_pct(100));
    if (query_[0]) lv_textarea_set_text(search_, query_);
    Ui::onInputChanged(search_, [](void *ud) {
      auto *s = static_cast<MusicApp *>(ud);
      strlcpy(s->query_, lv_textarea_get_text(s->search_), sizeof(s->query_));
      s->fillLibrary();
    }, this);
    status_ = Ui::label(body_, "", Theme::small());
    updateStatus();
    results_ = Ui::plain(body_);
    lv_obj_set_size(results_, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(results_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(results_, 6, 0);
    fillLibrary();
  }

  void navRow(lv_obj_t *parent, const char *title, IconId icon, const char *sub, Page p, List l) {
    Ui::RowOpts o;
    o.icon = icon;
    o.subtitle = sub;
    o.chevron = true;
    lv_obj_t *r = Ui::listRow(parent, title, o, nullptr, nullptr);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(r, (void *)(intptr_t)(((int)p << 8) | (int)l));
    lv_obj_add_event_cb(
        r,
        [](lv_event_t *e) {
          int v = posOf(e);
          Page pg = (Page)(v >> 8);
          List ls = (List)(v & 0xFF);
          MusicApp *s = self(e);
          const char *names[] = {"Songs", "Favorites", "Recently Played", "Albums", "Artists", "Folders"};
          if (pg == Page::Groups) s->push(pg, ls, 0, names[(int)ls]);
          else if (pg == Page::Tracks) s->push(pg, ls, 0, names[(int)ls]);
          else s->push(pg);
        },
        LV_EVENT_CLICKED, this);
  }

  void fillLibrary() {
    if (!results_ || !ids_ || !grpFirst_ || !grpCount_) return;
    lv_obj_clean(results_);
    listBox_ = moreBtn_ = nullptr;
    n_ = shown_ = 0; // the old rows are gone
    if (query_[0]) {
      n_ = 0;
      for (int i = 0; i < MusicLib::count() && n_ < kMaxIds; ++i) {
        const MusicLib::Track *t = MusicLib::track(i);
        if (!t) continue;
        if (Kit::containsNoCase(t->title, query_) || Kit::containsNoCase(t->artist, query_) ||
            Kit::containsNoCase(t->album, query_))
          ids_[n_++] = (uint16_t)i;
      }
      char s[40];
      snprintf(s, sizeof(s), "%d %s", n_, n_ == 1 ? "song" : "songs");
      Ui::sectionTitle(results_, s);
      if (!n_) {
        Ui::labelWrap(results_, "Nothing matches. Search looks at titles, artists and albums.", Theme::small());
        return;
      }
      listBox_ = results_;
      shown_ = 0;
      fillRows();
      return;
    }
    int albums = MusicLib::groups(Group::Album, grpFirst_, grpCount_, kMaxIds);
    int artists = MusicLib::groups(Group::Artist, grpFirst_, grpCount_, kMaxIds);
    int folders = MusicLib::groups(Group::Folder, grpFirst_, grpCount_, kMaxIds);
    int favs = MusicLib::favorites(ids_, kMaxIds);
    int recent = MusicLib::recent(ids_, kMaxIds);
    char a[32], b[32], c[32], d[32], e[32], f[32], g[32];
    snprintf(a, sizeof(a), "%d songs", MusicLib::count());
    snprintf(b, sizeof(b), "%d albums", albums);
    snprintf(c, sizeof(c), "%d artists", artists);
    snprintf(d, sizeof(d), "%d folders", folders);
    snprintf(e, sizeof(e), "%d songs", favs);
    snprintf(f, sizeof(f), "%d songs", recent);
    snprintf(g, sizeof(g), "%d playlists", MusicLib::playlistCount());
    navRow(results_, "Songs", IconId::Music, a, Page::Tracks, List::All);
    navRow(results_, "Albums", IconId::Photos, b, Page::Groups, List::Album);
    navRow(results_, "Artists", IconId::Person, c, Page::Groups, List::Artist);
    navRow(results_, "Folders", IconId::Files, d, Page::Groups, List::Folder);
    navRow(results_, "Favorites", IconId::Star, e, Page::Tracks, List::Favorites);
    navRow(results_, "Recently Played", IconId::Clock, f, Page::Tracks, List::Recent);
    navRow(results_, "Playlists", IconId::Bookmarks, g, Page::Playlists, List::All);
  }

  // ---------------------------------------------------------------- track lists
  int collect(const Nav &n) {
    switch (n.list) {
    case List::Favorites: return MusicLib::favorites(ids_, kMaxIds);
    case List::Recent: return MusicLib::recent(ids_, kMaxIds);
    case List::Album: return MusicLib::members(Group::Album, n.param, ids_, kMaxIds);
    case List::Artist: return MusicLib::members(Group::Artist, n.param, ids_, kMaxIds);
    case List::Folder: return MusicLib::members(Group::Folder, n.param, ids_, kMaxIds);
    case List::Playlist: return MusicLib::playlistTracks(n.param, ids_, kMaxIds);
    default: {
      int c = MusicLib::count() < kMaxIds ? MusicLib::count() : kMaxIds;
      for (int i = 0; i < c; ++i) ids_[i] = (uint16_t)i;
      return c;
    }
    }
  }

  void buildTracks() {
    if (!ids_) return;
    const Nav &nav = top();
    if (nav.list == List::Playlist && nav.param >= MusicLib::playlistCount()) {
      onBack();
      return;
    }
    n_ = collect(nav);
    uint32_t total = 0;
    for (int i = 0; i < n_; ++i)
      if (const MusicLib::Track *t = MusicLib::track(ids_[i])) total += t->durMs;
    char d[16], s[64];
    MusicLib::fmtDuration(total, d, sizeof(d));
    const MusicLib::Track *firstT = n_ ? MusicLib::track(ids_[0]) : nullptr;
    if (nav.list == List::Album && firstT) {
      if (firstT->year) snprintf(s, sizeof(s), "%s  \xE2\x80\xA2  %u  \xE2\x80\xA2  %d songs, %s",
                                 MusicLib::artistOf(*firstT), firstT->year, n_, d);
      else snprintf(s, sizeof(s), "%s  \xE2\x80\xA2  %d songs, %s", MusicLib::artistOf(*firstT), n_, d);
    } else {
      snprintf(s, sizeof(s), "%d %s, %s", n_, n_ == 1 ? "song" : "songs", d);
    }
    Ui::label(body_, s, Theme::small());
    if (n_ == 0) {
      const char *msg = "No songs here yet.";
      if (nav.list == List::Favorites) msg = "Tap the star next to a song to add it to your favorites.";
      else if (nav.list == List::Recent) msg = "Songs you play show up here.";
      else if (nav.list == List::Playlist) msg = "Add songs from the Library with the ... button next to a song.";
      else if (MusicLib::scanning()) msg = "Still scanning for music...";
      Ui::emptyState(body_, nav.list == List::Favorites ? IconId::Star : IconId::Music, msg);
      return;
    }
    lv_obj_t *r = Ui::row(body_, 8);
    lv_obj_set_width(r, lv_pct(100));
    lv_obj_t *play = Ui::button(r, LV_SYMBOL_PLAY " Play", true, [](void *ud) {
      auto *s = static_cast<MusicApp *>(ud);
      MusicPlayer::setShuffle(false);
      MusicPlayer::playIds(s->ids_, s->n_, 0, false);
    }, this);
    lv_obj_set_flex_grow(play, 1);
    lv_obj_t *shuf = Ui::button(r, LV_SYMBOL_SHUFFLE " Shuffle", false, [](void *ud) {
      auto *s = static_cast<MusicApp *>(ud);
      MusicPlayer::playIds(s->ids_, s->n_, (int)Kit::randBelow((uint32_t)s->n_), true);
    }, this);
    lv_obj_set_flex_grow(shuf, 1);
    listBox_ = body_;
    shown_ = 0;
    fillRows();
  }

  // custom song row: icon or track number, title, artist + length, star, "..."
  lv_obj_t *trackRow(lv_obj_t *parent, int pos, int id) {
    const MusicLib::Track *t = MusicLib::track(id);
    if (!t) return nullptr;
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    lv_obj_add_style(r, Theme::card(), 0);
    lv_obj_add_style(r, Theme::btnPressed(), LV_STATE_PRESSED);
    lv_obj_set_size(r, lv_pct(100), 56);
    lv_obj_set_style_radius(r, 12, 0);
    lv_obj_set_style_pad_hor(r, 8, 0);
    lv_obj_set_style_pad_ver(r, 0, 0);
    lv_obj_set_style_pad_column(r, 8, 0);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(r, (void *)(intptr_t)pos);
    lv_obj_add_event_cb(r, [](lv_event_t *e) { self(e)->rowTapped(posOf(e)); }, LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(
        r,
        [](lv_event_t *e) {
          lv_indev_wait_release(lv_indev_get_act());
          self(e)->rowMenu(posOf(e));
        },
        LV_EVENT_LONG_PRESSED, this);

    lv_obj_t *box = Ui::plain(r);
    lv_obj_set_size(box, 36, 36);
    lv_obj_set_style_radius(box, 10, 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(box, Theme::pal().pressed, 0);
    if (top().list == List::Album && top().page == Page::Tracks && t->trackNo) {
      char num[8];
      snprintf(num, sizeof(num), "%u", t->trackNo);
      lv_obj_t *l = Ui::label(box, num, Theme::muted());
      lv_obj_center(l);
    } else {
      lv_obj_t *ic = VectorIcons::create(box, IconId::Music, 18, Theme::iconMuted());
      lv_obj_center(ic);
    }
    lv_obj_t *col = Ui::plain(r);
    lv_obj_set_width(col, 10);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 2, 0);
    lv_obj_t *tl = Ui::label(col, t->title, Theme::text());
    lv_label_set_long_mode(tl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(tl, lv_pct(100));
    char sub[96], d[16];
    MusicLib::fmtDuration(t->durMs, d, sizeof(d));
    snprintf(sub, sizeof(sub), "%s  \xE2\x80\xA2  %s", MusicLib::artistOf(*t), d);
    lv_obj_t *sl = Ui::label(col, sub, Theme::small());
    lv_label_set_long_mode(sl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(sl, lv_pct(100));

    lv_obj_t *star = VectorIcons::create(r, IconId::Star, 20, t->fav ? Theme::iconAccent() : Theme::iconMuted());
    lv_obj_add_flag(star, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(star, 10);
    lv_obj_set_user_data(star, (void *)(intptr_t)pos);
    lv_obj_add_event_cb(star, [](lv_event_t *e) { self(e)->toggleStar(posOf(e), lv_event_get_current_target(e)); },
                        LV_EVENT_CLICKED, this);
    lv_obj_t *more = Ui::label(r, "...", Theme::muted());
    lv_obj_set_style_text_font(more, Theme::font16(), 0);
    lv_obj_add_flag(more, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(more, 12);
    lv_obj_set_user_data(more, (void *)(intptr_t)pos);
    lv_obj_add_event_cb(more, [](lv_event_t *e) { self(e)->rowMenu(posOf(e)); }, LV_EVENT_CLICKED, this);
    return r;
  }

  void paintRow(int pos) {
    lv_obj_t *r = rows_[pos];
    if (!r) return;
    int id = ids_[pos];
    bool cur;
    if (top().page == Page::Queue) cur = pos + base_ == MusicPlayer::queue().pos();
    else cur = id == MusicPlayer::current();
    lv_obj_t *box = lv_obj_get_child(r, 0);
    lv_obj_t *tl = lv_obj_get_child(lv_obj_get_child(r, 1), 0);
    lv_obj_set_style_bg_color(box, cur ? Theme::pal().accent : Theme::pal().pressed, 0);
    lv_obj_t *ic = lv_obj_get_child(box, 0);
    if (lv_obj_check_type(ic, &lv_img_class)) {
      lv_obj_remove_style(ic, Theme::iconMuted(), 0);
      lv_obj_remove_style(ic, Theme::iconInk(), 0);
      lv_obj_add_style(ic, cur ? Theme::iconInk() : Theme::iconMuted(), 0);
    } else {
      lv_obj_set_style_text_color(ic, cur ? Theme::pal().ink : Theme::pal().muted, 0);
    }
    lv_obj_set_style_text_color(tl, cur ? Theme::pal().accent : Theme::pal().text, 0);
  }

  void fillRows() {
    if (!listBox_ || !ids_ || !rows_) return;
    if (moreBtn_) {
      lv_obj_del(moreBtn_);
      moreBtn_ = nullptr;
    }
    int end = shown_ + kBatch < n_ ? shown_ + kBatch : n_;
    for (int i = shown_; i < end; ++i) {
      rows_[i] = trackRow(listBox_, i, ids_[i]);
      paintRow(i);
    }
    shown_ = end;
    if (shown_ < n_) {
      char t[40];
      snprintf(t, sizeof(t), "Show more (%d)", n_ - shown_);
      moreBtn_ = Ui::button(listBox_, t, false, [](void *ud) { lv_async_call(asyncFillRows, ud); }, this);
      lv_obj_set_width(moreBtn_, lv_pct(100));
    }
  }

  void repaintRows() {
    for (int i = 0; i < shown_; ++i) paintRow(i);
  }

  void rowTapped(int pos) {
    if (pos < 0 || pos >= n_) return;
    if (top().page == Page::Queue) {
      MusicPlayer::jump(pos + base_);
      return;
    }
    MusicPlayer::playIds(ids_, n_, pos, false);
  }

  void toggleStar(int pos, lv_obj_t *img) {
    if (pos < 0 || pos >= n_) return;
    int id = ids_[pos];
    const MusicLib::Track *t = MusicLib::track(id);
    if (!t) return;
    bool on = !t->fav;
    MusicLib::setFav(id, on);
    lv_obj_remove_style(img, Theme::iconAccent(), 0);
    lv_obj_remove_style(img, Theme::iconMuted(), 0);
    lv_obj_add_style(img, on ? Theme::iconAccent() : Theme::iconMuted(), 0);
    Toast::show(ToastKind::Info, on ? "Added to favorites" : "Removed from favorites");
  }

  void rowMenu(int pos) {
    if (!ids_ || pos < 0 || pos >= n_) return;
    menuPos_ = pos;
    menuId_ = ids_[pos];
    const MusicLib::Track *t = MusicLib::track(menuId_);
    if (!t) return;
    if (top().page == Page::Queue) {
      static const char *const items[] = {"Play now", "Move up", "Move down", "Remove from up next", "Song info"};
      Ui::actionSheet(t->title, items, 5, [](void *ud, int k) { static_cast<MusicApp *>(ud)->queueRowMenu(k); }, this);
      return;
    }
    if (top().list == List::Playlist && top().page == Page::Tracks) {
      static const char *const items[] = {"Play next", "Add to up next", "Add to playlist", "Song info",
                                          "Go to album", "Go to artist", "Remove from playlist"};
      Ui::actionSheet(t->title, items, 7, [](void *ud, int k) { static_cast<MusicApp *>(ud)->trackMenu(k); }, this);
      return;
    }
    static const char *const items[] = {"Play next", "Add to up next", "Add to playlist", "Song info", "Go to album",
                                        "Go to artist"};
    Ui::actionSheet(t->title, items, 6, [](void *ud, int k) { static_cast<MusicApp *>(ud)->trackMenu(k); }, this);
  }

  void trackMenu(int k) {
    const MusicLib::Track *t = MusicLib::track(menuId_);
    if (!t) return;
    switch (k) {
    case 0:
      MusicPlayer::playNext(menuId_);
      Toast::show(ToastKind::Success, "Plays next");
      break;
    case 1:
      MusicPlayer::addToQueue(menuId_);
      Toast::show(ToastKind::Success, "Added to up next");
      break;
    case 2: addToPlaylist(menuId_); break;
    case 3: songInfo(menuId_); break;
    case 4: push(Page::Tracks, List::Album, menuId_, MusicLib::albumOf(*t)); break;
    case 5: push(Page::Tracks, List::Artist, menuId_, MusicLib::artistOf(*t)); break;
    default:
      if (MusicLib::playlistRemoveAt(top().param, menuPos_)) go();
      break;
    }
  }

  void listMenu(int k) {
    if (!n_) return;
    if (k == 0) {
      MusicPlayer::playIds(ids_, n_, (int)Kit::randBelow((uint32_t)n_), true);
      return;
    }
    int added = 0;
    for (int i = 0; i < n_; ++i) {
      if (MusicPlayer::queue().count() >= oslogic::PlayQueue::kCap) break;
      MusicPlayer::addToQueue(ids_[i]);
      ++added;
    }
    char s[48];
    snprintf(s, sizeof(s), "%d songs added to up next", added);
    Toast::show(ToastKind::Success, s);
  }

  void songInfo(int id) {
    const MusicLib::Track *t = MusicLib::track(id);
    if (!t) return;
    char d[16], rate[16], kb[24], txt[640];
    MusicLib::fmtDuration(t->durMs, d, sizeof(d));
    fmtRate(t->rate, rate, sizeof(rate));
    if (t->size >= 1024 * 1024) snprintf(kb, sizeof(kb), "%.1f MB", t->size / 1048576.0);
    else snprintf(kb, sizeof(kb), "%lu KB", (unsigned long)((t->size + 1023) / 1024));
    char fmt[48];
    if (t->mp3) snprintf(fmt, sizeof(fmt), "MP3, %lu kbps%s", (unsigned long)(t->bitrate / 1000), t->vbr ? " VBR" : "");
    else if (t->flac) snprintf(fmt, sizeof(fmt), "FLAC, %u-bit, %lu kbps", t->bits, (unsigned long)(t->bitrate / 1000));
    else snprintf(fmt, sizeof(fmt), "WAV, %u-bit PCM", t->bits);
    char extra[40] = "";
    if (t->trackNo && t->year) snprintf(extra, sizeof(extra), "Track %u, %u\n", t->trackNo, t->year);
    else if (t->trackNo) snprintf(extra, sizeof(extra), "Track %u\n", t->trackNo);
    else if (t->year) snprintf(extra, sizeof(extra), "Year %u\n", t->year);
    snprintf(txt, sizeof(txt), "%s\n%s\n%s%s\n%s, %s\nLength %s, %s\n%s%s", MusicLib::artistOf(*t), MusicLib::albumOf(*t),
             extra, fmt, rate, t->channels == 1 ? "mono" : "stereo", d, kb, t->path,
             t->artLen ? "\nHas cover art" : "");
    Ui::info(t->title, txt);
  }

  void addToPlaylist(int id) {
    menuId_ = id;
    int n = MusicLib::playlistCount();
    for (int i = 0; i < n; ++i) sheetItems_[i] = MusicLib::playlistName(i);
    sheetItems_[n] = "New playlist...";
    Ui::actionSheet("Add to playlist", sheetItems_, n + 1,
                    [](void *ud, int k) {
                      auto *s = static_cast<MusicApp *>(ud);
                      if (k < MusicLib::playlistCount()) {
                        if (MusicLib::playlistAdd(k, s->menuId_)) Toast::show(ToastKind::Success, "Added to playlist");
                        else Toast::show(ToastKind::Error, "The playlist is full");
                        return;
                      }
                      Ui::prompt("New playlist", "", "Create", [](void *u, const char *name) {
                        auto *me = static_cast<MusicApp *>(u);
                        int p = MusicLib::playlistCreate(name);
                        if (p < 0) {
                          Toast::show(ToastKind::Error, name[0] ? "Too many playlists" : "Enter a name");
                          return;
                        }
                        if (me->menuId_ >= 0) MusicLib::playlistAdd(p, me->menuId_);
                        Toast::show(ToastKind::Success, "Playlist created");
                        if (me->top().page == Page::Playlists) me->go();
                      }, s);
                    },
                    this);
  }

  // ---------------------------------------------------------------- groups
  void buildGroups() {
    if (!grpFirst_ || !grpCount_) return;
    Group g = top().list == List::Artist ? Group::Artist : (top().list == List::Folder ? Group::Folder : Group::Album);
    nGrp_ = MusicLib::groups(g, grpFirst_, grpCount_, kMaxIds);
    if (!nGrp_) {
      Ui::emptyState(body_, IconId::Music, MusicLib::scanning() ? "Still scanning for music..." : "No music found yet.");
      return;
    }
    grpShown_ = 0;
    fillGroups();
  }

  void fillGroups() {
    if (!grpFirst_ || !grpCount_) return;
    if (moreBtn_) {
      lv_obj_del(moreBtn_);
      moreBtn_ = nullptr;
    }
    List l = top().list;
    int end = grpShown_ + kBatch < nGrp_ ? grpShown_ + kBatch : nGrp_;
    for (int i = grpShown_; i < end; ++i) {
      const MusicLib::Track *t = MusicLib::track(grpFirst_[i]);
      if (!t) continue;
      char name[64], sub[80];
      if (l == List::Folder) MusicLib::folderOf(*t, name, sizeof(name));
      else strlcpy(name, l == List::Artist ? MusicLib::artistOf(*t) : MusicLib::albumOf(*t), sizeof(name));
      if (l == List::Album) snprintf(sub, sizeof(sub), "%s  \xE2\x80\xA2  %u songs", MusicLib::artistOf(*t), grpCount_[i]);
      else snprintf(sub, sizeof(sub), "%u %s", grpCount_[i], grpCount_[i] == 1 ? "song" : "songs");
      Ui::RowOpts o;
      o.icon = l == List::Artist ? IconId::Person : (l == List::Folder ? IconId::Files : IconId::Music);
      o.subtitle = sub;
      o.chevron = true;
      lv_obj_t *r = Ui::listRow(body_, name, o, nullptr, nullptr);
      lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_set_user_data(r, (void *)(intptr_t)i);
      lv_obj_add_event_cb(r, [](lv_event_t *e) { self(e)->openGroup(posOf(e)); }, LV_EVENT_CLICKED, this);
    }
    grpShown_ = end;
    if (grpShown_ < nGrp_) {
      char t[40];
      snprintf(t, sizeof(t), "Show more (%d)", nGrp_ - grpShown_);
      moreBtn_ = Ui::button(body_, t, false, [](void *ud) { lv_async_call(asyncFillGroups, ud); }, this);
      lv_obj_set_width(moreBtn_, lv_pct(100));
    }
  }

  void openGroup(int i) {
    if (!grpFirst_ || i < 0 || i >= nGrp_) return;
    const MusicLib::Track *t = MusicLib::track(grpFirst_[i]);
    if (!t) return;
    List l = top().list;
    char name[64];
    if (l == List::Folder) MusicLib::folderOf(*t, name, sizeof(name));
    else strlcpy(name, l == List::Artist ? MusicLib::artistOf(*t) : MusicLib::albumOf(*t), sizeof(name));
    push(Page::Tracks, l, grpFirst_[i], name);
  }

  // ---------------------------------------------------------------- playlists
  void buildPlaylists() {
    lv_obj_t *nb = Ui::button(body_, LV_SYMBOL_PLUS " New playlist", true, [](void *ud) {
      static_cast<MusicApp *>(ud)->menuId_ = -1;
      Ui::prompt("New playlist", "", "Create", [](void *u, const char *name) {
        if (MusicLib::playlistCreate(name) < 0) Toast::show(ToastKind::Error, name[0] ? "Too many playlists" : "Enter a name");
        else static_cast<MusicApp *>(u)->go();
      }, ud);
    }, this);
    lv_obj_set_width(nb, lv_pct(100));
    int n = MusicLib::playlistCount();
    if (!n) {
      Ui::emptyState(body_, IconId::Bookmarks, "No playlists yet. Create one, then add songs with the ... button next "
                                               "to any song.");
      return;
    }
    for (int i = 0; i < n; ++i) {
      char sub[32];
      int c = MusicLib::playlistSize(i);
      snprintf(sub, sizeof(sub), "%d %s", c, c == 1 ? "song" : "songs");
      Ui::RowOpts o;
      o.icon = IconId::Bookmarks;
      o.subtitle = sub;
      o.chevron = true;
      lv_obj_t *r = Ui::listRow(body_, MusicLib::playlistName(i), o, nullptr, nullptr);
      lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_set_user_data(r, (void *)(intptr_t)i);
      lv_obj_add_event_cb(
          r, [](lv_event_t *e) { self(e)->push(Page::Tracks, List::Playlist, posOf(e), MusicLib::playlistName(posOf(e))); },
          LV_EVENT_CLICKED, this);
    }
  }

  void playlistMenu(int k) {
    int p = top().param;
    if (k == 0) {
      if (n_) MusicPlayer::playIds(ids_, n_, (int)Kit::randBelow((uint32_t)n_), true);
    } else if (k == 1) {
      Ui::prompt("Rename playlist", MusicLib::playlistName(p), "Rename", [](void *ud, const char *name) {
        auto *s = static_cast<MusicApp *>(ud);
        if (!MusicLib::playlistRename(s->top().param, name)) return;
        strlcpy(s->top().title, name, sizeof(s->top().title));
        s->go();
      }, this);
    } else {
      Ui::confirm("Delete playlist", "Delete this playlist? The songs themselves stay on the device.", "Delete",
                  [](void *ud) {
                    auto *s = static_cast<MusicApp *>(ud);
                    MusicLib::playlistDelete(s->top().param);
                    s->onBack();
                  },
                  this, true);
    }
  }

  // ---------------------------------------------------------------- queue
  void buildQueue() {
    if (!ids_) return;
    const oslogic::PlayQueue &q = MusicPlayer::queue();
    if (q.count() == 0) {
      Ui::emptyState(body_, IconId::Tasks, "Nothing queued. Play a song or an album, or add songs with \"Add to up "
                                           "next\".");
      return;
    }
    base_ = q.pos();
    n_ = 0;
    for (int i = base_; i < q.count() && n_ < kMaxIds; ++i) ids_[n_++] = q.at(i);
    char s[64];
    snprintf(s, sizeof(s), "Now playing, then %d more%s%s", n_ - 1, MusicPlayer::shuffle() ? "  \xE2\x80\xA2  shuffle" : "",
             MusicPlayer::repeat() == Repeat::All ? "  \xE2\x80\xA2  repeat" : "");
    Ui::label(body_, s, Theme::small());
    listBox_ = body_;
    shown_ = 0;
    fillRows();
  }

  void queueRowMenu(int k) {
    int qp = menuPos_ + base_;
    switch (k) {
    case 0: MusicPlayer::jump(qp); break;
    case 1: MusicPlayer::queueMove(qp, qp > 0 ? qp - 1 : 0); break;
    case 2: MusicPlayer::queueMove(qp, qp + 1 < MusicPlayer::queue().count() ? qp + 1 : qp); break;
    case 3: MusicPlayer::queueRemove(qp); break;
    default: songInfo(menuId_); return;
    }
    go();
  }

  void queueMenu(int k) {
    if (k == 1) {
      MusicPlayer::queueClearUpcoming();
      go();
      return;
    }
    Ui::prompt("Save as playlist", "Up Next", "Save", [](void *ud, const char *name) {
      int p = MusicLib::playlistCreate(name);
      if (p < 0) {
        Toast::show(ToastKind::Error, name[0] ? "Too many playlists" : "Enter a name");
        return;
      }
      const oslogic::PlayQueue &q = MusicPlayer::queue();
      int added = 0;
      for (int i = 0; i < q.count(); ++i)
        if (MusicLib::playlistAdd(p, q.at(i))) ++added;
      char s[48];
      snprintf(s, sizeof(s), "Saved %d songs", added);
      Toast::show(ToastKind::Success, s);
      (void)ud;
    }, this);
  }

  // ---------------------------------------------------------------- equalizer
  void buildEq() {
    eq_ = AudioService::savedEq();
    Ui::toggleRow(body_, "Equalizer", eq_.on, [](void *ud, int on) {
      auto *s = static_cast<MusicApp *>(ud);
      s->eq_.on = (uint8_t)on;
      s->applyEq(true);
    }, this);
    lv_obj_t *r = Ui::row(body_, 8);
    lv_obj_set_width(r, lv_pct(100));
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    eqPreset_ = Ui::dropdown(r, kPresetOpts, eq_.preset, [](void *ud, int i) {
      auto *s = static_cast<MusicApp *>(ud);
      if (i >= oslogic::kEqPresetCount) return; // Custom: keep the sliders as they are
      oslogic::eqPresetGains(i, s->eq_.gain);
      s->eq_.preset = (uint8_t)i;
      if (!s->eq_.on) s->eq_.on = 1;
      s->applyEq(true);
      s->go(); // sliders and the switch follow the preset
    }, this);
    lv_obj_set_flex_grow(eqPreset_, 1);
    Ui::button(r, "Reset", false, [](void *ud) {
      auto *s = static_cast<MusicApp *>(ud);
      uint8_t on = s->eq_.on;
      s->eq_ = oslogic::eqDefaults();
      s->eq_.on = on;
      s->applyEq(true);
      s->go();
    }, this);

    lv_obj_t *card = Ui::card(body_);
    lv_obj_set_height(card, kCurveH + 20);
    lv_obj_t *zero = lv_obj_create(card);
    lv_obj_remove_style_all(zero);
    lv_obj_set_size(zero, kCurveW, 1);
    lv_obj_set_style_bg_color(zero, Theme::pal().divider, 0);
    lv_obj_set_style_bg_opa(zero, LV_OPA_COVER, 0);
    lv_obj_align(zero, LV_ALIGN_CENTER, 0, 0);
    eqLine_ = lv_line_create(card);
    lv_obj_set_size(eqLine_, kCurveW, kCurveH);
    lv_obj_align(eqLine_, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_line_color(eqLine_, Theme::pal().accent, 0);
    lv_obj_set_style_line_width(eqLine_, 3, 0);
    lv_obj_set_style_line_rounded(eqLine_, true, 0);

    lv_obj_t *bands = Ui::row(body_, 0);
    lv_obj_set_width(bands, lv_pct(100));
    lv_obj_set_flex_align(bands, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
    for (int b = 0; b < oslogic::kEqBands; ++b) {
      lv_obj_t *col = Ui::plain(bands);
      lv_obj_set_size(col, 40, LV_SIZE_CONTENT);
      lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
      lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
      lv_obj_set_style_pad_row(col, 8, 0);
      eqVals_[b] = Ui::label(col, "", Theme::small());
      lv_obj_t *s = lv_slider_create(col);
      lv_obj_set_size(s, 8, 130);
      lv_slider_set_mode(s, LV_SLIDER_MODE_SYMMETRICAL);
      lv_slider_set_range(s, -oslogic::kEqMaxDb, oslogic::kEqMaxDb);
      lv_slider_set_value(s, eq_.gain[b], LV_ANIM_OFF);
      lv_obj_set_style_bg_color(s, Theme::pal().divider, LV_PART_MAIN);
      lv_obj_set_style_bg_color(s, Theme::pal().accent, LV_PART_INDICATOR);
      lv_obj_set_style_bg_color(s, Theme::pal().text, LV_PART_KNOB);
      lv_obj_set_style_pad_all(s, 6, LV_PART_KNOB);
      lv_obj_set_ext_click_area(s, 12);
      lv_obj_set_user_data(s, (void *)(intptr_t)b);
      lv_obj_add_event_cb(s, [](lv_event_t *e) { self(e)->bandChanged(posOf(e), false); }, LV_EVENT_VALUE_CHANGED, this);
      lv_obj_add_event_cb(s, [](lv_event_t *e) { self(e)->bandChanged(posOf(e), true); }, LV_EVENT_RELEASED, this);
      eqSliders_[b] = s;
      char f[8];
      uint16_t hz = oslogic::kEqFreqs[b];
      if (hz % 1000 && hz > 1000) snprintf(f, sizeof(f), "%u.%uk", (unsigned)(hz / 1000), (unsigned)(hz % 1000 / 100));
      else if (hz >= 1000) snprintf(f, sizeof(f), "%uk", (unsigned)(hz / 1000));
      else snprintf(f, sizeof(f), "%u", (unsigned)hz);
      Ui::label(col, f, Theme::small());
      showBand(b);
    }
    Ui::toggleRow(body_, "Bass boost", eq_.bass, [](void *ud, int on) {
      auto *s = static_cast<MusicApp *>(ud);
      s->eq_.bass = (uint8_t)on;
      s->applyEq(true);
    }, this);
    Ui::toggleRow(body_, "Loudness", eq_.loudness, [](void *ud, int on) {
      auto *s = static_cast<MusicApp *>(ud);
      s->eq_.loudness = (uint8_t)on;
      s->applyEq(true);
    }, this);
    Ui::labelWrap(body_, "Applies to MP3 and WAV music. The overall level is lowered as needed so boosted bands never "
                         "distort.",
                  Theme::small());
    drawCurve();
  }

  void showBand(int b) {
    char v[8];
    snprintf(v, sizeof(v), "%+d", eq_.gain[b]);
    lv_label_set_text(eqVals_[b], eq_.gain[b] ? v : "0");
  }

  void bandChanged(int b, bool released) {
    if (b < 0 || b >= oslogic::kEqBands || !eqSliders_[b]) return;
    eq_.gain[b] = (int8_t)lv_slider_get_value(eqSliders_[b]);
    eq_.preset = oslogic::kEqPresetCount; // Custom
    showBand(b);
    lv_dropdown_set_selected(eqPreset_, oslogic::kEqPresetCount);
    applyEq(released);
  }

  void applyEq(bool save) {
    AudioService::setEq(eq_);
    if (save) Settings::setBlob("music", "eq", &eq_, sizeof(eq_));
    drawCurve();
  }

  void drawCurve() {
    if (!eqLine_) return;
    eqView_.configure(eq_, 44100);
    for (int i = 0; i < kCurvePts; ++i) {
      float f = 20.0f * powf(1000.0f, (float)i / (kCurvePts - 1)); // 20 Hz .. 20 kHz
      float db = eqView_.responseDb(f) - 20.0f * log10f(eqView_.preGain());
      if (db > 15.0f) db = 15.0f;
      if (db < -15.0f) db = -15.0f;
      curve_[i].x = (lv_coord_t)(i * (kCurveW - 1) / (kCurvePts - 1));
      curve_[i].y = (lv_coord_t)(kCurveH / 2 - db * (kCurveH / 2 - 3) / 15.0f);
    }
    lv_line_set_points(eqLine_, curve_, kCurvePts);
  }

  // ---------------------------------------------------------------- sleep timer
  void buildSleep() {
    lv_obj_t *card = Ui::card(body_);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(card, 4, 0);
    VectorIcons::create(card, IconId::Moon, 36, Theme::iconAccent());
    sleepBig_ = Ui::label(card, "", Theme::big());
    sleepSub_ = Ui::label(card, "", Theme::small());
    struct Opt {
      const char *text;
      int mins; // -1 end of song
    };
    static const Opt opts[] = {{"Off", 0},        {"15 minutes", 15}, {"30 minutes", 30},          {"45 minutes", 45},
                               {"60 minutes", 60}, {"90 minutes", 90}, {"End of current song", -1}};
    int sel = !MusicPlayer::sleepOn() ? 0 : (MusicPlayer::sleepEndOfTrack() ? -1 : (int)MusicPlayer::sleepMinutes());
    for (const Opt &o : opts) {
      Ui::RowOpts ro;
      ro.right = o.mins == sel ? LV_SYMBOL_OK : nullptr;
      lv_obj_t *r = Ui::listRow(body_, o.text, ro, nullptr, nullptr);
      if (o.mins == sel) lv_obj_set_style_text_color(Ui::rowRight(r), Theme::pal().accent, 0);
      lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_set_user_data(r, (void *)(intptr_t)o.mins);
      lv_obj_add_event_cb(
          r,
          [](lv_event_t *e) {
            int m = posOf(e);
            if (m < 0) MusicPlayer::setSleepEndOfTrack();
            else MusicPlayer::setSleepMinutes((uint32_t)m);
            if (m != 0 && !MusicPlayer::active()) Toast::show(ToastKind::Info, "The timer starts now; play some music");
            self(e)->go();
          },
          LV_EVENT_CLICKED, this);
    }
    Ui::toggleRow(body_, "Fade out", MusicPlayer::fade(), [](void *, int on) { MusicPlayer::setFade(on != 0); }, nullptr);
    Ui::labelWrap(body_, "Fade out lowers the volume over the last 20 seconds, then pauses the music.", Theme::small());
    tickSleep();
  }

  void tickSleep() {
    if (!sleepBig_) return;
    char big[16], sub[64];
    if (!MusicPlayer::sleepOn()) {
      strlcpy(big, "Off", sizeof(big));
      strlcpy(sub, "Music plays until you stop it", sizeof(sub));
    } else if (MusicPlayer::sleepEndOfTrack()) {
      strlcpy(big, "End of song", sizeof(big));
      strlcpy(sub, "Music stops when this song ends", sizeof(sub));
    } else {
      MusicLib::fmtDuration(MusicPlayer::sleepLeftMs() + 999, big, sizeof(big));
      strlcpy(sub, "until the music pauses", sizeof(sub));
    }
    lv_label_set_text(sleepBig_, big);
    lv_label_set_text(sleepSub_, sub);
  }

  // ---------------------------------------------------------------- chiptune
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

  void buildChiptune() {
    Ui::sectionTitle(body_, "Songs");
    int n = AudioService::chiptuneCount();
    if (n > 16) n = 16;
    for (int i = 0; i < n; ++i) {
      Ui::RowOpts o;
      o.symbol = LV_SYMBOL_PLAY;
      o.subtitle = "4-voice chiptune (original)";
      lv_obj_t *r = Ui::listRow(body_, AudioService::chiptuneName(i), o, nullptr, nullptr);
      lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_set_user_data(r, (void *)(intptr_t)i);
      lv_obj_add_event_cb(
          r,
          [](lv_event_t *e) {
            MusicPlayer::release();
            AudioService::playChiptune((uint8_t)posOf(e));
          },
          LV_EVENT_CLICKED, this);
    }
    lv_obj_t *stop = Ui::button(body_, LV_SYMBOL_STOP " Stop", false, [](void *) { AudioService::stop(); }, nullptr);
    lv_obj_set_width(stop, lv_pct(100));

    Ui::sectionTitle(body_, "Sequencer");
    Ui::labelWrap(body_, "Rows: pulse 1, pulse 2, triangle (bass, one octave down), noise. Pick a note, then tap steps.",
                  Theme::small());
    lv_obj_t *ctl = Ui::row(body_, 6);
    lv_obj_set_flex_align(ctl, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    Ui::dropdown(ctl, kNoteOpts, noteIdx_, [](void *ud, int i) { static_cast<MusicApp *>(ud)->noteIdx_ = i; }, this);
    Ui::stepper(ctl, 60, 220, 5, pat_.bpm,
                [](void *ud, int v) {
                  auto *self = static_cast<MusicApp *>(ud);
                  self->pat_.bpm = (uint8_t)v;
                  self->savePattern();
                  if (AudioService::patternStep() >= 0) AudioService::playPattern(self->pat_, true);
                },
                this);
    Ui::label(ctl, "BPM", Theme::small());
    lv_obj_t *grid = Ui::plain(body_);
    lv_obj_set_size(grid, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_gap(grid, 2, 0);
    for (int v = 0; v < kVoices; ++v) {
      for (int s = 0; s < kSteps; ++s) {
        lv_obj_t *c = lv_obj_create(grid);
        lv_obj_remove_style_all(c);
        lv_obj_set_size(c, 16, 24);
        lv_obj_set_style_radius(c, 3, 0);
        lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(c, Theme::pal().text, 0);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        cells_[v][s] = c;
        lv_obj_set_user_data(c, (void *)(intptr_t)(v * kSteps + s));
        lv_obj_add_event_cb(
            c,
            [](lv_event_t *e) {
              int k = posOf(e);
              self(e)->toggleCell(k / kSteps, k % kSteps);
            },
            LV_EVENT_CLICKED, this);
        paintCell(v, s);
      }
    }
    lv_obj_t *r = Ui::row(body_, 6);
    lv_obj_set_width(r, lv_pct(100));
    patBtn_ = Ui::button(r, LV_SYMBOL_PLAY " Play pattern", true, [](void *ud) { static_cast<MusicApp *>(ud)->togglePattern(); }, this);
    lv_obj_set_flex_grow(patBtn_, 1);
    Ui::button(r, "Clear", false,
               [](void *ud) {
                 Ui::confirm("Clear pattern", "Remove every note from the sequencer?", "Clear",
                             [](void *u) {
                               auto *self = static_cast<MusicApp *>(u);
                               memset(self->pat_.notes, 0, sizeof(self->pat_.notes));
                               self->savePattern();
                               for (int v = 0; v < kVoices; ++v)
                                 for (int s = 0; s < kSteps; ++s) self->paintCell(v, s);
                               if (AudioService::patternStep() >= 0) AudioService::playPattern(self->pat_, true);
                             },
                             ud, true);
               },
               this);
  }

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
    if (pat_.notes[v][s] && v != 3) AudioService::playTone((uint16_t)(440.0f * powf(2.0f, (note - 69) / 12.0f)), 90, 60, v < 2);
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

  void tickChiptune() {
    if (!patBtn_) return;
    int8_t step = AudioService::patternStep();
    Ui::setButtonText(patBtn_, step >= 0 ? LV_SYMBOL_STOP " Stop pattern" : LV_SYMBOL_PLAY " Play pattern");
    if (step == lastStep_) return;
    for (int v = 0; v < kVoices; ++v) {
      if (lastStep_ >= 0 && cells_[v][lastStep_]) lv_obj_set_style_border_width(cells_[v][lastStep_], 0, 0);
      if (step >= 0 && cells_[v][step]) lv_obj_set_style_border_width(cells_[v][step], 2, 0);
    }
    lastStep_ = step;
  }

  // ---------------------------------------------------------------- recorder
  void buildRecorder() {
    AudioService::micMonitor(true);
    lv_obj_t *card = Ui::card(body_);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(card, 8, 0);
    recTime_ = Ui::label(card, "0:00", Theme::big());
    recLevel_ = Ui::progressBar(card, 240, 10);
    lv_bar_set_range(recLevel_, 0, 100);
    recBtn_ = Ui::button(card, LV_SYMBOL_AUDIO " Record", true, [](void *ud) { static_cast<MusicApp *>(ud)->toggleRecord(); }, this);
    lv_obj_set_width(recBtn_, 200);
    char where[80];
    snprintf(where, sizeof(where), "16 kHz mono WAV in %s", recDir());
    Ui::label(card, where, Theme::small());
    recList_ = Ui::plain(body_);
    lv_obj_set_size(recList_, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(recList_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(recList_, 6, 0);
    fillRecordings();
  }

  void fillRecordings() {
    if (!recList_ || !recs_) return;
    lv_obj_clean(recList_);
    nRecs_ = Storage::listDir(recDir(), recs_, kMaxRecs);
    if (nRecs_ < 0) nRecs_ = 0;
    int shown = 0;
    for (int i = nRecs_ - 1; i >= 0; --i) { // newest names last -> show newest first
      const DirEntry &e = recs_[i];
      if (e.isDir || !Storage::hasExt(e.name, "wav")) continue;
      char p[200], sub[48];
      Storage::joinPath(p, sizeof(p), recDir(), e.name);
      AudioService::WavInfo wi;
      uint32_t ms = 0;
      if (AudioService::probeWav(p, wi)) {
        uint32_t bps = wi.rate * wi.channels * (wi.bits / 8);
        if (bps) ms = (uint32_t)((uint64_t)wi.dataBytes * 1000 / bps);
      }
      char d[12];
      MusicLib::fmtDuration(ms, d, sizeof(d));
      snprintf(sub, sizeof(sub), "%s  \xE2\x80\xA2  %lu KB", d, (unsigned long)((e.size + 1023) / 1024));
      Ui::RowOpts o;
      o.symbol = LV_SYMBOL_PLAY;
      o.subtitle = sub;
      lv_obj_t *row = Ui::listRow(recList_, e.name, o, nullptr, nullptr);
      lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_set_user_data(row, (void *)(intptr_t)i);
      lv_obj_add_event_cb(row, [](lv_event_t *ev) { self(ev)->playRecording(posOf(ev)); }, LV_EVENT_CLICKED, this);
      lv_obj_add_event_cb(
          row,
          [](lv_event_t *ev) {
            lv_indev_wait_release(lv_indev_get_act());
            self(ev)->recMenu(posOf(ev));
          },
          LV_EVENT_LONG_PRESSED, this);
      ++shown;
    }
    if (!shown) Ui::emptyState(recList_, IconId::Mic, "No recordings yet. Long-press a recording to delete it.");
  }

  void playRecording(int i) {
    if (i < 0 || i >= nRecs_) return;
    char p[200];
    Storage::joinPath(p, sizeof(p), recDir(), recs_[i].name);
    MusicPlayer::release();
    AudioService::playWav(p);
  }

  void recMenu(int i) {
    if (!recs_ || i < 0 || i >= nRecs_) return;
    menuIdx_ = i;
    static const char *const items[] = {"Play", "Delete"};
    Ui::actionSheet(recs_[i].name, items, 2,
                    [](void *ud, int k) {
                      auto *self = static_cast<MusicApp *>(ud);
                      if (k == 0) {
                        self->playRecording(self->menuIdx_);
                        return;
                      }
                      Ui::confirm("Delete recording", "Delete this recording permanently?", "Delete",
                                  [](void *u) {
                                    auto *s = static_cast<MusicApp *>(u);
                                    if (!s->recs_ || s->menuIdx_ < 0 || s->menuIdx_ >= s->nRecs_) return;
                                    char p[200];
                                    Storage::joinPath(p, sizeof(p), recDir(), s->recs_[s->menuIdx_].name);
                                    if (AudioService::mainActive() && !MusicPlayer::active()) AudioService::stop();
                                    if (!Storage::remove(p)) Toast::show(ToastKind::Error, "Delete failed");
                                    lv_async_call(asyncRecs, s);
                                  },
                                  self, true);
                    },
                    this);
  }

  void toggleRecord() {
    if (AudioService::state() == AudioPlayState::Recording) {
      AudioService::stopRecord();
      Ui::setButtonText(recBtn_, LV_SYMBOL_AUDIO " Record");
      Toast::show(ToastKind::Success, "Recording saved");
      lv_async_call(asyncRecs, this);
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
    Ui::setButtonText(recBtn_, LV_SYMBOL_STOP " Stop");
  }

  void tickRecorder() {
    if (!recLevel_) return;
    lv_bar_set_value(recLevel_, AudioService::inputLevel(), LV_ANIM_ON);
    bool rec = AudioService::state() == AudioPlayState::Recording;
    char t[16];
    MusicLib::fmtDuration(rec ? AudioService::recordedMs() : 0, t, sizeof(t));
    lv_label_set_text(recTime_, t);
    lv_obj_set_style_text_color(recTime_, rec ? Theme::pal().error : Theme::pal().text, 0);
    Ui::setButtonText(recBtn_, rec ? LV_SYMBOL_STOP " Stop" : LV_SYMBOL_AUDIO " Record");
  }

  // ---------------------------------------------------------------- tick
  void tick() {
    Page p = top().page;
    uint32_t gen = MusicLib::generation();
    if (gen != gen_) {
      gen_ = gen;
      // a finished scan: lists hold old track ids, so rebuild them
      if (p == Page::Home || p == Page::Library || p == Page::Tracks || p == Page::Groups || p == Page::Queue ||
          p == Page::Playlists) {
        go();
        return;
      }
    }
    if (MusicLib::scanning()) updateStatus();
    bool changed = changes_ != MusicPlayer::changes();
    updateMini(false);
    if (changed) {
      changes_ = MusicPlayer::changes();
      if (p == Page::Queue) {
        go();
        return;
      }
      repaintRows();
    }
    switch (p) {
    case Page::Now:
      refreshNow(false);
      pollArt();
      break;
    case Page::Sleep: tickSleep(); break;
    case Page::Chiptune: tickChiptune(); break;
    case Page::Recorder: tickRecorder(); break;
    default: break;
    }
  }
};
} // namespace

AppBase *createMusicApp() { return new (std::nothrow) MusicApp(); }
