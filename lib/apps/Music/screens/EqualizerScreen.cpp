// Equalizer: on/off, presets as chips, seven vertical sliders over the
// response curve, an Effects card (Bass boost, Loudness) and Reset. Saved to
// NVS music/eq and applied with AudioService::setEq.
#include <math.h>
#include <new>
#include <stdio.h>

#include "AudioService.h"
#include "Music/MusicStyle.h"
#include "MusicScreen.h"
#include "Settings.h"
#include "Theme.h"
#include "os_logic/eq.h"

namespace {

constexpr int kCurvePts = 48;
constexpr int kSliderH = 130;
constexpr int kCurveTop = 24; // the sliders' track starts under the value labels

class EqualizerScreen : public MusicScreen {
public:
  void build(lv_obj_t *parent, const ScreenArgs &, MusicNav &nav) override {
    nav_ = &nav;
    eq_ = AudioService::savedEq();
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    MStyle::topGlow(parent);
    lv_obj_t *h = MStyle::header(parent, "Equalizer", nullptr, true, [](void *ud) { static_cast<MusicNav *>(ud)->back(); },
                                 &nav);
    lv_obj_t *reset = Ui::button(MStyle::headerActions(h), "Reset", false,
                                 [](void *ud) { static_cast<EqualizerScreen *>(ud)->reset(); }, this);
    (void)reset;
    lv_obj_t *body = MusicUi::body(parent);

    lv_obj_t *top = MStyle::card(body);
    lv_obj_set_style_pad_ver(top, 2, 0);
    onRow_ = Ui::toggleRow(top, "Equalizer", eq_.on,
                           [](void *ud, int on) {
                             auto *s = static_cast<EqualizerScreen *>(ud);
                             s->eq_.on = (uint8_t)on;
                             s->apply(true);
                           },
                           this);

    // presets: a scrolling row of chips
    lv_obj_t *chips = Ui::plain(body);
    lv_obj_set_size(chips, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(chips, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(chips, 6, 0);
    lv_obj_set_style_pad_ver(chips, 4, 0);
    lv_obj_add_flag(chips, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(chips, LV_DIR_HOR);
    lv_obj_set_scrollbar_mode(chips, LV_SCROLLBAR_MODE_OFF);
    for (int i = 0; i <= oslogic::kEqPresetCount; ++i) {
      lv_obj_t *c = MStyle::chip(chips, oslogic::eqPresetName(i));
      lv_obj_set_style_pad_hor(c, 12, 0);
      lv_obj_set_style_pad_ver(c, 6, 0);
      lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_set_user_data(c, (void *)(intptr_t)i);
      lv_obj_add_event_cb(
          c,
          [](lv_event_t *e) {
            static_cast<EqualizerScreen *>(lv_event_get_user_data(e))
                ->preset((int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e)));
          },
          LV_EVENT_CLICKED, this);
      chips_[i] = c;
    }

    // sliders over the curve
    lv_obj_t *card = MStyle::card(body);
    lv_obj_set_height(card, kSliderH + 64);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *zero = lv_obj_create(card);
    lv_obj_remove_style_all(zero);
    lv_obj_set_size(zero, lv_pct(100), 1);
    lv_obj_set_style_bg_color(zero, Theme::pal().divider, 0);
    lv_obj_set_style_bg_opa(zero, LV_OPA_COVER, 0);
    lv_obj_set_pos(zero, 0, kCurveTop + kSliderH / 2);
    curve_ = lv_line_create(card);
    lv_obj_set_pos(curve_, 0, kCurveTop);
    lv_obj_set_style_line_color(curve_, Theme::pal().accent, 0);
    lv_obj_set_style_line_width(curve_, 3, 0);
    lv_obj_set_style_line_rounded(curve_, true, 0);
    lv_obj_set_style_line_opa(curve_, LV_OPA_60, 0);
    lv_obj_t *bands = Ui::plain(card);
    lv_obj_set_size(bands, lv_pct(100), lv_pct(100));
    lv_obj_set_flex_flow(bands, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bands, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
    for (int b = 0; b < oslogic::kEqBands; ++b) {
      lv_obj_t *col = Ui::plain(bands);
      lv_obj_set_size(col, 36, LV_SIZE_CONTENT);
      lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
      lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
      lv_obj_set_style_pad_row(col, 6, 0);
      vals_[b] = Ui::label(col, "", MStyle::muted());
      lv_obj_set_height(vals_[b], kCurveTop - 6);
      lv_obj_t *s = MStyle::slider(col, 8);
      lv_obj_set_size(s, 8, kSliderH);
      lv_slider_set_mode(s, LV_SLIDER_MODE_SYMMETRICAL);
      lv_slider_set_range(s, -oslogic::kEqMaxDb, oslogic::kEqMaxDb);
      lv_slider_set_value(s, eq_.gain[b], LV_ANIM_OFF);
      lv_obj_set_ext_click_area(s, 12);
      lv_obj_set_user_data(s, (void *)(intptr_t)b);
      lv_obj_add_event_cb(s, onBand, LV_EVENT_ALL, this);
      sliders_[b] = s;
      char f[8];
      uint16_t hz = oslogic::kEqFreqs[b];
      if (hz % 1000 && hz > 1000) snprintf(f, sizeof(f), "%u.%uk", (unsigned)(hz / 1000), (unsigned)(hz % 1000 / 100));
      else if (hz >= 1000) snprintf(f, sizeof(f), "%uk", (unsigned)(hz / 1000));
      else snprintf(f, sizeof(f), "%u", (unsigned)hz);
      Ui::label(col, f, MStyle::muted());
    }

    Ui::sectionTitle(body, "Effects");
    lv_obj_t *fx = MStyle::card(body);
    lv_obj_set_flex_flow(fx, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_ver(fx, 2, 0);
    Ui::toggleRow(fx, "Bass boost", eq_.bass,
                  [](void *ud, int on) {
                    auto *s = static_cast<EqualizerScreen *>(ud);
                    s->eq_.bass = (uint8_t)on;
                    s->apply(true);
                  },
                  this);
    Ui::toggleRow(fx, "Loudness", eq_.loudness,
                  [](void *ud, int on) {
                    auto *s = static_cast<EqualizerScreen *>(ud);
                    s->eq_.loudness = (uint8_t)on;
                    s->apply(true);
                  },
                  this);
    Ui::labelWrap(body, "The overall level is lowered as needed so boosted bands never distort.", MStyle::muted());
    showAll();
    lv_obj_update_layout(card);
    drawCurve();
  }

private:
  static void onBand(lv_event_t *e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c != LV_EVENT_VALUE_CHANGED && c != LV_EVENT_RELEASED) return;
    auto *s = static_cast<EqualizerScreen *>(lv_event_get_user_data(e));
    int b = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target(e));
    if (b < 0 || b >= oslogic::kEqBands) return;
    s->eq_.gain[b] = (int8_t)lv_slider_get_value(s->sliders_[b]);
    s->eq_.preset = oslogic::kEqPresetCount; // Custom
    s->showAll();
    s->apply(c == LV_EVENT_RELEASED);
  }

  void preset(int i) {
    if (i < 0 || i > oslogic::kEqPresetCount) return;
    if (i < oslogic::kEqPresetCount) oslogic::eqPresetGains(i, eq_.gain); // Custom keeps the sliders
    eq_.preset = (uint8_t)i;
    eq_.on = 1;
    for (int b = 0; b < oslogic::kEqBands; ++b) lv_slider_set_value(sliders_[b], eq_.gain[b], LV_ANIM_ON);
    setSwitch(true);
    showAll();
    apply(true);
  }

  void reset() {
    uint8_t on = eq_.on;
    eq_ = oslogic::eqDefaults();
    eq_.on = on;
    for (int b = 0; b < oslogic::kEqBands; ++b) lv_slider_set_value(sliders_[b], eq_.gain[b], LV_ANIM_ON);
    showAll();
    apply(true);
    nav_->reload(); // the effect switches follow
  }

  void setSwitch(bool on) {
    lv_obj_t *sw = nullptr;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(onRow_); ++i)
      if (lv_obj_check_type(lv_obj_get_child(onRow_, (int32_t)i), &lv_switch_class)) sw = lv_obj_get_child(onRow_, (int32_t)i);
    if (!sw) return;
    if (on) lv_obj_add_state(sw, LV_STATE_CHECKED);
    else lv_obj_clear_state(sw, LV_STATE_CHECKED);
  }

  void showAll() {
    for (int b = 0; b < oslogic::kEqBands; ++b) {
      char v[8];
      snprintf(v, sizeof(v), "%+d", eq_.gain[b]);
      lv_label_set_text(vals_[b], eq_.gain[b] ? v : "0");
    }
    for (int i = 0; i <= oslogic::kEqPresetCount; ++i) {
      bool sel = i == eq_.preset;
      lv_obj_remove_style(chips_[i], MStyle::glassSelected(), 0);
      if (sel) lv_obj_add_style(chips_[i], MStyle::glassSelected(), 0);
      lv_obj_set_style_radius(chips_[i], LV_RADIUS_CIRCLE, 0);
      lv_obj_set_style_pad_hor(chips_[i], 12, 0);
      lv_obj_set_style_pad_ver(chips_[i], 6, 0);
    }
  }

  void apply(bool save) {
    AudioService::setEq(eq_);
    if (save) Settings::setBlob("music", "eq", &eq_, sizeof(eq_));
    drawCurve();
  }

  void drawCurve() {
    lv_coord_t w = lv_obj_get_content_width(lv_obj_get_parent(curve_));
    if (w < 10) w = 260;
    view_.configure(eq_, 44100);
    float pre = 20.0f * log10f(view_.preGain());
    for (int i = 0; i < kCurvePts; ++i) {
      float f = 40.0f * powf(400.0f, (float)i / (kCurvePts - 1)); // 40 Hz .. 16 kHz, under the sliders
      float db = eq_.on ? view_.responseDb(f) - pre : 0.0f;
      if (db > 15.0f) db = 15.0f;
      if (db < -15.0f) db = -15.0f;
      pts_[i].x = (lv_coord_t)(i * (w - 1) / (kCurvePts - 1));
      pts_[i].y = (lv_coord_t)(kSliderH / 2 - db * (kSliderH / 2 - 3) / 15.0f);
    }
    lv_line_set_points(curve_, pts_, kCurvePts);
  }

  oslogic::EqSettings eq_{};
  oslogic::Equalizer view_;
  lv_point_t pts_[kCurvePts] = {};
  lv_obj_t *curve_ = nullptr, *onRow_ = nullptr;
  lv_obj_t *sliders_[oslogic::kEqBands] = {};
  lv_obj_t *vals_[oslogic::kEqBands] = {};
  lv_obj_t *chips_[oslogic::kEqPresetCount + 1] = {};
};

} // namespace

MusicScreen *newEqualizerScreen() { return new (std::nothrow) EqualizerScreen(); }
