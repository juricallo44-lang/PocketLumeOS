#include "MusicApp.h"

#include <esp_heap_caps.h>
#include <new>
#include <string.h>

#include "AudioService.h"
#include "Keyboard.h"
#include "MediaSession.h"
#include "MusicLibrary.h"
#include "MusicPlayer.h"
#include "RadioStore.h"
#include "MusicStyle.h"
#include "MusicWorker.h"
#include "RadioStream.h"
#include "Theme.h"
#include "Toast.h"
#include "Widgets.h"
#include "os_logic/musicscan.h"
#include "screens/MusicScreen.h"

namespace {

constexpr lv_coord_t kMiniH = 64;
constexpr int kStack = 8;

// Screens whose param is a track id (an album's, artist's or folder's
// representative, or the track itself): a rescan renumbers them.
bool holdsTrackId(const ScreenArgs &a) {
  switch (a.id) {
  case ScreenId::Artist:
  case ScreenId::FileInfo:
  case ScreenId::TagEditor: return true;
  case ScreenId::Tracks: return a.list == ListKind::Album || a.list == ListKind::Artist || a.list == ListKind::Folder;
  default: return false;
  }
}

class MusicApp : public AppBase, public MusicNav {
public:
  ~MusicApp() override { delete screen_; }
  AppId id() const override { return AppId::Music; }
  const char *title() const override { return "Music"; }

  void onCreate(lv_obj_t *root, const Intent &in) override {
    root_ = root;
    s_app = this;
    MusicPlayer::begin();
    MusicLib::addRemapHook(onRemap);
    RadioStore::begin();
    MusicWorker::begin();
    MStyle::begin();
    stack_[0] = screenArgs(ScreenId::Home);
    depth_ = 1;
    buildFrame();
    rebuild();
    timer_ = lv_timer_create([](lv_timer_t *t) { static_cast<MusicApp *>(t->user_data)->tick(); }, 100, this);
    handleIntent(in);
  }

  void onIntent(const Intent &in) override { handleIntent(in); }

  void onPause() override {
    if (timer_) lv_timer_pause(timer_);
    if (screen_) screen_->pause();
  }

  void onResume() override {
    if (timer_) lv_timer_resume(timer_);
    if (screen_) screen_->resume();
  }

  void onDestroy() override {
    s_app = nullptr;
    if (timer_) lv_timer_del(timer_);
    timer_ = nullptr;
    lv_async_call_cancel(asyncRebuild, this);
    dropScreen();
    MusicWorker::clearMemory();
    AudioService::micMonitor(false);
    if (AudioService::state() == AudioPlayState::Recording) AudioService::stopRecord();
  }

  bool onBack() override {
    if (screen_ && screen_->onBack()) return true;
    if (depth_ <= 1) return false;
    back();
    return true;
  }

  bool onThemeChanged() override {
    MStyle::begin();
    lv_async_call_cancel(asyncRebuild, this);
    dropScreen();
    lv_obj_clean(root_);
    buildFrame();
    rebuild();
    return true;
  }

  void onEvent(const UiEvent &e) override {
    switch (e.type) {
    case EventType::MusicArt:
      if (e.i1 == (int32_t)ArtSize::Row && e.i0 == MusicPlayer::current() && miniCover_)
        MusicWorker::show(miniCover_, e.i0, ArtSize::Row);
      if (screen_) screen_->onArt(e.i0, (ArtSize)e.i1);
      break;
    case EventType::MusicLyrics: {
      int kind = -1;
      char *text = MusicWorker::takeLyrics(e.i0, kind);
      if (screen_) screen_->onLyrics(e.i0, text, kind);
      else heap_caps_free(text);
      break;
    }
    default:
      if (screen_) screen_->onEvent(e);
      break;
    }
  }

  // ---------------------------------------------------------------- MusicNav
  void open(const ScreenArgs &a) override {
    if (depth_ >= kStack) { // keep Home at the bottom
      memmove(&stack_[1], &stack_[2], sizeof(ScreenArgs) * (size_t)(depth_ - 2));
      --depth_;
    }
    stack_[depth_++] = a;
    later();
  }

  void back() override {
    if (depth_ > 1) --depth_;
    later();
  }

  void reload() override { later(); }

private:
  lv_obj_t *root_ = nullptr;
  lv_obj_t *area_ = nullptr;
  lv_timer_t *timer_ = nullptr;
  MusicScreen *screen_ = nullptr;
  ScreenArgs stack_[kStack] = {};
  int depth_ = 0;
  uint32_t libGen_ = 0;
  uint32_t ticks_ = 0;

  // mini player
  lv_obj_t *mini_ = nullptr, *miniCover_ = nullptr, *miniTitle_ = nullptr, *miniSub_ = nullptr;
  lv_obj_t *miniPlay_ = nullptr, *miniBar_ = nullptr;
  uint32_t miniGen_ = 0;
  int miniPlaying_ = -1;

  static MusicApp *s_app; // the open app, for the library's remap hook
  bool idsMoved_ = false;  // a rescan renumbered tracks: the screen is rebuilt on the next tick

  // UI task (MusicLib::poll), before the new table replaces the old one: the
  // back stack follows its tracks to their new ids; a screen whose track is
  // gone is dropped with everything above it.
  static void onRemap(const int32_t *map, int oldCount, int newCount) {
    MusicApp *a = s_app;
    if (!a || !oslogic::idsMoved(map, oldCount, newCount)) return;
    int32_t ids[kStack];
    for (int i = 0; i < a->depth_; ++i) ids[i] = holdsTrackId(a->stack_[i]) ? a->stack_[i].param : -1;
    int keep = oslogic::remapIds(ids, a->depth_, map, oldCount);
    for (int i = 0; i < keep; ++i)
      if (holdsTrackId(a->stack_[i])) a->stack_[i].param = ids[i];
    a->depth_ = keep > 0 ? keep : 1; // Home (never a track) stays
    a->idsMoved_ = true;
  }

  static void asyncRebuild(void *ud) { static_cast<MusicApp *>(ud)->rebuild(); }

  // never rebuild under the widget whose event asked for it
  void later() {
    lv_async_call_cancel(asyncRebuild, this);
    lv_async_call(asyncRebuild, this);
  }

  void dropScreen() {
    if (!screen_) return;
    // sheets, prompts and confirms of this screen call back into it: they go first
    Ui::closeAllModals();
    screen_->destroy();
    delete screen_;
    screen_ = nullptr;
  }

  void buildFrame() {
    MStyle::topGlow(root_);
    area_ = Ui::plain(root_);
    lv_obj_set_size(area_, Ui::kW, Ui::kContentH);
    lv_obj_set_pos(area_, 0, 0);
    buildMini();
    miniGen_ = 0;
    miniPlaying_ = -1;
  }

  void rebuild() {
    Keyboard::hide();
    dropScreen();
    lv_obj_clean(area_);
    for (;;) {
      screen_ = createScreen(stack_[depth_ - 1].id);
      if (screen_ || depth_ <= 1) break;
      --depth_; // no such screen: stay where we were
    }
    if (!screen_) return;
    screen_->setNav(this);
    screen_->build(area_, stack_[depth_ - 1], *this);
    libGen_ = MusicLib::generation();
    updateMini(true);
  }

  void handleIntent(const Intent &in) {
    if (!intentIs(in, "open_path") || !in.str[0]) return;
    if (!AudioService::isPlayable(in.str) || !MusicPlayer::playPath(in.str)) {
      Toast::show(ToastKind::Error, "Only MP3, AAC, M4A and WAV files can be played");
      return;
    }
    if (stack_[depth_ - 1].id != ScreenId::NowPlaying) open(screenArgs(ScreenId::NowPlaying));
  }

  void tick() {
    uint32_t now = lv_tick_get();
    uint32_t gen = MusicLib::generation();
    if (idsMoved_) { // every id the screen holds may name another track now
      idsMoved_ = false;
      libGen_ = gen;
      reload();
    } else if (gen != libGen_) {
      libGen_ = gen;
      if (screen_) screen_->onLibraryChanged();
    }
    if (screen_) screen_->tick(now);
    if (++ticks_ % 3 == 0) updateMini(false);
  }

  // ---------------------------------------------------------------- mini player
  void buildMini() {
    mini_ = lv_obj_create(root_);
    lv_obj_remove_style_all(mini_);
    lv_obj_add_style(mini_, MStyle::glass(), 0);
    lv_obj_add_style(mini_, MStyle::glassSelected(), LV_STATE_PRESSED);
    lv_obj_set_size(mini_, Ui::kW - 8, kMiniH - 6);
    lv_obj_align(mini_, LV_ALIGN_BOTTOM_MID, 0, -3);
    lv_obj_set_style_pad_all(mini_, 6, 0);
    lv_obj_set_style_pad_column(mini_, 8, 0);
    lv_obj_set_flex_flow(mini_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(mini_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(mini_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(mini_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        mini_, [](lv_event_t *e) { MusicUi::openNowPlaying(*static_cast<MusicApp *>(lv_event_get_user_data(e))); },
        LV_EVENT_CLICKED, this);
    miniCover_ = MStyle::cover(mini_, 44);
    lv_obj_t *col = Ui::plain(mini_);
    lv_obj_set_width(col, 10);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 1, 0);
    miniTitle_ = Ui::label(col, "", nullptr);
    lv_label_set_long_mode(miniTitle_, LV_LABEL_LONG_DOT);
    lv_obj_set_width(miniTitle_, lv_pct(100));
    miniSub_ = Ui::label(col, "", MStyle::muted());
    lv_label_set_long_mode(miniSub_, LV_LABEL_LONG_DOT);
    lv_obj_set_width(miniSub_, lv_pct(100));
    MStyle::iconButton(mini_, IconId::Prev, 32, [](void *) { MusicPlayer::prev(); }, nullptr);
    miniPlay_ = MStyle::playButton(mini_, 38, [](void *) { MusicPlayer::togglePlay(); }, nullptr);
    lv_obj_set_style_shadow_width(miniPlay_, 0, 0);
    MStyle::iconButton(mini_, IconId::Next, 32, [](void *) { MusicPlayer::next(); }, nullptr);
    miniBar_ = Ui::progressBar(mini_, Ui::kW - 40, 3);
    lv_obj_add_flag(miniBar_, LV_OBJ_FLAG_FLOATING);
    lv_obj_align(miniBar_, LV_ALIGN_BOTTOM_MID, 0, 5);
    lv_bar_set_range(miniBar_, 0, 1000);
    lv_obj_add_flag(mini_, LV_OBJ_FLAG_HIDDEN);
  }

  void updateMini(bool layout) {
    if (!mini_) return;
    bool show = screen_ && screen_->showsMiniPlayer() && (MusicPlayer::current() >= 0 || MusicPlayer::radio());
    bool hidden = lv_obj_has_flag(mini_, LV_OBJ_FLAG_HIDDEN);
    if (layout || show == hidden) {
      if (show) lv_obj_clear_flag(mini_, LV_OBJ_FLAG_HIDDEN);
      else lv_obj_add_flag(mini_, LV_OBJ_FLAG_HIDDEN);
      lv_obj_set_height(area_, Ui::kContentH - (show ? kMiniH : 0));
      if (show) miniGen_ = 0; // redraw everything once it shows
    }
    if (!show) return;
    uint32_t gen = MediaSession::generation();
    if (gen != miniGen_) {
      miniGen_ = gen;
      MediaSession::Info i = MediaSession::info();
      lv_label_set_text(miniTitle_, i.title);
      lv_label_set_text(miniSub_, i.sub);
      MusicWorker::show(miniCover_, MusicPlayer::radio() ? -1 : MusicPlayer::current(), ArtSize::Row);
    }
    int playing = MusicPlayer::playing() ? 1 : 0;
    if (playing != miniPlaying_) {
      miniPlaying_ = playing;
      MStyle::setPlaying(miniPlay_, playing != 0);
    }
    int32_t v = 0;
    if (MusicPlayer::radio()) {
      v = RadioStream::bufferPct() * 10;
    } else {
      uint32_t dur = AudioService::durationMs(), pos = AudioService::positionMs();
      v = MusicPlayer::active() && dur ? (int32_t)((uint64_t)(pos < dur ? pos : dur) * 1000 / dur) : 0;
    }
    lv_bar_set_value(miniBar_, v, LV_ANIM_OFF);
  }
};

MusicApp *MusicApp::s_app = nullptr;

} // namespace

AppBase *createMusicApp() { return new (std::nothrow) MusicApp(); }
