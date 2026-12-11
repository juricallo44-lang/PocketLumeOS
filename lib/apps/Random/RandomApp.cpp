#include "RandomApp.h"

#include <esp_heap_caps.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "AppKit.h"
#include "Settings.h"
#include "Storage.h"
#include "Toast.h"

namespace {
constexpr int kMaxItems = 50;
constexpr const char *kListPath = "/littlefs/random_list.txt";

class RandomApp : public AppBase {
public:
  AppId id() const override { return AppId::Random; }
  const char *title() const override { return "Random"; }

  void onCreate(lv_obj_t *root, const Intent &) override {
    Ui::header(root, "Random");
    static const char *const kTabs[] = {"Number", "Yes / No", "List"};
    lv_obj_t *tabs = Ui::tabs(root, kTabs, 3, 0, [](void *ud, int i) { static_cast<RandomApp *>(ud)->show(i); }, this);
    lv_obj_set_width(tabs, 296);
    lv_obj_set_pos(tabs, 12, Ui::kHeaderH);
    for (int i = 0; i < 3; ++i) {
      pages_[i] = Ui::column(root, 8);
      lv_obj_set_size(pages_[i], 320, 432 - Ui::kHeaderH - 42);
      lv_obj_set_pos(pages_[i], 0, Ui::kHeaderH + 42);
    }
    buildNumber(pages_[0]);
    buildYesNo(pages_[1]);
    buildList(pages_[2]);
    show(0);
  }

  void onPause() override { saveList(); }
  void onDestroy() override { saveList(); }

private:
  lv_obj_t *pages_[3] = {nullptr};
  lv_obj_t *minIn_ = nullptr;
  lv_obj_t *maxIn_ = nullptr;
  lv_obj_t *numOut_ = nullptr;
  lv_obj_t *ynOut_ = nullptr;
  lv_obj_t *listIn_ = nullptr;
  lv_obj_t *listOut_ = nullptr;
  int count_ = 1;
  bool unique_ = false;
  bool listDirty_ = false;

  void show(int i) {
    for (int k = 0; k < 3; ++k) {
      if (k == i) lv_obj_clear_flag(pages_[k], LV_OBJ_FLAG_HIDDEN);
      else lv_obj_add_flag(pages_[k], LV_OBJ_FLAG_HIDDEN);
    }
  }

  // ------------------------------------------------------------ numbers
  void buildNumber(lv_obj_t *p) {
    count_ = (int)Settings::getInt("rand", "count", 1);
    unique_ = Settings::getInt("rand", "uniq", 0) != 0;
    numOut_ = Kit::valueCard(p, "Result", "-", true);
    lv_label_set_long_mode(numOut_, LV_LABEL_LONG_WRAP);
    lv_obj_t *r = Ui::row(p, 8);
    lv_obj_t *c1 = Ui::plain(r);
    lv_obj_set_size(c1, 140, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(c1, LV_FLEX_FLOW_COLUMN);
    Ui::label(c1, "Min", Theme::small());
    minIn_ = Ui::input(c1, "1", Ui::InputKind::Number, 10);
    lv_obj_t *c2 = Ui::plain(r);
    lv_obj_set_size(c2, 140, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(c2, LV_FLEX_FLOW_COLUMN);
    Ui::label(c2, "Max", Theme::small());
    maxIn_ = Ui::input(c2, "100", Ui::InputKind::Number, 10);
    char b[16];
    snprintf(b, sizeof(b), "%ld", (long)Settings::getInt("rand", "min", 1));
    lv_textarea_set_text(minIn_, b);
    snprintf(b, sizeof(b), "%ld", (long)Settings::getInt("rand", "max", 100));
    lv_textarea_set_text(maxIn_, b);
    lv_obj_t *cr = Ui::row(p, 8);
    lv_obj_set_flex_align(cr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    Ui::label(cr, "How many", Theme::text());
    Ui::stepper(cr, 1, 10, 1, count_, [](void *ud, int v) { static_cast<RandomApp *>(ud)->count_ = v; }, this);
    Ui::toggleRow(p, "No repeats", unique_, [](void *ud, int on) { static_cast<RandomApp *>(ud)->unique_ = on != 0; },
                  this);
    lv_obj_t *go = Ui::button(p, "Generate", true, [](void *ud) { static_cast<RandomApp *>(ud)->genNumbers(); }, this);
    lv_obj_set_width(go, lv_pct(100));
  }

  void genNumbers() {
    long lo = atol(lv_textarea_get_text(minIn_));
    long hi = atol(lv_textarea_get_text(maxIn_));
    if (lo > hi) {
      long t = lo;
      lo = hi;
      hi = t;
    }
    if (hi - lo > 2000000000L) {
      Toast::warning("Range too large");
      return;
    }
    long span = hi - lo + 1;
    if (unique_ && count_ > span) {
      Toast::warning("Not enough numbers in the range for no repeats");
      return;
    }
    Settings::setInt("rand", "min", (int32_t)lo);
    Settings::setInt("rand", "max", (int32_t)hi);
    Settings::setInt("rand", "count", count_);
    Settings::setInt("rand", "uniq", unique_ ? 1 : 0);
    long picked[10];
    char out[140] = "";
    for (int i = 0; i < count_; ++i) {
      long v;
      bool dup;
      do {
        v = lo + (long)Kit::randBelow((uint32_t)span);
        dup = false;
        for (int k = 0; unique_ && k < i; ++k) dup |= picked[k] == v;
      } while (dup);
      picked[i] = v;
      char b[16];
      snprintf(b, sizeof(b), "%s%ld", i ? ", " : "", v);
      strlcat(out, b, sizeof(out));
    }
    lv_label_set_text(numOut_, out);
  }

  // ------------------------------------------------------------ yes / no / maybe
  void buildYesNo(lv_obj_t *p) {
    lv_obj_t *card = Ui::card(p);
    lv_obj_set_height(card, 180);
    ynOut_ = Ui::label(card, "?", Theme::huge());
    lv_obj_center(ynOut_);
    lv_obj_t *b1 = Ui::button(p, "Yes or No", true,
                              [](void *ud) { static_cast<RandomApp *>(ud)->answer(false); }, this);
    lv_obj_set_width(b1, lv_pct(100));
    lv_obj_t *b2 = Ui::button(p, "Yes, No or Maybe", false,
                              [](void *ud) { static_cast<RandomApp *>(ud)->answer(true); }, this);
    lv_obj_set_width(b2, lv_pct(100));
  }

  void answer(bool maybe) {
    static const char *const kAns[] = {"Yes", "No", "Maybe"};
    lv_label_set_text(ynOut_, kAns[Kit::randBelow(maybe ? 3 : 2)]);
    lv_obj_fade_in(ynOut_, 250, 0);
  }

  // ------------------------------------------------------------ list
  void buildList(lv_obj_t *p) {
    Ui::label(p, "One item per line", Theme::small());
    listIn_ = Ui::input(p, "Pizza\nSushi\nTacos", Ui::InputKind::Multiline, 1000);
    size_t len = 0;
    char *saved = Storage::readAll(kListPath, &len, 1200);
    if (saved) {
      lv_textarea_set_text(listIn_, saved);
      free(saved);
    }
    Ui::onInputChanged(listIn_, [](void *ud) { static_cast<RandomApp *>(ud)->listDirty_ = true; }, this);
    lv_obj_t *r = Ui::row(p, 8);
    lv_obj_t *one = Ui::button(r, "Pick one", true, [](void *ud) { static_cast<RandomApp *>(ud)->pick(false); }, this);
    lv_obj_set_flex_grow(one, 1);
    lv_obj_t *all = Ui::button(r, "Shuffle all", false, [](void *ud) { static_cast<RandomApp *>(ud)->pick(true); },
                               this);
    lv_obj_set_flex_grow(all, 1);
    listOut_ = Ui::labelWrap(p, "", Theme::text());
    lv_obj_set_style_text_font(listOut_, Theme::font16(), 0);
  }

  void saveList() {
    if (!listDirty_ || !listIn_) return;
    Storage::writeTextAtomic(kListPath, lv_textarea_get_text(listIn_));
    listDirty_ = false;
  }

  void pick(bool shuffleAll) {
    constexpr size_t kBufCap = 1001;
    char *buf = static_cast<char *>(heap_caps_malloc(kBufCap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!buf) return;
    strlcpy(buf, lv_textarea_get_text(listIn_), kBufCap);
    const char *items[kMaxItems];
    int n = 0;
    for (char *line = strtok(buf, "\n"); line && n < kMaxItems; line = strtok(nullptr, "\n")) {
      while (*line == ' ') ++line;
      if (*line) items[n++] = line;
    }
    if (!n) {
      heap_caps_free(buf);
      Toast::info("Add a few items first");
      return;
    }
    if (!shuffleAll) {
      lv_label_set_text_fmt(listOut_, LV_SYMBOL_RIGHT " %s", items[Kit::randBelow((uint32_t)n)]);
      heap_caps_free(buf);
      return;
    }
    for (int i = n - 1; i > 0; --i) { // Fisher-Yates
      int j = (int)Kit::randBelow((uint32_t)(i + 1));
      const char *t = items[i];
      items[i] = items[j];
      items[j] = t;
    }
    constexpr size_t kOutCap = 1200;
    char *out = static_cast<char *>(heap_caps_malloc(kOutCap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (out) {
      out[0] = 0;
      for (int i = 0; i < n; ++i) {
        char line[80];
        snprintf(line, sizeof(line), "%s%d. %s", i ? "\n" : "", i + 1, items[i]);
        strlcat(out, line, kOutCap);
      }
      lv_label_set_text(listOut_, out);
      heap_caps_free(out);
    }
    heap_caps_free(buf);
  }
};
} // namespace

AppBase *createRandomApp() { return new (std::nothrow) RandomApp(); }
