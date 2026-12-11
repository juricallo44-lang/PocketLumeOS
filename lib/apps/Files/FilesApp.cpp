#include "FilesApp.h"

#include <ctype.h>
#include <esp_heap_caps.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "AppKit.h"
#include "AppManager.h"
#include "FsJobs.h"
#include "Settings.h"
#include "Storage.h"
#include "Toast.h"

namespace {
constexpr int kMaxEntries = 200;
constexpr int kCrumbs = 8;
const char *const kRoots[2] = {FS_ROOT, SD_ROOT};
const char *const kRootNames[2] = {"Internal", "SD card"};

enum class Kind : uint8_t { Dir, Text, Image, Audio, Other };

Kind kindOf(const DirEntry &e) {
  if (e.isDir) return Kind::Dir;
  const char *n = e.name;
  static const char *const text[] = {"txt", "md", "json", "csv", "log", "ini", "jsonl"};
  static const char *const img[] = {"jpg", "jpeg", "sjpg", "png", "bmp"};
  for (const char *x : text)
    if (Storage::hasExt(n, x)) return Kind::Text;
  for (const char *x : img)
    if (Storage::hasExt(n, x)) return Kind::Image;
  if (Storage::hasExt(n, "wav") || Storage::hasExt(n, "mp3") || Storage::hasExt(n, "flac")) return Kind::Audio;
  return Kind::Other;
}

const char *symbolFor(Kind k) {
  switch (k) {
  case Kind::Dir: return LV_SYMBOL_DIRECTORY;
  case Kind::Text: return LV_SYMBOL_FILE;
  case Kind::Image: return LV_SYMBOL_IMAGE;
  case Kind::Audio: return LV_SYMBOL_AUDIO;
  default: return LV_SYMBOL_FILE;
  }
}

void fmtSize(uint64_t b, char *out, size_t cap) {
  if (b < 1024) snprintf(out, cap, "%u B", (unsigned)b);
  else if (b < 1024 * 1024) snprintf(out, cap, "%.1f KB", b / 1024.0);
  else if (b < 1024ull * 1024 * 1024) snprintf(out, cap, "%.1f MB", b / (1024.0 * 1024));
  else snprintf(out, cap, "%.2f GB", b / (1024.0 * 1024 * 1024));
}

void fmtDate(uint32_t t, char *out, size_t cap) {
  // before 2001 means the clock was unset; LittleFS reports 0xFFFFFFFF (2106)
  // for entries that never had a time stamp
  if (t < 1000000000u || t >= 4102444800u) {
    strlcpy(out, "-", cap);
    return;
  }
  time_t tt = (time_t)t;
  struct tm tm;
  localtime_r(&tt, &tm);
  strftime(out, cap, Settings::get().h24 ? "%d/%m/%Y %H:%M" : "%d/%m/%Y %I:%M %p", &tm);
}

int s_sortMode = 0; // qsort comparator context (UI task only)
int cmpEntries(const void *a, const void *b) {
  const DirEntry *x = static_cast<const DirEntry *>(a), *y = static_cast<const DirEntry *>(b);
  if (x->isDir != y->isDir) return x->isDir ? -1 : 1;
  if (s_sortMode == 1 && x->size != y->size) return x->size > y->size ? -1 : 1;
  if (s_sortMode == 2 && x->mtime != y->mtime) return x->mtime > y->mtime ? -1 : 1;
  return strcasecmp(x->name, y->name);
}

bool validName(const char *n) {
  if (!n[0] || !strcmp(n, ".") || !strcmp(n, "..")) return false;
  for (const char *p = n; *p; ++p)
    if (*p == '/' || *p == '\\' || *p == ':' || (unsigned char)*p < 32) return false;
  return strlen(n) < 60;
}

class FilesApp : public AppBase {
public:
  ~FilesApp() override {
    if (entries_) heap_caps_free(entries_);
  }
  AppId id() const override { return AppId::Files; }
  const char *title() const override { return "Files"; }

  void onCreate(lv_obj_t *root, const Intent &) override {
    entries_ = static_cast<DirEntry *>(heap_caps_calloc(kMaxEntries, sizeof(DirEntry), MALLOC_CAP_SPIRAM));
    Ui::header(root, "Files", LV_SYMBOL_PLUS, [](void *ud) { static_cast<FilesApp *>(ud)->newFolder(); }, this);
    lv_obj_t *body = Ui::body(root);
    lv_obj_clear_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_bottom(body, 4, 0);
    lv_obj_set_style_pad_row(body, 6, 0);
    root_ = Settings::getInt("files", "root", 0) == 1 ? 1 : 0;
    sort_ = Settings::getInt("files", "sort", 0);
    if (sort_ < 0 || sort_ > 2) sort_ = 0;
    lv_obj_t *t = Ui::tabs(
        body, kRootNames, 2, root_,
        [](void *ud, int i) {
          auto *self = static_cast<FilesApp *>(ud);
          self->root_ = i;
          Settings::setInt("files", "root", i);
          strlcpy(self->path_, kRoots[i], sizeof(self->path_));
          self->refresh();
        },
        this);
    lv_obj_set_width(t, lv_pct(100));
    lv_obj_t *u = Ui::row(body, 8);
    lv_obj_set_flex_align(u, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    usageBar_ = Ui::progressBar(u, 56, 8);
    usageLbl_ = Ui::label(u, "", Theme::small());
    lv_label_set_long_mode(usageLbl_, LV_LABEL_LONG_DOT);
    lv_obj_set_width(usageLbl_, 10);
    lv_obj_set_flex_grow(usageLbl_, 1);
    Ui::dropdown(
        u, "Name\nSize\nDate", sort_,
        [](void *ud, int i) {
          auto *self = static_cast<FilesApp *>(ud);
          self->sort_ = i;
          Settings::setInt("files", "sort", i);
          self->refresh();
        },
        this);
    crumbs_ = Ui::row(body, 2);
    lv_obj_add_flag(crumbs_, LV_OBJ_FLAG_CLICKABLE); // drag-scrollable from its gaps too
    lv_obj_add_flag(crumbs_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(crumbs_, LV_DIR_HOR);
    lv_obj_set_scrollbar_mode(crumbs_, LV_SCROLLBAR_MODE_OFF);
    list_ = Ui::column(body, 4);
    lv_obj_set_width(list_, lv_pct(100));
    lv_obj_set_flex_grow(list_, 1);
    lv_obj_set_style_pad_all(list_, 0, 0);
    strlcpy(path_, kRoots[root_], sizeof(path_));
    refresh();
  }

  void onResume() override { refresh(); }

  void onDestroy() override {
    if (job_) FsJobs::cancel(job_);
    job_ = 0;
    lv_async_call_cancel(asyncRefresh, this);
  }

  bool onBack() override {
    if (!strcmp(path_, kRoots[root_])) return false;
    goUp();
    return true;
  }

  void onEvent(const UiEvent &ev) override {
    if (!job_ || ev.requestId != job_) return;
    if (ev.type == EventType::FsProgress) {
      if (progBar_) lv_bar_set_value(progBar_, ev.i0, LV_ANIM_OFF);
      if (progLbl_) {
        char t[48];
        snprintf(t, sizeof(t), "%ld%%  \xE2\x80\xA2  %ld KB", (long)ev.i0, (long)ev.i1);
        lv_label_set_text(progLbl_, t);
      }
      return;
    }
    if (ev.type != EventType::FsDone) return;
    job_ = 0;
    if (progBar_) Ui::closeModal();
    if (ev.i0 == 1) Toast::show(ToastKind::Success, jobDoneText_);
    else if (ev.i0 < 0) Toast::show(ToastKind::Info, "Cancelled");
    else Toast::show(ToastKind::Error, "The operation failed (disk full or file busy?)");
    lv_async_call(asyncRefresh, this);
  }

private:
  struct Ctx {
    FilesApp *app;
    int idx;
  };

  DirEntry *entries_ = nullptr;
  int n_ = 0;
  int root_ = 0;
  int sort_ = 0;
  char path_[192] = {0};
  lv_obj_t *usageBar_ = nullptr;
  lv_obj_t *usageLbl_ = nullptr;
  lv_obj_t *crumbs_ = nullptr;
  lv_obj_t *list_ = nullptr;
  Ctx ctx_[kMaxEntries] = {};
  Ctx crumbCtx_[kCrumbs] = {};
  size_t crumbLen_[kCrumbs] = {};
  int menuIdx_ = -1;
  uint32_t job_ = 0;
  lv_obj_t *progBar_ = nullptr;
  lv_obj_t *progLbl_ = nullptr;
  char jobDoneText_[48] = {0};

  static void asyncRefresh(void *ud) { static_cast<FilesApp *>(ud)->refresh(); }

  bool sdReady() const { return Storage::sdMounted(); }

  void selectedPath(int idx, char *out, size_t cap) const { Storage::joinPath(out, cap, path_, entries_[idx].name); }

  // ------------------------------------------------------------ listing
  void refresh() {
    lv_obj_clean(list_);
    updateUsage();
    buildCrumbs();
    n_ = 0;
    if (root_ == 1 && !sdReady()) {
      Ui::emptyState(list_, IconId::Files,
                     "No SD card mounted. Insert a FAT32-formatted microSD card and tap Remount SD below.");
      lv_obj_t *rb = Ui::button(
          list_, LV_SYMBOL_REFRESH " Remount SD card", true,
          [](void *ud) {
            auto *self = static_cast<FilesApp *>(ud);
            if (Storage::remountSd()) Toast::show(ToastKind::Success, "SD card mounted");
            else Toast::show(ToastKind::Warning, "No SD card detected");
            lv_async_call(asyncRefresh, self);
          },
          this);
      lv_obj_set_width(rb, lv_pct(100));
      return;
    }
    if (!entries_) {
      Ui::emptyState(list_, IconId::Files, "Not enough memory to list files.");
      return;
    }
    if (!Storage::isDir(path_)) strlcpy(path_, kRoots[root_], sizeof(path_));
    n_ = Storage::listDir(path_, entries_, kMaxEntries);
    if (n_ < 0) n_ = 0;
    s_sortMode = sort_;
    if (n_ > 1) qsort(entries_, (size_t)n_, sizeof(DirEntry), cmpEntries);
    if (n_ == 0) {
      Ui::emptyState(list_, IconId::Files, "This folder is empty.");
      return;
    }
    for (int i = 0; i < n_; ++i) addRow(i);
    if (n_ == kMaxEntries) Ui::label(list_, "Showing the first 200 items", Theme::muted());
  }

  void updateUsage() {
    if (root_ == 1 && !sdReady()) {
      lv_bar_set_value(usageBar_, 0, LV_ANIM_OFF);
      lv_label_set_text(usageLbl_, "Not mounted");
      return;
    }
    FsUsage u = Storage::usage(kRoots[root_]);
    int pct = u.total ? (int)(u.used * 100 / u.total) : 0;
    lv_bar_set_value(usageBar_, pct, LV_ANIM_OFF);
    char a[16], b[16], t[48];
    fmtSize(u.used, a, sizeof(a));
    fmtSize(u.total, b, sizeof(b));
    snprintf(t, sizeof(t), "%s / %s", a, b);
    lv_label_set_text(usageLbl_, t);
  }

  void buildCrumbs() {
    lv_obj_clean(crumbs_);
    size_t rootLen = strlen(kRoots[root_]);
    // segment ends: root, then each '/' after it, then the full path
    size_t ends[32];
    int ne = 0;
    ends[ne++] = rootLen;
    for (size_t i = rootLen + 1; path_[i] && ne < 31; ++i)
      if (path_[i] == '/') ends[ne++] = i;
    if (strlen(path_) > rootLen) ends[ne++] = strlen(path_);
    int first = ne > kCrumbs ? ne - kCrumbs : 0;
    for (int k = first; k < ne; ++k) {
      char seg[64];
      if (k == 0) strlcpy(seg, kRootNames[root_], sizeof(seg));
      else {
        size_t s = ends[k - 1] + 1, e = ends[k];
        size_t n = e - s < sizeof(seg) - 1 ? e - s : sizeof(seg) - 1;
        memcpy(seg, path_ + s, n);
        seg[n] = 0;
      }
      if (k > first) Ui::label(crumbs_, LV_SYMBOL_RIGHT, Theme::small());
      int ci = k - first;
      crumbLen_[ci] = ends[k];
      crumbCtx_[ci] = Ctx{this, ci};
      lv_obj_t *b = Ui::button(crumbs_, seg, k == ne - 1,
                               [](void *ud) {
                                 auto *c = static_cast<Ctx *>(ud);
                                 FilesApp *self = c->app;
                                 self->path_[self->crumbLen_[c->idx]] = 0;
                                 lv_async_call(asyncRefresh, self);
                               },
                               &crumbCtx_[ci]);
      lv_obj_set_height(b, 30);
    }
    lv_obj_update_layout(crumbs_);
    lv_obj_scroll_to_x(crumbs_, LV_COORD_MAX, LV_ANIM_OFF);
  }

  void addRow(int i) {
    const DirEntry &e = entries_[i];
    Kind k = kindOf(e);
    char sub[64], sz[16], dt[24];
    fmtDate(e.mtime, dt, sizeof(dt));
    if (e.isDir) snprintf(sub, sizeof(sub), "Folder  \xE2\x80\xA2  %s", dt);
    else {
      fmtSize(e.size, sz, sizeof(sz));
      snprintf(sub, sizeof(sub), "%s  \xE2\x80\xA2  %s", sz, dt);
    }
    Ui::RowOpts o;
    o.symbol = symbolFor(k);
    o.subtitle = sub;
    o.chevron = e.isDir;
    o.accentIcon = e.isDir;
    ctx_[i] = Ctx{this, i};
    lv_obj_t *row = Ui::listRow(list_, e.name, o,
                                [](void *ud) {
                                  auto *c = static_cast<Ctx *>(ud);
                                  c->app->open(c->idx);
                                },
                                &ctx_[i]);
    lv_obj_add_event_cb(
        row,
        [](lv_event_t *ev) {
          lv_indev_wait_release(lv_indev_get_act());
          auto *c = static_cast<Ctx *>(lv_event_get_user_data(ev));
          c->app->menu(c->idx);
        },
        LV_EVENT_LONG_PRESSED, &ctx_[i]);
  }

  void goUp() {
    char *s = strrchr(path_, '/');
    size_t rootLen = strlen(kRoots[root_]);
    if (!s || (size_t)(s - path_) < rootLen) strlcpy(path_, kRoots[root_], sizeof(path_));
    else *s = 0;
    refresh();
  }

  // ------------------------------------------------------------ open
  void open(int idx) {
    if (idx < 0 || idx >= n_) return;
    char p[256];
    selectedPath(idx, p, sizeof(p));
    const DirEntry &e = entries_[idx];
    if (e.isDir) {
      if (strlen(p) >= sizeof(path_)) {
        Toast::show(ToastKind::Warning, "Folder path is too long");
        return;
      }
      strlcpy(path_, p, sizeof(path_));
      lv_async_call(asyncRefresh, this);
      return;
    }
    if (Storage::hasExt(e.name, "bin")) {
      AppManager::launch(AppId::AppStore, makeIntent("flash_bin", p));
      return;
    }
    switch (kindOf(e)) {
    case Kind::Text:
      if (!strncmp(path_, FS_ROOT "/notes", strlen(FS_ROOT "/notes")) && Storage::hasExt(e.name, "txt"))
        AppManager::launch(AppId::Notes, makeIntent("open_path", p));
      else AppManager::launch(AppId::Books, makeIntent("open_path", p));
      break;
    case Kind::Image: AppManager::launch(AppId::Photos, makeIntent("open_path", p)); break;
    case Kind::Audio: AppManager::launch(AppId::Music, makeIntent("open_path", p)); break;
    default: info(idx); break;
    }
  }

  // ------------------------------------------------------------ actions
  void menu(int idx) {
    if (idx < 0 || idx >= n_) return;
    menuIdx_ = idx;
    static char copyTo[32], moveTo[32];
    int other = 1 - root_;
    snprintf(copyTo, sizeof(copyTo), "Copy to %s", kRootNames[other]);
    snprintf(moveTo, sizeof(moveTo), "Move to %s", kRootNames[other]);
    static const char *items[6];
    items[0] = "Open";
    items[1] = "Rename";
    items[2] = "Delete";
    items[3] = copyTo;
    items[4] = moveTo;
    items[5] = "Info";
    Ui::actionSheet(entries_[idx].name, items, 6,
                    [](void *ud, int k) {
                      auto *self = static_cast<FilesApp *>(ud);
                      int i = self->menuIdx_;
                      switch (k) {
                      case 0: self->open(i); break;
                      case 1: self->rename(i); break;
                      case 2: self->remove(i); break;
                      case 3: self->transfer(i, false); break;
                      case 4: self->transfer(i, true); break;
                      default: self->info(i); break;
                      }
                    },
                    this);
  }

  void rename(int idx) {
    Ui::prompt("Rename", entries_[idx].name, "Rename",
               [](void *ud, const char *text) {
                 auto *self = static_cast<FilesApp *>(ud);
                 if (!validName(text)) {
                   Toast::show(ToastKind::Error, "Names can't contain / \\ : and must be under 60 characters");
                   return;
                 }
                 char from[256], to[256];
                 self->selectedPath(self->menuIdx_, from, sizeof(from));
                 Storage::joinPath(to, sizeof(to), self->path_, text);
                 if (Storage::exists(to)) {
                   Toast::show(ToastKind::Error, "A file with that name already exists");
                   return;
                 }
                 if (Storage::rename(from, to)) Toast::show(ToastKind::Success, "Renamed");
                 else Toast::show(ToastKind::Error, "Rename failed");
                 lv_async_call(asyncRefresh, self);
               },
               this);
  }

  void remove(int idx) {
    char msg[120];
    snprintf(msg, sizeof(msg), "Delete \"%.60s\"%s? This can't be undone.", entries_[idx].name,
             entries_[idx].isDir ? " and everything in it" : "");
    Ui::confirm("Delete", msg, "Delete",
                [](void *ud) {
                  auto *self = static_cast<FilesApp *>(ud);
                  char p[256];
                  self->selectedPath(self->menuIdx_, p, sizeof(p));
                  if (self->entries_[self->menuIdx_].isDir) {
                    self->startJob(FsJobs::removeTree(p), "Deleting", "Deleted");
                  } else {
                    if (Storage::remove(p)) Toast::show(ToastKind::Success, "Deleted");
                    else Toast::show(ToastKind::Error, "Delete failed");
                    lv_async_call(asyncRefresh, self);
                  }
                },
                this, true);
  }

  void transfer(int idx, bool move) {
    int other = 1 - root_;
    if (!sdReady()) {
      Toast::show(ToastKind::Warning, "No SD card is mounted");
      return;
    }
    if (job_) {
      Toast::show(ToastKind::Warning, "Another file operation is running");
      return;
    }
    char src[256], dst[256], dir[256];
    selectedPath(idx, src, sizeof(src));
    // mirror the relative path on the other root (books/, music/, photos/... stay in place)
    const char *rel = path_ + strlen(kRoots[root_]);
    snprintf(dir, sizeof(dir), "%s%s", kRoots[other], rel);
    Storage::mkdirs(dir);
    Storage::joinPath(dst, sizeof(dst), dir, entries_[idx].name);
    if (Storage::exists(dst)) {
      // keep both: "name (copy).ext"
      const char *name = entries_[idx].name;
      const char *dot = entries_[idx].isDir ? nullptr : strrchr(name, '.');
      char alt[sizeof(entries_[0].name) + 8];
      if (dot) snprintf(alt, sizeof(alt), "%.*s (copy)%s", (int)(dot - name), name, dot);
      else snprintf(alt, sizeof(alt), "%s (copy)", name);
      Storage::joinPath(dst, sizeof(dst), dir, alt);
    }
    startJob(move ? FsJobs::move(src, dst) : FsJobs::copy(src, dst), move ? "Moving" : "Copying", move ? "Moved" : "Copied");
  }

  void startJob(uint32_t id, const char *title, const char *done) {
    if (!id) {
      Toast::show(ToastKind::Error, "File task is busy - try again");
      return;
    }
    job_ = id;
    track(id);
    strlcpy(jobDoneText_, done, sizeof(jobDoneText_));
    lv_obj_t *col = Ui::sheet(title, 200);
    progBar_ = Ui::progressBar(col, 280, 12);
    lv_bar_set_range(progBar_, 0, 100);
    lv_obj_add_event_cb(
        progBar_,
        [](lv_event_t *e) {
          auto *self = static_cast<FilesApp *>(lv_event_get_user_data(e));
          self->progBar_ = nullptr;
          self->progLbl_ = nullptr;
        },
        LV_EVENT_DELETE, this);
    progLbl_ = Ui::label(col, "Starting...", Theme::muted());
    Ui::button(col, "Cancel", false,
               [](void *ud) {
                 auto *self = static_cast<FilesApp *>(ud);
                 if (self->job_) FsJobs::cancel(self->job_);
               },
               this);
  }

  void newFolder() {
    if (root_ == 1 && !sdReady()) {
      Toast::show(ToastKind::Warning, "No SD card is mounted");
      return;
    }
    Ui::prompt("New folder", "", "Create",
               [](void *ud, const char *text) {
                 auto *self = static_cast<FilesApp *>(ud);
                 if (!validName(text)) {
                   Toast::show(ToastKind::Error, "Names can't contain / \\ : and must be under 60 characters");
                   return;
                 }
                 char p[256];
                 Storage::joinPath(p, sizeof(p), self->path_, text);
                 if (Storage::exists(p)) Toast::show(ToastKind::Error, "That name is already used");
                 else if (Storage::mkdirs(p)) Toast::show(ToastKind::Success, "Folder created");
                 else Toast::show(ToastKind::Error, "Could not create the folder");
                 lv_async_call(asyncRefresh, self);
               },
               this);
  }

  void info(int idx) {
    const DirEntry &e = entries_[idx];
    char p[256], sz[16], dt[24], msg[400];
    selectedPath(idx, p, sizeof(p));
    fmtSize(e.isDir ? Storage::dirSize(p) : e.size, sz, sizeof(sz));
    fmtDate(e.mtime, dt, sizeof(dt));
    const char *kind = e.isDir ? "Folder" : kindOf(e) == Kind::Text ? "Text" : kindOf(e) == Kind::Image ? "Image"
                                         : kindOf(e) == Kind::Audio
                                               ? (Storage::hasExt(e.name, "mp3")
                                                      ? "MP3 audio"
                                                      : (Storage::hasExt(e.name, "flac") ? "FLAC audio" : "WAV audio"))
                                               : "File (no app opens this type)";
    snprintf(msg, sizeof(msg), "Type: %s\nSize: %s\nModified: %s\nPath: %s", kind, sz, dt, p);
    Ui::info(e.name, msg);
  }
};
} // namespace

AppBase *createFilesApp() { return new (std::nothrow) FilesApp(); }
