// Visualizer: the spectrum filling the screen in four styles (Bars, Mirror
// bars, Circle, Wave) switched with < >, seven colour dots, the title at the
// top and the transport at the bottom. Style and colour are kept in NVS
// (music/vizStyle, music/vizColor; colour 0 = the theme's accent).
#include <new>

#include "AudioService.h"
#include "MediaSession.h"
#include "Music/MusicPlayer.h"
#include "Music/MusicStyle.h"
#include "MusicScreen.h"
#include "Settings.h"
#include "Theme.h"

namespace {

constexpr int kStyles = 4;
constexpr int kColors = 7;
const char *const kStyleNames[kStyles] = {"Bars", "Mirror bars", "Circle", "Wave"};
const uint32_t kPalette[kColors] = {0, 0x8B5CF6, 0x3B82F6, 0x06B6D4, 0x22C55E, 0xF59E0B, 0xEF4444};

lv_color_t colorAt(int i) { return i <= 0 || i >= kColors ? Theme::pal().accent : lv_color_hex(kPalette[i]); }

class VisualizerScreen : public MusicScreen {
public:
  void build(lv_obj_t *parent, const ScreenArgs &, MusicNav &nav) override {
    nav_ = &nav;
    style_ = (int)Settings::getInt("music", "vizStyle", 0);
    color_ = (int)Settings::getInt("music", "vizColor", 0);
    if (style_ < 0 || style_ >= kStyles) style_ = 0;
    if (color_ < 0 || color_ >= kColors) color_ = 0;
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    MStyle::topGlow(parent);
    lv_obj_t *h = MStyle::header(parent, "Visualizer", nullptr, true, [](void *ud) { static_cast<MusicNav *>(ud)->back(); },
                                 &nav);
    title_ = MStyle::headerSub(h);
    lv_label_set_long_mode(title_, LV_LABEL_LONG_SCROLL_CIRCULAR);

    lv_obj_t *col = Ui::plain(parent);
    lv_obj_set_width(col, lv_pct(100));
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(col, 12, 0);
    lv_obj_set_style_pad_bottom(col, 8, 0);
    lv_obj_set_style_pad_row(col, 8, 0);

    spec_ = MusicUi::spectrum(col, (MusicUi::SpecStyle)style_, colorAt(color_));
    lv_obj_set_width(spec_, lv_pct(100));
    lv_obj_set_flex_grow(spec_, 1);

    // < style >
    lv_obj_t *sr = Ui::plain(col);
    lv_obj_set_size(sr, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(sr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(sr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *pv = Ui::button(sr, LV_SYMBOL_LEFT, false, [](void *ud) { static_cast<VisualizerScreen *>(ud)->step(-1); }, this);
    lv_obj_set_width(pv, 52);
    name_ = Ui::label(sr, kStyleNames[style_], MStyle::sub());
    lv_obj_t *nx = Ui::button(sr, LV_SYMBOL_RIGHT, false, [](void *ud) { static_cast<VisualizerScreen *>(ud)->step(1); }, this);
    lv_obj_set_width(nx, 52);

    // colour dots
    lv_obj_t *dots = Ui::plain(col);
    lv_obj_set_size(dots, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(dots, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(dots, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    for (int i = 0; i < kColors; ++i) {
      lv_obj_t *d = lv_obj_create(dots);
      lv_obj_remove_style_all(d);
      lv_obj_set_size(d, 26, 26);
      lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
      lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
      lv_obj_set_style_bg_color(d, colorAt(i), 0);
      lv_obj_set_style_border_color(d, Theme::pal().text, 0);
      lv_obj_add_flag(d, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_set_ext_click_area(d, 6);
      lv_obj_set_user_data(d, (void *)(intptr_t)i);
      lv_obj_add_event_cb(
          d,
          [](lv_event_t *e) {
            static_cast<VisualizerScreen *>(lv_event_get_user_data(e))
                ->pick((int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e)));
          },
          LV_EVENT_CLICKED, this);
      dots_[i] = d;
    }
    tr_ = MusicUi::transport(col, 56);
    paintDots();
    resume();
    tick(0);
  }

  void tick(uint32_t) override {
    uint32_t g = MediaSession::generation();
    if (g != gen_) {
      gen_ = g;
      MediaSession::Info i = MediaSession::info();
      lv_label_set_text(title_, i.source == MediaSession::Source::None ? "Play some music" : i.title);
    }
    MusicUi::updateTransport(tr_);
  }

  bool showsMiniPlayer() const override { return false; }
  void pause() override { stop(); }
  void resume() override {
    if (timer_) return;
    AudioService::spectrumEnable(true);
    timer_ = lv_timer_create([](lv_timer_t *t) { MusicUi::spectrumUpdate(static_cast<lv_obj_t *>(t->user_data)); }, 33, spec_);
  }
  void destroy() override { stop(); }

private:
  void stop() {
    if (!timer_) return;
    lv_timer_del(timer_);
    timer_ = nullptr;
    AudioService::spectrumEnable(false);
  }

  void step(int d) {
    style_ = (style_ + d + kStyles) % kStyles;
    Settings::setInt("music", "vizStyle", style_);
    lv_label_set_text(name_, kStyleNames[style_]);
    MusicUi::spectrumSet(spec_, (MusicUi::SpecStyle)style_, colorAt(color_));
  }

  void pick(int i) {
    if (i < 0 || i >= kColors) return;
    color_ = i;
    Settings::setInt("music", "vizColor", color_);
    MusicUi::spectrumSet(spec_, (MusicUi::SpecStyle)style_, colorAt(color_));
    paintDots();
  }

  void paintDots() {
    for (int i = 0; i < kColors; ++i) lv_obj_set_style_border_width(dots_[i], i == color_ ? 3 : 0, 0);
  }

  lv_obj_t *spec_ = nullptr, *title_ = nullptr, *name_ = nullptr;
  lv_obj_t *dots_[kColors] = {};
  lv_timer_t *timer_ = nullptr;
  MusicUi::Transport tr_{};
  int style_ = 0, color_ = 0;
  uint32_t gen_ = 0xFFFFFFFF;
};

} // namespace

MusicScreen *newVisualizerScreen() { return new (std::nothrow) VisualizerScreen(); }
