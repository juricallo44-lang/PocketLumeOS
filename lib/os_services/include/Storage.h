// Storage — LittleFS (/littlefs) + SD (/sd) through the ESP-IDF VFS. Every
// file operation holds the recursive FsMutex. JSON documents carry "v": 1;
// corrupt files are renamed *.bad and recreated empty (with a toast).
#pragma once
#include <ArduinoJson.h>
#include <stddef.h>
#include <stdint.h>

#define FS_ROOT "/littlefs"
#define SD_ROOT "/sd"

struct DirEntry {
  char name[256]; // whole long names (FAT allows 255 characters); longer UTF-8 names are skipped
  bool isDir;
  uint32_t size;
  uint32_t mtime;
};

struct FsUsage {
  uint64_t total;
  uint64_t used;
};

namespace Json {
ArduinoJson::Allocator *psram(); // PSRAM-backed allocator for JsonDocument
}

namespace Storage {
bool begin();                 // mount LittleFS (format on first failure), SD, create folders, seed content
bool littlefsMounted();
bool sdMounted();
bool remountSd();
void lock();
void unlock();

bool exists(const char *path);
bool isDir(const char *path);
int64_t fileSize(const char *path);
uint32_t mtime(const char *path);
char *readAll(const char *path, size_t *len, size_t maxBytes); // PSRAM, NUL-terminated; caller frees (free())
bool readText(const char *path, char *out, size_t cap);
bool writeAtomic(const char *path, const void *data, size_t len); // .tmp then rename
bool writeTextAtomic(const char *path, const char *text);
bool appendLine(const char *path, const char *line);
int listDir(const char *path, DirEntry *out, int max); // sorted by name, dirs first
bool mkdirs(const char *path);
bool remove(const char *path);      // files, or directories recursively
bool rename(const char *from, const char *to);
// Chunked copy; progress(pctDone) returns false to cancel. Returns 1 ok, 0 fail, -1 cancelled
int copy(const char *from, const char *to, bool (*progress)(int pct, uint32_t kb, void *ctx), void *ctx);
FsUsage usage(const char *root);
uint64_t dirSize(const char *path);
void joinPath(char *out, size_t cap, const char *dir, const char *name);
const char *baseName(const char *path);
const char *extension(const char *path); // lower-case compare helper input, no dot
bool hasExt(const char *path, const char *ext); // case-insensitive

bool loadJson(const char *path, JsonDocument &doc);   // false + empty doc if missing/corrupt
bool saveJson(const char *path, JsonDocument &doc);   // sets "v": 1
void seedFirstBoot();
bool clearCaches();
bool eraseUserData();
} // namespace Storage

struct FsLock {
  FsLock() { Storage::lock(); }
  ~FsLock() { Storage::unlock(); }
  FsLock(const FsLock &) = delete;
  FsLock &operator=(const FsLock &) = delete;
};
