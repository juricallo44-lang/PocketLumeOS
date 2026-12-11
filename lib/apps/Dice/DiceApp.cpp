#include "DiceApp.h"

#include <esp_heap_caps.h>
#include <new>
#include <stdio.h>
#include <string.h>

#include "AppKit.h"
#include "AudioService.h"
#include "Settings.h"

namespace {
constexpr int kSides[] = {4, 6, 8, 10, 12, 20, 100};
constexpr int kTypes = 7;
constexpr int kMaxDice = 6;
constexpr int kHistory = 20;
constexpr uint32_t kTumbleMs = 400;

class DiceApp : public AppBase {
public:
  AppId id() const override { return AppId::Dice; }
  const char *title() const override { return "Dice"; }

  void onCreate(lv_obj_t *root, const Intent &) override {
    type_ = (int)Settings::getInt("dice", "type", 1);
    count_ = (int)Settings::getInt("dice", "count", 2);
    mod_ = (int)Settings::getInt("dice", "mod", 0);
    if (type_ < 0 || type_ >= kTypes) type_ = 1;
    Ui::header(root, "Dice");
    lv_obj_t *body = Ui::body(root);
    static const char *const kNames[kTypes] = {"D4", "D6", "D8", "D10", "D12", "D20", "D100"};
    Ui::tabs(body, kNames, kTypes, type_,
             [](void *ud, int i) {
               DiceApp *self = static_cast<DiceApp *>(ud);
               self->type_ = i;
               self->layoutDice();
             },
             this);

    tray_ = Ui::card(body);
    lv_obj_set_height(tray_, 190);
    lv_obj_set_flex_flow(tray_, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(tray_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(tray_, 10, 0);
    lv_obj_set_style_pad_row(tray_, 10, 0);
    lv_obj_add_flag(tray_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(tray_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(tray_, LV_OBJ_FLAG_GESTURE_BUBBLE);
    KIT_EVENT(tray_, DiceApp, onTrayTap, LV_EVENT_CLICKED);
    KIT_EVENT(tray_, DiceApp, onTrayTap, LV_EVENT_GESTURE);
    for (int i = 0; i < kMaxDice; ++i) {
      faces_[i] = lv_obj_create(tray_);
      lv_obj_remove_style_all(faces_[i]);
      lv_obj_add_style(faces_[i], Theme::accent(), 0);
      lv_obj_set_style_radius(faces_[i], 16, 0);
      lv_obj_set_size(faces_[i], 76, 76);
      lv_obj_clear_flag(faces_[i], LV_OBJ_FLAG_CLICKABLE);
      faceLbl_[i] = lv_label_create(faces_[i]);
      lv_obj_set_style_text_font(faceLbl_[i], Theme::font28(), 0);
      lv_obj_center(faceLbl_[i]);
    }
    total_ = Ui::label(body, "Tap the tray or swipe to roll", Theme::title());
    lv_obj_set_style_text_align(total_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(total_, lv_pct(100));

    lv_obj_t *roll = Ui::button(body, "Roll", true, [](void *ud) { static_cast<DiceApp *>(ud)->roll(); }, this);
    lv_obj_set_width(roll, lv_pct(100));
    lv_obj_t *r1 = Ui::row(body, 8);
    lv_obj_set_flex_align(r1, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    Ui::label(r1, "Dice", Theme::text());
    Ui::stepper(r1, 1, kMaxDice, 1, count_,
                [](void *ud, int v) {
                  DiceApp *self = static_cast<DiceApp *>(ud);
                  self->count_ = v;
                  self->layoutDice();
                },
                this);
    lv_obj_t *r2 = Ui::row(body, 8);
    lv_obj_set_flex_align(r2, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    Ui::label(r2, "Modifier", Theme::text());
    Ui::stepper(r2, -20, 20, 1, mod_, [](void *ud, int v) { static_cast<DiceApp *>(ud)->mod_ = v; }, this);
    Ui::sectionTitle(body, "History");
    hist_ = Ui::labelWrap(body, "No rolls yet.", Theme::muted());
    layoutDice();
  }

  void onPause() override {
    finishTumble();
    Settings::setInt("dice", "type", type_);
    Settings::setInt("dice", "count", count_);
    Settings::setInt("dice", "mod", mod_);
  }
  void onDestroy() override { onPause(); }

  void onTrayTap(lv_event_t *e) {
    if (lv_event_get_code(e) == LV_EVENT_GESTURE) lv_indev_wait_release(lv_indev_get_act());
    roll();
  }

private:
  lv_obj_t *tray_ = nullptr;
  lv_obj_t *faces_[kMaxDice] = {nullptr};
  lv_obj_t *faceLbl_[kMaxDice] = {nullptr};
  lv_obj_t *total_ = nullptr;
  lv_obj_t *hist_ = nullptr;
  lv_timer_t *tumble_ = nullptr;
  uint32_t tumbleStart_ = 0;
  int type_ = 1;
  int count_ = 2;
  int mod_ = 0;
  int results_[kMaxDice] = {0};
  char history_[kHistory][80] = {{0}};
  int histCount_ = 0;

  int sides() const { return kSides[type_]; }

  void layoutDice() {
    lv_coord_t sz = count_ <= 2 ? 96 : count_ <= 4 ? 80 : 70;
    for (int i = 0; i < kMaxDice; ++i) {
      if (i < count_) {
        lv_obj_clear_flag(faces_[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_size(faces_[i], sz, sz);
        lv_label_set_text_fmt(faceLbl_[i], "d%d", sides());
      } else {
        lv_obj_add_flag(faces_[i], LV_OBJ_FLAG_HIDDEN);
      }
    }
  }

  void roll() {
    if (tumble_) return;
    for (int i = 0; i < count_; ++i) results_[i] = Kit::randRange(1, sides()); // decided up front
    tumbleStart_ = lv_tick_get();
    tumble_ = lv_timer_create([](lv_timer_t *t) { static_cast<DiceApp *>(t->user_data)->tumbleTick(); }, 50, this);
    AudioService::playSequence(SoundId::Tick);
  }

  void tumbleTick() {
    if (lv_tick_elaps(tumbleStart_) >= kTumbleMs) {
      finishTumble();
      return;
    }
    // LVGL redraws only the new rotated box of a face, not the old one, so
    // repaint the whole stage to wipe the previous angle
    if (count_ > 0) lv_obj_invalidate(lv_obj_get_parent(faces_[0]));
    for (int i = 0; i < count_; ++i) {
      lv_label_set_text_fmt(faceLbl_[i], "%d", (int)Kit::randRange(1, sides()));
      lv_obj_set_style_transform_angle(faces_[i], (int16_t)Kit::randRange(-150, 150), 0);
    }
  }

  void finishTumble() {
    if (!tumble_) return;
    lv_timer_del(tumble_);
    tumble_ = nullptr;
    int sum = 0;
    char parts[40] = "";
    if (count_ > 0) lv_obj_invalidate(lv_obj_get_parent(faces_[0]));
    for (int i = 0; i < count_; ++i) {
      lv_label_set_text_fmt(faceLbl_[i], "%d", results_[i]);
      lv_obj_set_style_transform_angle(faces_[i], 0, 0);
      sum += results_[i];
      char p[8];
      snprintf(p, sizeof(p), "%s%d", i ? "+" : "", results_[i]);
      strlcat(parts, p, sizeof(parts));
    }
    int total = sum + mod_;
    if (mod_) lv_label_set_text_fmt(total_, "Total %d  (%d %c %d)", total, sum, mod_ > 0 ? '+' : '-', mod_ > 0 ? mod_ : -mod_);
    else lv_label_set_text_fmt(total_, "Total %d", total);
    char entry[80];
    if (mod_) snprintf(entry, sizeof(entry), "%dd%d%+d: %s = %d", count_, sides(), mod_, parts, total);
    else snprintf(entry, sizeof(entry), "%dd%d: %s = %d", count_, sides(), parts, total);
    int n = histCount_ < kHistory ? histCount_ : kHistory - 1;
    memmove(history_[1], history_[0], (size_t)n * sizeof(history_[0]));
    strlcpy(history_[0], entry, sizeof(history_[0]));
    histCount_ = n + 1;
    constexpr size_t kTextCap = kHistory * 82;
    char *text = static_cast<char *>(heap_caps_malloc(kTextCap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (text) {
      text[0] = 0;
      for (int i = 0; i < histCount_; ++i) {
        if (i) strlcat(text, "\n", kTextCap);
        strlcat(text, history_[i], kTextCap);
      }
      lv_label_set_text(hist_, text);
      heap_caps_free(text);
    }
    Settings::setInt("stats", "dice_n", Settings::getInt("stats", "dice_n", 0) + 1);
  }
};
} // namespace

AppBase *createDiceApp() { return new (std::nothrow) DiceApp(); }
