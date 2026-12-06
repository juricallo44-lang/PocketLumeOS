#include "NewsApp.h"

#include <esp_heap_caps.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "AppKit.h"
#include "AppManager.h"
#include "NetService.h"
#include "Settings.h"
#include "Storage.h"
#include "SystemState.h"
#include "TimeService.h"
#include "Toast.h"
#include "os_logic/html.h"
#include "os_logic/misc.h"

namespace {
constexpr int kTabs = 6;
constexpr int kPage = 20;
constexpr int kBatch = 5;
constexpr int kMaxIds = 500;
constexpr int kMaxStories = 100;
constexpr int kComments = 5;
constexpr int kCommentFetch = 8;
constexpr size_t kTextCap = 12 * 1024;
constexpr lv_coord_t kPullArm = -56;
const char *const kTabNames[kTabs] = {"Top", "New", "Best", "Ask", "Show", "Jobs"};
const char *const kFeeds[kTabs] = {"topstories", "newstories", "beststories", "askstories", "showstories", "jobstories"};
const char *const kBase = "https://hacker-news.firebaseio.com/v0/";

struct Story {
  uint32_t id;
  uint32_t time;
  int32_t score;
  int32_t comments;
  bool valid;
  char title[160];
  char by[24];
  char url[240];
};

struct Comment {
  bool valid;
  uint32_t time;
  char by[24];
  char *text; // PSRAM, owned
};

struct Data {
  uint32_t ids[kMaxIds];
  Story stories[kMaxStories];
};

void *psAlloc(size_t n) { return heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

void domainOf(const char *url, char *out, size_t cap) {
  const char *p = strstr(url, "://");
  p = p ? p + 3 : url;
  if (!strncmp(p, "www.", 4)) p += 4;
  size_t n = 0;
  while (p[n] && p[n] != '/' && p[n] != '?' && p[n] != ':' && n + 1 < cap) {
    out[n] = p[n];
    ++n;
  }
  out[n] = 0;
}

void ageText(uint32_t t, char *out, size_t cap) {
  time_t now = TimeService::now();
  if (now < 1600000000 || t == 0 || (time_t)t > now + 60) {
    out[0] = 0;
    return;
  }
  long d = (long)(now - (time_t)t);
  if (d < 60) snprintf(out, cap, "now");
  else if (d < 3600) snprintf(out, cap, "%ldm", d / 60);
  else if (d < 86400) snprintf(out, cap, "%ldh", d / 3600);
  else snprintf(out, cap, "%ldd", d / 86400);
}

void clean(const char *in, char *out, size_t cap) { oslogic::sanitizeText(in ? in : "", out, cap); }

// HTML fragment -> readable text in PSRAM (heading markers removed). Caller frees.
char *htmlText(const char *html) {
  size_t len = strlen(html);
  size_t cap = len + 64;
  bool cut = false;
  if (cap > kTextCap) {
    cap = kTextCap;
    cut = true;
  }
  char *out = static_cast<char *>(heap_caps_malloc(cap + 32, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!out) return nullptr;
  size_t n = oslogic::htmlToText(html, len, out, cap, nullptr);
  if (n >= cap) n = cap - 1;
  out[n] = 0;
  size_t w = 0;
  for (size_t r = 0; r < n; ++r)
    if (out[r] != oslogic::kHeadingMarker1 && out[r] != oslogic::kHeadingMarker2) out[w++] = out[r];
  out[w] = 0;
  if (cut) strcat(out, "\n\n(text shortened)");
  return out;
}

class NewsApp : public AppBase {
public:
  ~NewsApp() override { releaseAll(); }
  AppId id() const override { return AppId::News; }
  const char *title() const override { return "News"; }

  void onCreate(lv_obj_t *root, const Intent &) override {
    root_ = root;
    data_ = static_cast<Data *>(psAlloc(sizeof(Data)));
    Ui::header(root, "News", LV_SYMBOL_REFRESH, [](void *ud) { static_cast<NewsApp *>(ud)->refresh(); }, this);
    lv_obj_t *body = Ui::body(root);
    lv_obj_clear_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_bottom(body, 0, 0);
    tab_ = Settings::getInt("news", "tab", 0);
    if (tab_ < 0 || tab_ >= kTabs) tab_ = 0;
    lv_obj_t *t = Ui::tabs(
        body, kTabNames, kTabs, tab_,
        [](void *ud, int i) {
          auto *self = static_cast<NewsApp *>(ud);
          if (i == self->tab_) return;
          self->tab_ = i;
          Settings::setInt("news", "tab", i);
          self->loadTab(false);
        },
        this);
    lv_obj_set_width(t, lv_pct(100));
    status_ = Ui::label(body, "", Theme::small());
    lv_label_set_long_mode(status_, LV_LABEL_LONG_DOT);
    lv_obj_set_width(status_, lv_pct(100));
    list_ = Ui::column(body, 8);
    lv_obj_set_width(list_, lv_pct(100));
    lv_obj_set_flex_grow(list_, 1);
    lv_obj_set_style_pad_hor(list_, 0, 0);
    lv_obj_set_style_pad_top(list_, 0, 0);
    lv_obj_set_style_pad_bottom(list_, 16, 0);
    KIT_EVENT(list_, NewsApp, onListScroll, LV_EVENT_SCROLL);
    KIT_EVENT(list_, NewsApp, onListScrollEnd, LV_EVENT_SCROLL_END);
    if (!data_) {
      Ui::emptyState(list_, IconId::News, "Not enough memory to load stories.");
      return;
    }
    loadTab(false);
  }

  void onDestroy() override {
    lv_async_call_cancel(asyncLoadMore, this);
    lv_async_call_cancel(asyncReloadTab, this);
    resetLoading();
    closeReader();
    releaseAll();
  }

  bool onBack() override {
    if (!reader_) return false;
    closeReader();
    return true;
  }

  void onEvent(const UiEvent &ev) override {
    if (ev.type != EventType::NetResult || !data_) return;
    const char *body = static_cast<const char *>(ev.payload);
    bool ok = ev.i0 >= 200 && ev.i0 < 300 && body;
    if (ev.requestId == reqList_) {
      reqList_ = 0;
      onListResult(ok, ev.i0, body);
      return;
    }
    for (int i = 0; i < kBatch; ++i) {
      if (batch_[i].req != ev.requestId || !ev.requestId) continue;
      batch_[i].req = 0;
      Story &s = data_->stories[batch_[i].slot];
      s.valid = ok && parseStory(body, s);
      if (--batchPending_ == 0) batchDone();
      return;
    }
    if (ev.requestId == reqItem_) {
      reqItem_ = 0;
      onItemResult(ok, ev.i0, body);
      return;
    }
    for (int i = 0; i < kCommentFetch; ++i) {
      if (reqComment_[i] != ev.requestId || !ev.requestId) continue;
      reqComment_[i] = 0;
      if (ok) parseComment(body, comments_[i]);
      if (--commentsPending_ == 0) renderComments();
      return;
    }
  }

private:
  struct Pending {
    uint32_t req;
    int slot;
  };
  struct Ctx {
    NewsApp *app;
    int idx;
  };

  lv_obj_t *root_ = nullptr;
  lv_obj_t *list_ = nullptr;
  lv_obj_t *status_ = nullptr;
  lv_obj_t *moreBtn_ = nullptr;
  lv_obj_t *reader_ = nullptr;
  lv_obj_t *readerText_ = nullptr;
  lv_obj_t *commentsBox_ = nullptr;
  Data *data_ = nullptr;
  int tab_ = 0;
  int nIds_ = 0;
  int nStories_ = 0;  // slots requested so far
  int rendered_ = 0;  // slots turned into rows
  int pageEnd_ = 0;
  int nextFetch_ = 0;
  bool loading_ = false;
  bool fromCache_ = false;
  bool pullArmed_ = false;
  time_t cacheAt_ = 0;
  uint32_t reqList_ = 0;
  Pending batch_[kBatch] = {};
  int batchPending_ = 0;
  Ctx ctx_[kMaxStories] = {};

  // reader
  int readerIdx_ = -1;
  uint32_t reqItem_ = 0;
  uint32_t reqComment_[kCommentFetch] = {};
  Comment comments_[kCommentFetch] = {};
  int commentsPending_ = 0;

  void releaseAll() {
    freeComments();
    if (data_) heap_caps_free(data_);
    data_ = nullptr;
  }

  void freeComments() {
    for (auto &c : comments_) {
      if (c.text) heap_caps_free(c.text);
      c = Comment{};
    }
  }

  static bool wifiUp() { return SystemState::snapshot().wifiConnected; }

  // ------------------------------------------------------------ list
  void refresh() {
    if (reader_) {
      openReader(readerIdx_);
      return;
    }
    loadTab(true);
  }

  static void asyncLoadMore(void *ud) { static_cast<NewsApp *>(ud)->loadMore(); }
  static void asyncReloadTab(void *ud) { static_cast<NewsApp *>(ud)->loadTab(true); }

  void resetLoading() {
    if (reqList_) NetService::cancel(reqList_);
    reqList_ = 0;
    for (auto &b : batch_) {
      if (b.req) NetService::cancel(b.req);
      b = Pending{};
    }
    batchPending_ = 0;
    loading_ = false;
  }

  void clearList() {
    lv_async_call_cancel(asyncLoadMore, this);
    lv_obj_clean(list_);
    moreBtn_ = nullptr;
    rendered_ = 0;
    nStories_ = 0;
    nextFetch_ = 0;
    pageEnd_ = 0;
    lv_obj_scroll_to_y(list_, 0, LV_ANIM_OFF);
  }

  void loadTab(bool force) {
    resetLoading();
    clearList();
    nIds_ = 0;
    fromCache_ = showCache();
    if (!wifiUp()) {
      if (!fromCache_) {
        Ui::emptyState(list_, IconId::News, "Offline. Connect to Wi-Fi to load stories.");
        Ui::button(
            list_, "Wi-Fi settings", true,
            [](void *) { AppManager::launch(AppId::Settings, makeIntent("page", "wifi")); }, nullptr);
      } else if (force) {
        Toast::show(ToastKind::Warning, "Offline - showing saved stories");
      }
      updateStatus();
      return;
    }
    char url[96];
    snprintf(url, sizeof(url), "%s%s.json", kBase, kFeeds[tab_]);
    reqList_ = NetService::get(url, ParseKind::Json, 16 * 1024);
    AppManager::trackRequest(reqList_, this);
    loading_ = true;
    if (!fromCache_) Ui::label(list_, "Loading stories...", Theme::muted());
    updateStatus();
  }

  void onListResult(bool ok, int32_t code, const char *body) {
    loading_ = false;
    int n = 0;
    if (ok) {
      JsonDocument doc(Json::psram());
      if (!deserializeJson(doc, body)) {
        for (JsonVariant v : doc.as<JsonArray>()) {
          if (n >= kMaxIds) break;
          uint32_t id = v.as<uint32_t>();
          if (id) data_->ids[n++] = id;
        }
      }
    }
    if (!ok || n == 0) {
      if (fromCache_) {
        Toast::show(ToastKind::Warning, "Could not refresh - showing saved stories");
      } else {
        clearList();
        char msg[96];
        snprintf(msg, sizeof(msg), "Could not load stories: %s",
                 code < 0 ? NetService::errorText(code) : (ok ? "empty list" : "server error"));
        Ui::emptyState(list_, IconId::News, msg);
        Ui::button(list_, "Retry", true, [](void *ud) { lv_async_call(asyncReloadTab, ud); }, this);
      }
      updateStatus();
      return;
    }
    nIds_ = n;
    fromCache_ = false;
    clearList();
    loadMore();
  }

  void loadMore() {
    if (loading_ || nStories_ >= nIds_ || nStories_ >= kMaxStories) return;
    pageEnd_ = nStories_ + kPage;
    if (pageEnd_ > nIds_) pageEnd_ = nIds_;
    if (pageEnd_ > kMaxStories) pageEnd_ = kMaxStories;
    nextFetch_ = nStories_;
    loading_ = true;
    if (moreBtn_) lv_obj_del(moreBtn_);
    moreBtn_ = Ui::label(list_, "Loading stories...", Theme::muted());
    updateStatus();
    fetchBatch();
  }

  void fetchBatch() {
    batchPending_ = 0;
    for (int i = 0; i < kBatch && nextFetch_ < pageEnd_; ++i, ++nextFetch_) {
      Story &s = data_->stories[nextFetch_];
      s = Story{};
      s.id = data_->ids[nextFetch_];
      char url[80];
      snprintf(url, sizeof(url), "%sitem/%lu.json", kBase, (unsigned long)s.id);
      batch_[i].req = NetService::get(url, ParseKind::Json, 64 * 1024);
      batch_[i].slot = nextFetch_;
      AppManager::trackRequest(batch_[i].req, this);
      ++batchPending_;
    }
    nStories_ = nextFetch_;
    if (batchPending_ == 0) pageDone();
  }

  void batchDone() {
    if (nextFetch_ < pageEnd_) {
      renderRows();
      fetchBatch();
    } else {
      pageDone();
    }
  }

  void pageDone() {
    loading_ = false;
    renderRows();
    if (pageEnd_ <= kPage) writeCache();
    updateStatus();
  }

  bool parseStory(const char *body, Story &s) {
    JsonDocument filter;
    filter["id"] = true;
    filter["title"] = true;
    filter["by"] = true;
    filter["url"] = true;
    filter["score"] = true;
    filter["descendants"] = true;
    filter["time"] = true;
    filter["deleted"] = true;
    filter["dead"] = true;
    JsonDocument doc(Json::psram());
    if (deserializeJson(doc, body, DeserializationOption::Filter(filter))) return false;
    if ((doc["deleted"] | false) || (doc["dead"] | false) || doc["title"].isNull()) return false;
    clean(doc["title"] | "", s.title, sizeof(s.title));
    clean(doc["by"] | "", s.by, sizeof(s.by));
    strlcpy(s.url, doc["url"] | "", sizeof(s.url));
    s.score = doc["score"] | 0;
    s.comments = doc["descendants"] | 0;
    s.time = doc["time"] | 0u;
    return true;
  }

  void renderRows() {
    if (moreBtn_) {
      lv_obj_del(moreBtn_);
      moreBtn_ = nullptr;
    }
    // called only when a whole batch has finished: every slot below nStories_ is final
    for (; rendered_ < nStories_; ++rendered_)
      if (data_->stories[rendered_].valid) addRow(rendered_);
    if (loading_) {
      moreBtn_ = Ui::label(list_, "Loading more stories...", Theme::muted());
    } else if (nStories_ < nIds_ && nStories_ < kMaxStories) {
      moreBtn_ = Ui::button(list_, "Load more", false, [](void *ud) { lv_async_call(asyncLoadMore, ud); }, this);
      lv_obj_set_width(moreBtn_, lv_pct(100));
    }
  }

  void addRow(int idx) {
    const Story &s = data_->stories[idx];
    lv_obj_t *row = Ui::card(list_);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_style(row, Theme::tilePressed(), LV_STATE_PRESSED);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(row, 4, 0);
    char buf[200];
    snprintf(buf, sizeof(buf), "%d. %s", idx + 1, s.title);
    lv_obj_t *t = Ui::labelWrap(row, buf);
    lv_obj_clear_flag(t, LV_OBJ_FLAG_CLICKABLE);
    char dom[48], age[12];
    domainOf(s.url, dom, sizeof(dom));
    ageText(s.time, age, sizeof(age));
    int n = 0;
    if (dom[0]) n += snprintf(buf + n, sizeof(buf) - (size_t)n, "%s  \xE2\x80\xA2  ", dom);
    n += snprintf(buf + n, sizeof(buf) - (size_t)n, "%ld pts  \xE2\x80\xA2  %ld comments", (long)s.score,
                  (long)s.comments);
    if (age[0]) snprintf(buf + n, sizeof(buf) - (size_t)n, "  \xE2\x80\xA2  %s", age);
    lv_obj_t *m = Ui::labelWrap(row, buf, Theme::small());
    lv_obj_clear_flag(m, LV_OBJ_FLAG_CLICKABLE);
    ctx_[idx] = Ctx{this, idx};
    lv_obj_add_event_cb(
        row,
        [](lv_event_t *e) {
          auto *c = static_cast<Ctx *>(lv_event_get_user_data(e));
          c->app->openReader(c->idx);
        },
        LV_EVENT_CLICKED, &ctx_[idx]);
  }

  void updateStatus() {
    char buf[96];
    if (loading_) {
      snprintf(buf, sizeof(buf), "%s - loading...", kTabNames[tab_]);
    } else if (fromCache_) {
      struct tm tm;
      localtime_r(&cacheAt_, &tm);
      char tb[16];
      strftime(tb, sizeof(tb), Settings::get().h24 ? "%H:%M" : "%I:%M %p", &tm);
      snprintf(buf, sizeof(buf), "Saved %02d/%02d %s  \xE2\x80\xA2  pull down to refresh", tm.tm_mday, tm.tm_mon + 1, tb);
    } else if (nIds_ > 0) {
      snprintf(buf, sizeof(buf), "%d of %d stories  \xE2\x80\xA2  pull down to refresh", rendered_, nIds_);
    } else {
      buf[0] = 0;
    }
    if (pullArmed_) strlcpy(buf, "Release to refresh", sizeof(buf));
    lv_label_set_text(status_, buf);
  }

  void onListScroll(lv_event_t *) {
    bool armed = lv_obj_get_scroll_y(list_) < kPullArm;
    if (armed && !pullArmed_) {
      pullArmed_ = true;
      updateStatus();
    }
  }

  void onListScrollEnd(lv_event_t *) {
    if (!pullArmed_) return;
    pullArmed_ = false;
    loadTab(true);
  }

  // ------------------------------------------------------------ offline cache
  void cacheName(char *out, size_t cap) const { snprintf(out, cap, "news_%s", kFeeds[tab_]); }

  void writeCache() {
    JsonDocument doc(Json::psram());
    JsonArray arr = doc["items"].to<JsonArray>();
    for (int i = 0; i < nStories_ && i < kPage; ++i) {
      const Story &s = data_->stories[i];
      if (!s.valid) continue;
      JsonObject o = arr.add<JsonObject>();
      o["i"] = s.id;
      o["t"] = s.time;
      o["s"] = s.score;
      o["c"] = s.comments;
      o["ti"] = s.title;
      o["b"] = s.by;
      o["u"] = s.url;
    }
    size_t len = measureJson(doc);
    char *buf = static_cast<char *>(heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!buf) return;
    serializeJson(doc, buf, len + 1);
    char name[32];
    cacheName(name, sizeof(name));
    NetService::cacheWrite(name, buf, len);
    heap_caps_free(buf);
  }

  bool showCache() {
    char name[32];
    cacheName(name, sizeof(name));
    char *c = NetService::cacheRead(name, &cacheAt_);
    if (!c) return false;
    JsonDocument doc(Json::psram());
    bool ok = !deserializeJson(doc, c);
    free(c);
    if (!ok) return false;
    int n = 0;
    for (JsonObject o : doc["items"].as<JsonArray>()) {
      if (n >= kPage) break;
      Story &s = data_->stories[n];
      s = Story{};
      s.id = o["i"] | 0u;
      s.time = o["t"] | 0u;
      s.score = o["s"] | 0;
      s.comments = o["c"] | 0;
      strlcpy(s.title, o["ti"] | "", sizeof(s.title));
      strlcpy(s.by, o["b"] | "", sizeof(s.by));
      strlcpy(s.url, o["u"] | "", sizeof(s.url));
      s.valid = s.id != 0;
      data_->ids[n] = s.id;
      ++n;
    }
    if (n == 0) return false;
    lv_obj_clean(list_);
    moreBtn_ = nullptr;
    nStories_ = n;
    rendered_ = 0;
    for (; rendered_ < n; ++rendered_)
      if (data_->stories[rendered_].valid) addRow(rendered_);
    return true;
  }

  // ------------------------------------------------------------ reader
  void closeReader() {
    if (reqItem_) NetService::cancel(reqItem_);
    reqItem_ = 0;
    for (auto &r : reqComment_) {
      if (r) NetService::cancel(r);
      r = 0;
    }
    commentsPending_ = 0;
    freeComments();
    if (reader_) lv_obj_del(reader_);
    reader_ = readerText_ = commentsBox_ = nullptr;
    readerIdx_ = -1;
  }

  void openReader(int idx) {
    if (idx < 0 || idx >= nStories_ || !data_) return;
    closeReader();
    readerIdx_ = idx;
    const Story &s = data_->stories[idx];
    reader_ = Ui::column(root_, 10);
    lv_obj_add_style(reader_, Theme::screen(), 0);
    lv_obj_set_pos(reader_, 0, Ui::kHeaderH);
    lv_obj_set_size(reader_, lv_obj_get_width(root_), lv_obj_get_height(root_) - Ui::kHeaderH);
    lv_obj_set_style_pad_bottom(reader_, 24, 0);
    Ui::labelWrap(reader_, s.title, Theme::title());
    char meta[120], age[12], dom[48];
    ageText(s.time, age, sizeof(age));
    domainOf(s.url, dom, sizeof(dom));
    snprintf(meta, sizeof(meta), "by %s%s%s  \xE2\x80\xA2  %ld pts%s%s", s.by[0] ? s.by : "unknown", age[0] ? "  \xE2\x80\xA2  " : "",
             age, (long)s.score, dom[0] ? "\n" : "", dom);
    Ui::labelWrap(reader_, meta, Theme::small());
    lv_obj_t *btns = Ui::row(reader_, 8);
    lv_obj_t *open = Ui::button(btns, "Open article", true, [](void *ud) { static_cast<NewsApp *>(ud)->openArticle(); }, this);
    lv_obj_set_flex_grow(open, 1);
    Ui::iconButton(btns, LV_SYMBOL_UPLOAD, [](void *ud) { static_cast<NewsApp *>(ud)->share(); }, this, 44);
    Ui::vecButton(btns, IconId::Star, [](void *ud) { static_cast<NewsApp *>(ud)->bookmark(); }, this, 44);
    Ui::divider(reader_);
    readerText_ = Ui::labelWrap(reader_, wifiUp() ? "Loading..." : "Offline - the story text needs Wi-Fi.", Theme::muted());
    commentsBox_ = Ui::plain(reader_);
    lv_obj_set_size(commentsBox_, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(commentsBox_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(commentsBox_, 8, 0);
    if (!wifiUp()) return;
    char url[80];
    snprintf(url, sizeof(url), "%sitem/%lu.json", kBase, (unsigned long)s.id);
    reqItem_ = NetService::get(url, ParseKind::Json, 64 * 1024);
    AppManager::trackRequest(reqItem_, this);
  }

  void articleUrl(char *out, size_t cap) const {
    const Story &s = data_->stories[readerIdx_];
    if (s.url[0]) strlcpy(out, s.url, cap);
    else snprintf(out, cap, "https://news.ycombinator.com/item?id=%lu", (unsigned long)s.id);
  }

  void openArticle() {
    if (readerIdx_ < 0) return;
    char url[256];
    articleUrl(url, sizeof(url));
    AppManager::launch(AppId::Browser, makeIntent("open_url", url));
  }

  void share() {
    if (readerIdx_ < 0) return;
    char url[256], text[400];
    articleUrl(url, sizeof(url));
    snprintf(text, sizeof(text), "%.120s %s", data_->stories[readerIdx_].title, url);
    AppManager::launch(AppId::Messages, makeIntent("share", text));
  }

  void bookmark() {
    if (readerIdx_ < 0) return;
    char url[256], text[400];
    articleUrl(url, sizeof(url));
    snprintf(text, sizeof(text), "%.80s\n%s", data_->stories[readerIdx_].title, url);
    AppManager::launch(AppId::Bookmarks, makeIntent("add", text));
  }

  void onItemResult(bool ok, int32_t code, const char *body) {
    if (!reader_) return;
    if (!ok) {
      char msg[96];
      snprintf(msg, sizeof(msg), "Could not load the story: %s", code < 0 ? NetService::errorText(code) : "server error");
      lv_label_set_text(readerText_, msg);
      return;
    }
    JsonDocument filter;
    filter["text"] = true;
    filter["kids"] = true;
    filter["score"] = true;
    filter["descendants"] = true;
    JsonDocument doc(Json::psram());
    if (deserializeJson(doc, body, DeserializationOption::Filter(filter))) {
      lv_label_set_text(readerText_, "The story could not be read.");
      return;
    }
    const char *html = doc["text"] | "";
    if (html[0]) {
      char *txt = htmlText(html);
      if (txt) {
        lv_label_set_text(readerText_, txt);
        heap_caps_free(txt);
      } else {
        lv_label_set_text(readerText_, "Not enough memory for the story text.");
      }
      lv_obj_remove_style(readerText_, Theme::muted(), 0);
      lv_obj_add_style(readerText_, Theme::text(), 0);
    } else {
      lv_label_set_text(readerText_, "Link post - tap Open article to read it in Browser.");
    }
    JsonArray kids = doc["kids"].as<JsonArray>();
    int total = doc["descendants"] | 0;
    char head[40];
    snprintf(head, sizeof(head), "Top comments (%d total)", total);
    if (kids.size() == 0) {
      Ui::sectionTitle(commentsBox_, "No comments yet");
      return;
    }
    Ui::sectionTitle(commentsBox_, head);
    Ui::label(commentsBox_, "Loading comments...", Theme::muted());
    commentsPending_ = 0;
    int i = 0;
    for (JsonVariant k : kids) {
      if (i >= kCommentFetch) break;
      char url[80];
      snprintf(url, sizeof(url), "%sitem/%lu.json", kBase, (unsigned long)k.as<uint32_t>());
      reqComment_[i] = NetService::get(url, ParseKind::Json, 32 * 1024);
      AppManager::trackRequest(reqComment_[i], this);
      ++commentsPending_;
      ++i;
    }
  }

  void parseComment(const char *body, Comment &c) {
    JsonDocument filter;
    filter["by"] = true;
    filter["text"] = true;
    filter["time"] = true;
    filter["deleted"] = true;
    filter["dead"] = true;
    JsonDocument doc(Json::psram());
    if (deserializeJson(doc, body, DeserializationOption::Filter(filter))) return;
    if ((doc["deleted"] | false) || (doc["dead"] | false)) return;
    const char *html = doc["text"] | "";
    if (!html[0]) return;
    c.text = htmlText(html);
    if (!c.text) return;
    clean(doc["by"] | "", c.by, sizeof(c.by));
    c.time = doc["time"] | 0u;
    c.valid = true;
  }

  void renderComments() {
    if (!commentsBox_) return;
    // drop the temporary "Loading comments..." row (last child)
    uint32_t n = lv_obj_get_child_cnt(commentsBox_);
    if (n > 1) lv_obj_del(lv_obj_get_child(commentsBox_, (int32_t)n - 1));
    int shown = 0;
    for (auto &c : comments_) {
      if (!c.valid || shown >= kComments) continue;
      lv_obj_t *box = Ui::plain(commentsBox_);
      lv_obj_set_size(box, lv_pct(100), LV_SIZE_CONTENT);
      lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
      lv_obj_set_style_pad_left(box, 12, 0);
      lv_obj_set_style_pad_row(box, 4, 0);
      lv_obj_set_style_border_side(box, LV_BORDER_SIDE_LEFT, 0);
      lv_obj_set_style_border_width(box, 3, 0);
      lv_obj_set_style_border_color(box, Theme::pal().accent, 0);
      char meta[48], age[12];
      ageText(c.time, age, sizeof(age));
      snprintf(meta, sizeof(meta), "%s%s%s", c.by[0] ? c.by : "unknown", age[0] ? "  \xE2\x80\xA2  " : "", age);
      Ui::label(box, meta, Theme::small());
      Ui::labelWrap(box, c.text);
      ++shown;
    }
    if (shown == 0) Ui::label(commentsBox_, "Comments could not be loaded.", Theme::muted());
    freeComments();
  }
};
} // namespace

AppBase *createNewsApp() { return new (std::nothrow) NewsApp(); }
