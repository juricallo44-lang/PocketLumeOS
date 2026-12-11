#include "JournalApp.h"

#include <esp_heap_caps.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "AppKit.h"
#include "Storage.h"
#include "TimeService.h"
#include "Toast.h"

namespace {
constexpr const char *kDir = FS_ROOT "/journal";
constexpr int kMaxEntries = 400; // more than a year of daily entries
constexpr int kPage = 30;
constexpr int kTrendDays = 30;
constexpr size_t kMaxText = 2000;
const char *const kMoodName[5] = {"Awful", "Bad", "Okay", "Good", "Great"};
constexpr uint32_t kMoodColor[5] = {0xE5484D, 0xF08C2E, 0x9BA1A6, 0x46A758, 0x3E9BF7};

lv_color_t moodColor(int mood) { return lv_color_hex(kMoodColor[(mood < 1 ? 3 : mood > 5 ? 5 : mood) - 1]); }

// A drawn face: coloured disc, two eyes and a mouth whose curve follows the mood.
lv_obj_t *makeFace(lv_obj_t *parent, int mood, lv_coord_t d) {
  lv_obj_t *f = lv_obj_create(parent);
  lv_obj_remove_style_all(f);
  lv_obj_set_size(f, d, d);
  lv_obj_set_style_radius(f, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_opa(f, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(f, moodColor(mood), 0);
  lv_obj_clear_flag(f, LV_OBJ_FLAG_SCROLLABLE);
  lv_color_t ink = lv_color_hex(0x15171C);
  lv_coord_t eye = d / 9 > 3 ? d / 9 : 3;
  for (int s = -1; s <= 1; s += 2) {
    lv_obj_t *e = lv_obj_create(f);
    lv_obj_remove_style_all(e);
    lv_obj_set_size(e, eye, eye);
    lv_obj_set_style_radius(e, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(e, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(e, ink, 0);
    lv_obj_align(e, LV_ALIGN_CENTER, (lv_coord_t)(s * d / 6), (lv_coord_t)(-d / 8));
    lv_obj_clear_flag(e, LV_OBJ_FLAG_CLICKABLE);
  }
  lv_coord_t mw = (lv_coord_t)(d / 2);
  if (mood == 3) { // straight mouth
    lv_obj_t *m = lv_obj_create(f);
    lv_obj_remove_style_all(m);
    lv_obj_set_size(m, (lv_coord_t)(mw * 3 / 4), eye > 3 ? 3 : 2);
    lv_obj_set_style_radius(m, 2, 0);
    lv_obj_set_style_bg_opa(m, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(m, ink, 0);
    lv_obj_align(m, LV_ALIGN_CENTER, 0, (lv_coord_t)(d / 5));
    lv_obj_clear_flag(m, LV_OBJ_FLAG_CLICKABLE);
    return f;
  }
  lv_obj_t *m = lv_arc_create(f);
  lv_obj_remove_style_all(m);
  lv_obj_set_size(m, mw, mw);
  lv_obj_set_style_arc_width(m, eye > 3 ? 3 : 2, LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(m, ink, LV_PART_INDICATOR);
  lv_obj_set_style_arc_rounded(m, true, LV_PART_INDICATOR);
  lv_obj_clear_flag(m, LV_OBJ_FLAG_CLICKABLE);
  // LVGL angles: 0 = 3 o'clock, clockwise. Smile = lower half, frown = upper half.
  bool smile = mood > 3;
  int spread = (mood == 1 || mood == 5) ? 70 : 45;
  lv_arc_set_bg_angles(m, 0, 0);
  if (smile) lv_arc_set_angles(m, (uint16_t)(90 - spread), (uint16_t)(90 + spread));
  else lv_arc_set_angles(m, (uint16_t)(270 - spread), (uint16_t)(270 + spread));
  lv_obj_align(m, LV_ALIGN_CENTER, 0, smile ? (lv_coord_t)(d / 12) : (lv_coord_t)(d / 2.6));
  return f;
}

struct Entry {
  char date[11]; // YYYY-MM-DD (also the file name)
  int8_t mood;   // 1..5, 0 = not loaded
  char snippet[60];
};

class JournalApp : public AppBase {
public:
  AppId id() const override { return AppId::Journal; }
  const char *title() const override { return "Journal"; }

  ~JournalApp() override { heap_caps_free(entries_); }

  void onCreate(lv_obj_t *root, const Intent &) override {
    root_ = root;
    entries_ = static_cast<Entry *>(heap_caps_calloc(kMaxEntries, sizeof(Entry), MALLOC_CAP_SPIRAM));
    buildList();
    buildEditor();
    showEditor(false);
    scan();
    refreshList();
  }

  void onPause() override { saveEntry(); }
  void onDestroy() override {
    saveEntry();
    if (searchTimer_) lv_timer_del(searchTimer_);
    searchTimer_ = nullptr;
  }
  bool onBack() override {
    if (!editing_) return false;
    closeEditor();
    return true;
  }

private:
  struct RowCtx {
    JournalApp *app;
    int idx;
  };
  lv_obj_t *root_ = nullptr;
  lv_obj_t *listView_ = nullptr;
  lv_obj_t *listBody_ = nullptr;
  lv_obj_t *chart_ = nullptr;
  lv_chart_series_t *series_ = nullptr;
  lv_obj_t *trendLbl_ = nullptr;
  lv_obj_t *search_ = nullptr;
  lv_obj_t *rows_ = nullptr;
  lv_obj_t *editView_ = nullptr;
  lv_obj_t *editTitle_ = nullptr;
  lv_obj_t *faces_[5] = {nullptr};
  lv_obj_t *moodLbl_ = nullptr;
  lv_obj_t *ta_ = nullptr;
  lv_timer_t *searchTimer_ = nullptr;
  Entry *entries_ = nullptr;
  int count_ = 0;
  int shown_ = kPage;
  RowCtx ctx_[kPage * 4];
  RowCtx faceCtx_[5];
  // editor
  bool editing_ = false;
  bool dirty_ = false;
  char editDate_[11] = "";
  int editMood_ = 0;
  time_t editCreated_ = 0;

  static void pathFor(const char *date, char *out, size_t cap) { snprintf(out, cap, "%s/%s.json", kDir, date); }

  // ------------------------------------------------------------ data
  void scan() {
    count_ = 0;
    if (!entries_) return;
    DirEntry *ents = static_cast<DirEntry *>(heap_caps_malloc(sizeof(DirEntry) * kMaxEntries, MALLOC_CAP_SPIRAM));
    if (!ents) return;
    int n = Storage::listDir(kDir, ents, kMaxEntries);
    for (int i = n - 1; i >= 0 && count_ < kMaxEntries; --i) { // names sort by date: newest first
      time_t t;
      if (ents[i].isDir || !Storage::hasExt(ents[i].name, "json") || !Kit::parseIsoDate(ents[i].name, t)) continue;
      Entry &e = entries_[count_++];
      memset(&e, 0, sizeof(e));
      memcpy(e.date, ents[i].name, 10);
    }
    heap_caps_free(ents);
  }

  bool readEntry(const char *date, int &mood, char *text, size_t cap, time_t *created) {
    char path[64];
    pathFor(date, path, sizeof(path));
    JsonDocument doc(Json::psram());
    if (!Storage::loadJson(path, doc)) return false;
    mood = doc["mood"] | 3;
    if (text) strlcpy(text, doc["text"] | "", cap);
    if (created) *created = (time_t)(doc["ts"] | 0LL);
    return true;
  }

  void ensureLoaded(Entry &e) {
    if (e.mood) return;
    int mood = 3;
    char text[160];
    if (!readEntry(e.date, mood, text, sizeof(text), nullptr)) text[0] = 0;
    e.mood = (int8_t)mood;
    Kit::firstLine(text, e.snippet, sizeof(e.snippet));
    if (!e.snippet[0]) strlcpy(e.snippet, "(no text)", sizeof(e.snippet));
  }

  // ------------------------------------------------------------ list
  void buildList() {
    listView_ = Ui::plain(root_);
    lv_obj_set_size(listView_, 320, 432);
    Ui::header(listView_, "Journal", LV_SYMBOL_EDIT,
               [](void *ud) {
                 char d[11];
                 Kit::isoDate(TimeService::now(), d);
                 static_cast<JournalApp *>(ud)->openEntry(d);
               },
               this);
    listBody_ = Ui::body(listView_);
    lv_obj_t *card = Ui::card(listBody_);
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    trendLbl_ = Ui::label(card, "Mood, last 30 days", Theme::small());
    chart_ = lv_chart_create(card);
    lv_obj_set_size(chart_, lv_pct(100), 90);
    lv_chart_set_type(chart_, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(chart_, kTrendDays);
    lv_chart_set_range(chart_, LV_CHART_AXIS_PRIMARY_Y, 1, 5);
    lv_chart_set_div_line_count(chart_, 5, 0);
    lv_obj_set_style_bg_opa(chart_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(chart_, 0, 0);
    lv_obj_set_style_line_color(chart_, Theme::pal().divider, 0);
    lv_obj_set_style_size(chart_, 4, LV_PART_INDICATOR);
    lv_obj_set_style_line_width(chart_, 2, LV_PART_ITEMS);
    series_ = lv_chart_add_series(chart_, Theme::pal().accent, LV_CHART_AXIS_PRIMARY_Y);
    lv_obj_t *r = Ui::row(listBody_, 8);
    lv_obj_t *past = Ui::button(r, LV_SYMBOL_LEFT " Another day", false,
                                [](void *ud) {
                                  Kit::pickDate("Write for", TimeService::now(),
                                                [](void *u, time_t t) {
                                                  if (t > TimeService::now()) {
                                                    Toast::info("That day has not happened yet");
                                                    return;
                                                  }
                                                  char d[11];
                                                  Kit::isoDate(t, d);
                                                  static_cast<JournalApp *>(u)->openEntry(d);
                                                },
                                                ud);
                                },
                                this);
    lv_obj_set_flex_grow(past, 1);
    lv_obj_t *today = Ui::button(r, "Today", true,
                                 [](void *ud) {
                                   char d[11];
                                   Kit::isoDate(TimeService::now(), d);
                                   static_cast<JournalApp *>(ud)->openEntry(d);
                                 },
                                 this);
    lv_obj_set_flex_grow(today, 1);
    search_ = Ui::input(listBody_, "Search entries", Ui::InputKind::Text, 40);
    Ui::onInputChanged(search_,
                       [](void *ud) {
                         JournalApp *self = static_cast<JournalApp *>(ud);
                         if (self->searchTimer_) {
                           lv_timer_reset(self->searchTimer_);
                           return;
                         }
                         self->searchTimer_ = lv_timer_create(
                             [](lv_timer_t *t) {
                               JournalApp *s = static_cast<JournalApp *>(t->user_data);
                               lv_timer_del(t);
                               s->searchTimer_ = nullptr;
                               s->shown_ = kPage;
                               s->refreshList();
                             },
                             400, self);
                       },
                       this);
    rows_ = Ui::plain(listBody_);
    lv_obj_set_size(rows_, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(rows_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(rows_, 6, 0);
  }

  void refreshTrend() {
    time_t today = Kit::dayStart(TimeService::now());
    int sum = 0, n = 0;
    for (int k = 0; k < kTrendDays; ++k) {
      char d[11];
      Kit::isoDate(today - (time_t)(kTrendDays - 1 - k) * 86400 + 3600, d); // +1 h keeps DST days inside
      lv_coord_t v = LV_CHART_POINT_NONE;
      for (int i = 0; i < count_; ++i) {
        if (strcmp(entries_[i].date, d)) continue;
        ensureLoaded(entries_[i]);
        v = entries_[i].mood;
        sum += v;
        ++n;
        break;
      }
      lv_chart_set_value_by_id(chart_, series_, (uint16_t)k, v);
    }
    lv_chart_refresh(chart_);
    if (n) {
      int avg10 = sum * 10 / n;
      lv_label_set_text_fmt(trendLbl_, "Mood, last 30 days \xE2\x80\xA2 %d entr%s \xE2\x80\xA2 average %d.%d (%s)", n,
                            n == 1 ? "y" : "ies", avg10 / 10, avg10 % 10, kMoodName[(avg10 + 5) / 10 - 1]);
    } else {
      lv_label_set_text(trendLbl_, "Mood, last 30 days \xE2\x80\xA2 no entries yet");
    }
  }

  void refreshList() {
    lv_obj_clean(rows_);
    if (!entries_) {
      Ui::labelWrap(rows_, "Not enough memory to open Journal.", Theme::error());
      return;
    }
    refreshTrend();
    const char *q = lv_textarea_get_text(search_);
    int shown = 0, matched = 0;
    char *textBuf = q[0] ? static_cast<char *>(heap_caps_malloc(kMaxText + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)) : nullptr;
    for (int i = 0; i < count_; ++i) {
      if (q[0]) {
        int mood;
        if (!textBuf || !readEntry(entries_[i].date, mood, textBuf, kMaxText + 1, nullptr) || !Kit::containsNoCase(textBuf, q))
          continue;
      }
      ++matched;
      if (shown >= shown_ || shown >= (int)(sizeof(ctx_) / sizeof(ctx_[0]))) continue;
      Entry &e = entries_[i];
      ensureLoaded(e);
      time_t t;
      Kit::parseIsoDate(e.date, t);
      struct tm tm;
      TimeService::localFrom(t, tm);
      char title[32];
      TimeService::formatDate(title, sizeof(title), tm);
      ctx_[shown] = RowCtx{this, i};
      lv_obj_t *row = lv_obj_create(rows_);
      lv_obj_remove_style_all(row);
      lv_obj_add_style(row, Theme::tile(), 0);
      lv_obj_add_style(row, Theme::tilePressed(), LV_STATE_PRESSED);
      lv_obj_set_style_radius(row, 12, 0);
      lv_obj_set_size(row, lv_pct(100), 58);
      lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
      lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_t *face = makeFace(row, e.mood, 36);
      lv_obj_align(face, LV_ALIGN_LEFT_MID, 10, 0);
      lv_obj_clear_flag(face, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_t *tl = Ui::label(row, title, Theme::text());
      lv_obj_set_style_text_font(tl, Theme::font16(), 0);
      lv_obj_align(tl, LV_ALIGN_TOP_LEFT, 56, 9);
      lv_obj_t *ml = Ui::label(row, kMoodName[e.mood - 1], nullptr);
      lv_obj_set_style_text_color(ml, moodColor(e.mood), 0);
      lv_obj_set_style_text_font(ml, Theme::font12(), 0);
      lv_obj_align(ml, LV_ALIGN_TOP_RIGHT, -12, 11);
      lv_obj_t *sl = Ui::label(row, e.snippet, Theme::small());
      lv_label_set_long_mode(sl, LV_LABEL_LONG_DOT);
      lv_obj_set_width(sl, 236);
      lv_obj_align(sl, LV_ALIGN_TOP_LEFT, 56, 33);
      lv_obj_add_event_cb(
          row,
          [](lv_event_t *ev) {
            RowCtx *c = static_cast<RowCtx *>(lv_event_get_user_data(ev));
            c->app->openEntry(c->app->entries_[c->idx].date);
          },
          LV_EVENT_CLICKED, &ctx_[shown]);
      ++shown;
    }
    if (textBuf) heap_caps_free(textBuf);
    if (!matched) {
      Ui::emptyState(rows_, IconId::Journal, q[0] ? "No entries match your search." : "No entries yet. Tap Today to write.");
      return;
    }
    if (matched > shown && shown < (int)(sizeof(ctx_) / sizeof(ctx_[0]))) {
      char more[32];
      snprintf(more, sizeof(more), "Show more (%d)", matched - shown);
      lv_obj_t *b = Ui::button(rows_, more, false,
                               [](void *ud) {
                                 JournalApp *self = static_cast<JournalApp *>(ud);
                                 self->shown_ += kPage;
                                 self->refreshList();
                               },
                               this);
      lv_obj_set_width(b, lv_pct(100));
    }
  }

  // ------------------------------------------------------------ editor
  void buildEditor() {
    editView_ = Ui::plain(root_);
    lv_obj_set_size(editView_, 320, 432);
    Ui::Header h = Ui::header(editView_, "Entry", LV_SYMBOL_TRASH,
                              [](void *ud) { static_cast<JournalApp *>(ud)->deleteEntry(); }, this);
    editTitle_ = h.title;
    lv_obj_t *body = Ui::body(editView_);
    lv_obj_t *faces = Ui::row(body, 0);
    lv_obj_set_width(faces, lv_pct(100));
    lv_obj_set_flex_align(faces, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    for (int m = 1; m <= 5; ++m) {
      lv_obj_t *f = makeFace(faces, m, 46);
      lv_obj_add_flag(f, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_set_ext_click_area(f, 6);
      lv_obj_set_style_border_color(f, Theme::pal().text, LV_STATE_CHECKED);
      lv_obj_set_style_border_width(f, 3, LV_STATE_CHECKED);
      lv_obj_set_style_opa(f, LV_OPA_50, 0);
      lv_obj_set_style_opa(f, LV_OPA_COVER, LV_STATE_CHECKED);
      faceCtx_[m - 1] = RowCtx{this, m};
      lv_obj_add_event_cb(
          f,
          [](lv_event_t *e) {
            RowCtx *c = static_cast<RowCtx *>(lv_event_get_user_data(e));
            c->app->setMood(c->idx);
            c->app->dirty_ = true;
          },
          LV_EVENT_CLICKED, &faceCtx_[m - 1]);
      faces_[m - 1] = f;
    }
    moodLbl_ = Ui::label(body, "", Theme::muted());
    lv_obj_set_width(moodLbl_, lv_pct(100));
    lv_obj_set_style_text_align(moodLbl_, LV_TEXT_ALIGN_CENTER, 0);
    ta_ = Ui::input(body, "How was your day?", Ui::InputKind::Multiline, kMaxText);
    lv_obj_set_size(ta_, lv_pct(100), 250);
    Ui::onInputChanged(ta_, [](void *ud) { static_cast<JournalApp *>(ud)->dirty_ = true; }, this);
  }

  void setMood(int m) {
    editMood_ = m;
    for (int k = 0; k < 5; ++k) {
      if (k == m - 1) lv_obj_add_state(faces_[k], LV_STATE_CHECKED);
      else lv_obj_clear_state(faces_[k], LV_STATE_CHECKED);
    }
    lv_label_set_text_fmt(moodLbl_, "Feeling: %s", kMoodName[m - 1]);
  }

  void showEditor(bool on) {
    if (on) {
      lv_obj_add_flag(listView_, LV_OBJ_FLAG_HIDDEN);
      lv_obj_clear_flag(editView_, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_clear_flag(listView_, LV_OBJ_FLAG_HIDDEN);
      lv_obj_add_flag(editView_, LV_OBJ_FLAG_HIDDEN);
    }
  }

  void openEntry(const char *date) {
    saveEntry();
    strlcpy(editDate_, date, sizeof(editDate_));
    int mood = 3;
    char *text = static_cast<char *>(heap_caps_malloc(kMaxText + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    editCreated_ = 0;
    if (text) {
      if (!readEntry(date, mood, text, kMaxText + 1, &editCreated_)) text[0] = 0;
      lv_textarea_set_text(ta_, text);
      heap_caps_free(text);
    } else {
      lv_textarea_set_text(ta_, "");
    }
    setMood(mood < 1 || mood > 5 ? 3 : mood);
    time_t t;
    Kit::parseIsoDate(date, t);
    struct tm tm;
    TimeService::localFrom(t, tm);
    char title[32];
    TimeService::formatDate(title, sizeof(title), tm);
    lv_label_set_text(editTitle_, title);
    editing_ = true;
    dirty_ = false;
    showEditor(true);
  }

  void saveEntry() {
    if (!editing_ || !dirty_) return;
    char path[64];
    pathFor(editDate_, path, sizeof(path));
    JsonDocument doc(Json::psram());
    doc["mood"] = editMood_;
    doc["text"] = lv_textarea_get_text(ta_);
    doc["ts"] = (long long)(editCreated_ ? editCreated_ : TimeService::now());
    doc["edited"] = (long long)TimeService::now();
    if (!Storage::saveJson(path, doc)) {
      Toast::error("Could not save the entry");
      return;
    }
    dirty_ = false;
    bool known = false;
    for (int i = 0; i < count_; ++i)
      if (!strcmp(entries_[i].date, editDate_)) {
        entries_[i].mood = 0; // reload mood + snippet
        known = true;
      }
    if (!known) scan();
  }

  void closeEditor() {
    saveEntry();
    editing_ = false;
    showEditor(false);
    refreshList();
  }

  void deleteEntry() {
    Ui::confirm("Delete entry", "This journal entry will be deleted permanently.", "Delete",
                [](void *ud) {
                  JournalApp *self = static_cast<JournalApp *>(ud);
                  char path[64];
                  pathFor(self->editDate_, path, sizeof(path));
                  Storage::remove(path);
                  self->dirty_ = false;
                  self->editing_ = false;
                  self->scan();
                  self->showEditor(false);
                  self->refreshList();
                  Toast::info("Entry deleted");
                },
                this, true);
  }
};
} // namespace

AppBase *createJournalApp() { return new (std::nothrow) JournalApp(); }
