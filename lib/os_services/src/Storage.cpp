#include "Storage.h"

#include <Arduino.h>
#include <LittleFS.h>
#include <dirent.h>
#include <errno.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "EventBus.h"
#include "SdCard.h"
#include "SeedContent.h"

namespace {
SemaphoreHandle_t s_mutex = nullptr;
bool s_lfs = false;

struct PsramAlloc : ArduinoJson::Allocator {
  void *allocate(size_t n) override { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
  void deallocate(void *p) override { heap_caps_free(p); }
  void *reallocate(void *p, size_t n) override { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
};
PsramAlloc s_alloc;

int cmpEntries(const void *a, const void *b) {
  const DirEntry *x = static_cast<const DirEntry *>(a);
  const DirEntry *y = static_cast<const DirEntry *>(b);
  if (x->isDir != y->isDir) return x->isDir ? -1 : 1;
  return strcasecmp(x->name, y->name);
}

bool removeTree(const char *path) {
  struct stat st;
  if (stat(path, &st) != 0) return false;
  if (!S_ISDIR(st.st_mode)) return unlink(path) == 0;
  DIR *d = opendir(path);
  if (d) {
    struct dirent *e;
    char child[256];
    while ((e = readdir(d)) != nullptr) {
      if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
      Storage::joinPath(child, sizeof(child), path, e->d_name);
      removeTree(child);
    }
    closedir(d);
  }
  return rmdir(path) == 0;
}

uint64_t sizeTree(const char *path) {
  struct stat st;
  if (stat(path, &st) != 0) return 0;
  if (!S_ISDIR(st.st_mode)) return (uint64_t)st.st_size;
  uint64_t total = 0;
  DIR *d = opendir(path);
  if (!d) return 0;
  struct dirent *e;
  char child[256];
  while ((e = readdir(d)) != nullptr) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
    Storage::joinPath(child, sizeof(child), path, e->d_name);
    total += sizeTree(child);
  }
  closedir(d);
  return total;
}
} // namespace

namespace Json {
ArduinoJson::Allocator *psram() { return &s_alloc; }
} // namespace Json

namespace Storage {

void lock() {
  if (s_mutex) xSemaphoreTakeRecursive(s_mutex, portMAX_DELAY);
}
void unlock() {
  if (s_mutex) xSemaphoreGiveRecursive(s_mutex);
}

bool begin() {
  if (!s_mutex) s_mutex = xSemaphoreCreateRecursiveMutex();
  FsLock l;
  s_lfs = LittleFS.begin(true, FS_ROOT, 10, "spiffs");
  if (!s_lfs) log_e("littlefs: mount failed");
  else log_i("littlefs: %u KB used of %u KB", (unsigned)(LittleFS.usedBytes() >> 10), (unsigned)(LittleFS.totalBytes() >> 10));
  static const char *const dirs[] = {"/notes", "/journal", "/books", "/msgs", "/mail", "/mail/inbox", "/mail/sent",
                                     "/mail/drafts", "/mail/trash", "/cache", "/calendar", "/music", "/photos",
                                     "/recordings"};
  char p[64];
  for (const char *d : dirs) {
    snprintf(p, sizeof(p), FS_ROOT "%s", d);
    mkdirs(p);
  }
  SdCard::mount();
  if (SdCard::mounted()) {
    static const char *const sdDirs[] = {"/books", "/music", "/photos", "/notes", "/recordings"};
    for (const char *d : sdDirs) {
      snprintf(p, sizeof(p), SD_ROOT "%s", d);
      mkdirs(p);
    }
  }
  return s_lfs;
}

bool littlefsMounted() { return s_lfs; }
bool sdMounted() { return SdCard::mounted(); }

bool remountSd() {
  FsLock l;
  if (!SdCard::remount()) return false;
  char p[64];
  static const char *const sdDirs[] = {"/books", "/music", "/photos", "/notes", "/recordings"};
  for (const char *d : sdDirs) {
    snprintf(p, sizeof(p), SD_ROOT "%s", d);
    mkdirs(p);
  }
  return true;
}

bool exists(const char *path) {
  FsLock l;
  struct stat st;
  return stat(path, &st) == 0;
}

bool isDir(const char *path) {
  FsLock l;
  struct stat st;
  return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

int64_t fileSize(const char *path) {
  FsLock l;
  struct stat st;
  if (stat(path, &st) != 0) return -1;
  return (int64_t)st.st_size;
}

uint32_t mtime(const char *path) {
  FsLock l;
  struct stat st;
  if (stat(path, &st) != 0) return 0;
  return (uint32_t)st.st_mtime;
}

char *readAll(const char *path, size_t *len, size_t maxBytes) {
  FsLock l;
  FILE *f = fopen(path, "rb");
  if (!f) return nullptr;
  fseek(f, 0, SEEK_END);
  long sz = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (sz < 0) sz = 0;
  size_t n = (size_t)sz;
  if (maxBytes && n > maxBytes) n = maxBytes;
  char *buf = static_cast<char *>(heap_caps_malloc(n + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!buf) {
    fclose(f);
    return nullptr;
  }
  size_t got = fread(buf, 1, n, f);
  fclose(f);
  buf[got] = 0;
  if (len) *len = got;
  return buf;
}

bool readText(const char *path, char *out, size_t cap) {
  FsLock l;
  FILE *f = fopen(path, "rb");
  if (!f) {
    if (cap) out[0] = 0;
    return false;
  }
  size_t got = fread(out, 1, cap - 1, f);
  out[got] = 0;
  fclose(f);
  return true;
}

bool writeAtomic(const char *path, const void *data, size_t len) {
  FsLock l;
  char tmp[200];
  snprintf(tmp, sizeof(tmp), "%s.tmp", path);
  FILE *f = fopen(tmp, "wb");
  if (!f) return false;
  size_t w = len ? fwrite(data, 1, len, f) : 0;
  bool ok = (w == len) && fflush(f) == 0;
  fclose(f);
  if (!ok) {
    unlink(tmp);
    return false;
  }
  unlink(path);
  return ::rename(tmp, path) == 0;
}

bool writeTextAtomic(const char *path, const char *text) { return writeAtomic(path, text, strlen(text)); }

bool appendLine(const char *path, const char *line) {
  FsLock l;
  FILE *f = fopen(path, "ab");
  if (!f) return false;
  fputs(line, f);
  fputc('\n', f);
  fclose(f);
  return true;
}

int listDir(const char *path, DirEntry *out, int max) {
  FsLock l;
  DIR *d = opendir(path);
  if (!d) return -1;
  int n = 0;
  struct dirent *e;
  char child[256];
  while ((e = readdir(d)) != nullptr && n < max) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
    size_t nl = strlen(e->d_name);
    if (nl >= 4 && !strcmp(e->d_name + nl - 4, ".tmp")) continue;
    DirEntry &de = out[n];
    if (nl >= sizeof(de.name)) continue; // a cut name would open nothing
    memcpy(de.name, e->d_name, nl + 1);
    joinPath(child, sizeof(child), path, e->d_name);
    struct stat st;
    if (stat(child, &st) == 0) {
      de.isDir = S_ISDIR(st.st_mode);
      de.size = (uint32_t)st.st_size;
      de.mtime = (uint32_t)st.st_mtime;
    } else {
      de.isDir = e->d_type == DT_DIR;
      de.size = 0;
      de.mtime = 0;
    }
    ++n;
  }
  closedir(d);
  qsort(out, (size_t)n, sizeof(DirEntry), cmpEntries);
  return n;
}

bool mkdirs(const char *path) {
  FsLock l;
  char buf[200];
  strncpy(buf, path, sizeof(buf) - 1);
  buf[sizeof(buf) - 1] = 0;
  for (char *p = buf + 1; *p; ++p) {
    if (*p == '/') {
      *p = 0;
      mkdir(buf, 0775);
      *p = '/';
    }
  }
  if (mkdir(buf, 0775) == 0) return true;
  return errno == EEXIST || isDir(buf);
}

bool remove(const char *path) {
  FsLock l;
  return removeTree(path);
}

bool rename(const char *from, const char *to) {
  FsLock l;
  return ::rename(from, to) == 0;
}

int copy(const char *from, const char *to, bool (*progress)(int, uint32_t, void *), void *ctx) {
  struct stat st;
  {
    FsLock l;
    if (stat(from, &st) != 0) return 0;
  }
  if (S_ISDIR(st.st_mode)) {
    mkdirs(to);
    DirEntry *entries = static_cast<DirEntry *>(heap_caps_malloc(sizeof(DirEntry) * 128, MALLOC_CAP_SPIRAM));
    if (!entries) return 0;
    int n = listDir(from, entries, 128);
    int rc = 1;
    char a[256], b[256];
    for (int i = 0; i < n && rc == 1; ++i) {
      joinPath(a, sizeof(a), from, entries[i].name);
      joinPath(b, sizeof(b), to, entries[i].name);
      rc = copy(a, b, progress, ctx);
    }
    heap_caps_free(entries);
    return rc;
  }
  const size_t kChunk = 4096;
  uint8_t *buf = static_cast<uint8_t *>(heap_caps_malloc(kChunk, MALLOC_CAP_SPIRAM));
  if (!buf) return 0;
  FILE *in = nullptr;
  FILE *out = nullptr;
  {
    FsLock l;
    in = fopen(from, "rb");
    out = fopen(to, "wb");
  }
  int rc = 1;
  if (!in || !out) rc = 0;
  uint64_t total = (uint64_t)st.st_size, done = 0;
  while (rc == 1) {
    size_t r;
    {
      FsLock l; // hold per chunk so other tasks can interleave
      r = fread(buf, 1, kChunk, in);
      if (r > 0 && fwrite(buf, 1, r, out) != r) rc = 0;
    }
    if (r == 0) break;
    done += r;
    if (progress && !progress(total ? (int)(done * 100 / total) : 100, (uint32_t)(done >> 10), ctx)) rc = -1;
    vTaskDelay(1);
  }
  {
    FsLock l;
    if (in) fclose(in);
    if (out) fclose(out);
    if (rc != 1) unlink(to);
  }
  heap_caps_free(buf);
  return rc;
}

FsUsage usage(const char *root) {
  FsUsage u{0, 0};
  FsLock l;
  if (!strcmp(root, FS_ROOT) && s_lfs) {
    u.total = LittleFS.totalBytes();
    u.used = LittleFS.usedBytes();
  } else if (!strcmp(root, SD_ROOT) && SdCard::mounted()) {
    u.total = SdCard::totalBytes();
    u.used = SdCard::usedBytes();
  }
  return u;
}

uint64_t dirSize(const char *path) {
  FsLock l;
  return sizeTree(path);
}

void joinPath(char *out, size_t cap, const char *dir, const char *name) {
  size_t dl = strlen(dir);
  if (dl && dir[dl - 1] == '/') snprintf(out, cap, "%s%s", dir, name);
  else snprintf(out, cap, "%s/%s", dir, name);
}

const char *baseName(const char *path) {
  const char *s = strrchr(path, '/');
  return s ? s + 1 : path;
}

const char *extension(const char *path) {
  const char *b = baseName(path);
  const char *d = strrchr(b, '.');
  return d ? d + 1 : "";
}

bool hasExt(const char *path, const char *ext) { return strcasecmp(extension(path), ext) == 0; }

bool loadJson(const char *path, JsonDocument &doc) {
  doc.clear();
  size_t len = 0;
  char *buf = readAll(path, &len, 512 * 1024);
  if (!buf) return false;
  DeserializationError err = deserializeJson(doc, buf, len);
  heap_caps_free(buf);
  if (err) {
    char bad[200];
    snprintf(bad, sizeof(bad), "%s.bad", path);
    {
      FsLock l;
      unlink(bad);
      ::rename(path, bad);
    }
    doc.clear();
    char msg[96];
    snprintf(msg, sizeof(msg), "%s was corrupt; reset", baseName(path));
    EventBus::toast(ToastKind::Warning, msg);
    log_w("json: %s corrupt (%s), moved to .bad", path, err.c_str());
    return false;
  }
  return true;
}

bool saveJson(const char *path, JsonDocument &doc) {
  doc["v"] = 1;
  size_t n = measureJson(doc);
  char *buf = static_cast<char *>(heap_caps_malloc(n + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!buf) return false;
  serializeJson(doc, buf, n + 1);
  bool ok = writeAtomic(path, buf, n);
  heap_caps_free(buf);
  return ok;
}

void seedFirstBoot() {
  FsLock l;
  if (exists(FS_ROOT "/.seeded")) return;
  SeedContent::writeAll();
  writeTextAtomic(FS_ROOT "/.seeded", "1");
  log_i("seed: bundled content written");
}

bool clearCaches() { return remove(FS_ROOT "/cache") && mkdirs(FS_ROOT "/cache"); }

bool eraseUserData() {
  static const char *const files[] = {"/notes", "/journal", "/msgs", "/mail", "/cache", "/calendar", "/recordings",
                                      "/contacts.json", "/tasks.json", "/reminders.json", "/shopping.json",
                                      "/habits.json", "/water.json", "/wallet.json", "/bookmarks.json",
                                      "/calllog.json", "/maps_pins.json", "/calc_tape.json", "/notifs.json",
                                      "/.seeded"};
  char p[96];
  bool ok = true;
  for (const char *f : files) {
    snprintf(p, sizeof(p), FS_ROOT "%s", f);
    if (exists(p)) ok &= remove(p);
  }
  return ok;
}

} // namespace Storage
