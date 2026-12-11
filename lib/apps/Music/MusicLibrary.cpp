#include "MusicLibrary.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <atomic>
#include <dirent.h>
#include <esp_heap_caps.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "AudioService.h"
#include "Log.h"
#include "Storage.h"
#include "os_logic/flacmeta.h"
#include "os_logic/mp3meta.h"

namespace MusicLib {
namespace {

constexpr const char *kListsPath = FS_ROOT "/music_lists.json";
// The whole SD card (music is often not in /music), and /music on the flash
constexpr const char *kRoots[2] = {SD_ROOT, FS_ROOT "/music"};
constexpr int kMaxDepth = 12;
constexpr int kMaxFavs = kMaxTracks;
constexpr uint32_t kSaveDelayMs = 1500;
constexpr size_t kMaxArt = 2 * 1024 * 1024;
using Path = char[320];

enum : uint8_t { kIdle, kRunning, kDone };

struct Playlist {
  char name[kNameLen];
  int n;
  int cap;
  Path *paths;
};

Track *s_table = nullptr;
int s_n = 0;
Track *s_stage = nullptr;
int s_stageN = 0;
std::atomic<uint8_t> s_scan{kIdle};
std::atomic<int> s_examined{0};
std::atomic<int> s_skippedAudio{0};
std::atomic<int> s_skippedLong{0};
std::atomic<int> s_skippedErr{0};
uint32_t s_gen = 1;
RemapFn s_hook = nullptr;

Path *s_favs = nullptr;
uint32_t *s_favHash = nullptr;
int s_nFav = 0;
Path *s_recent = nullptr;
int s_nRecent = 0;
Playlist s_pl[kMaxPlaylists] = {};
int s_nPl = 0;
bool s_dirty = false;
uint32_t s_dirtyAt = 0;

uint32_t hashPath(const char *s) {
  uint32_t h = 2166136261u;
  while (*s) {
    h ^= (uint8_t)*s++;
    h *= 16777619u;
  }
  return h;
}

void *psram(size_t n) { return heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM); }

void touch() { // lists changed: saved shortly (the table generation stays)
  s_dirty = true;
  s_dirtyAt = millis();
}

int findIn(const Track *t, int n, const char *path, uint32_t h) {
  for (int i = 0; i < n; ++i)
    if (t[i].hash == h && !strcmp(t[i].path, path)) return i;
  return -1;
}

size_t readAt(void *ctx, uint32_t off, uint8_t *buf, size_t len) {
  Storage::lock();
  FILE *f = static_cast<FILE *>(ctx);
  size_t n = fseek(f, (long)off, SEEK_SET) == 0 ? fread(buf, 1, len, f) : 0;
  Storage::unlock();
  return n;
}

// Fills t for a playable file (any task). False when the file can't be read.
bool probeFile(const char *path, uint32_t size, Track &t) {
  memset(&t, 0, sizeof(t));
  strlcpy(t.path, path, sizeof(t.path));
  t.hash = hashPath(t.path);
  t.size = size;
  if (Storage::hasExt(path, "mp3")) {
    t.mp3 = true;
    Storage::lock();
    FILE *f = fopen(path, "rb");
    Storage::unlock();
    if (!f) return false;
    oslogic::Id3Info id;
    memset(&id, 0, sizeof(id));
    if (oslogic::readId3(readAt, f, size, id)) {
      strlcpy(t.title, id.title, sizeof(t.title));
      strlcpy(t.artist, id.artist, sizeof(t.artist));
      strlcpy(t.album, id.album, sizeof(t.album));
      t.trackNo = id.track;
      t.year = id.year;
      t.artOffset = id.artOffset;
      t.artLen = id.artLen;
      t.artPng = id.artPng;
    }
    oslogic::Mp3Info mi;
    if (oslogic::probeMp3(readAt, f, size, id.tagSize, mi) && mi.first.layer == 3) {
      t.valid = true;
      t.durMs = mi.durationMs;
      t.rate = mi.first.rate;
      t.bitrate = mi.avgBitrate;
      t.channels = mi.first.channels;
      t.vbr = mi.vbr;
    }
    Storage::lock();
    fclose(f);
    Storage::unlock();
  } else if (Storage::hasExt(path, "flac")) {
    t.flac = true;
    Storage::lock();
    FILE *f = fopen(path, "rb");
    Storage::unlock();
    if (!f) return false;
    oslogic::FlacInfo fi;
    if (oslogic::probeFlac(readAt, f, size, fi)) {
      strlcpy(t.title, fi.title, sizeof(t.title));
      strlcpy(t.artist, fi.artist, sizeof(t.artist));
      strlcpy(t.album, fi.album, sizeof(t.album));
      t.trackNo = fi.track;
      t.year = fi.year;
      t.artOffset = fi.artOffset;
      t.artLen = fi.artLen;
      t.artPng = fi.artPng;
      t.valid = true;
      t.durMs = fi.durationMs;
      t.rate = fi.rate;
      t.bitrate = fi.bitrate;
      t.channels = fi.channels;
      t.bits = fi.bits;
      t.vbr = true;
    }
    Storage::lock();
    fclose(f);
    Storage::unlock();
  } else {
    AudioService::WavInfo wi;
    if (AudioService::probeWav(path, wi)) {
      t.valid = true;
      t.rate = wi.rate;
      t.channels = (uint8_t)wi.channels;
      t.bits = (uint8_t)wi.bits;
      uint32_t bps = wi.rate * wi.channels * (wi.bits / 8);
      t.durMs = bps ? (uint32_t)((uint64_t)wi.dataBytes * 1000 / bps) : 0;
      t.bitrate = bps * 8;
    }
  }
  if (!t.title[0]) {
    strlcpy(t.title, Storage::baseName(path), sizeof(t.title));
    char *dot = strrchr(t.title, '.');
    if (dot && dot != t.title) *dot = 0;
  }
  return true;
}

int cmpTrack(const Track &x, const Track &y) {
  int r = strcasecmp(x.title, y.title);
  return r ? r : strcmp(x.path, y.path);
}

// Iterative heapsort: O(N log N) worst-case, O(1) stack (never overflows on
// 484-byte Track structs), and yields periodically to feed IDLE0 watchdog.
void sortTracks(Track *arr, int n) {
  if (n <= 1) return;
  Track *tmp = static_cast<Track *>(heap_caps_malloc(sizeof(Track), MALLOC_CAP_SPIRAM));
  if (!tmp) return;
  auto swapAt = [&](int i, int j) {
    *tmp = arr[i];
    arr[i] = arr[j];
    arr[j] = *tmp;
  };
  int ops = 0;
  auto siftDown = [&](int start, int end) {
    int root = start;
    while (root * 2 + 1 <= end) {
      int child = root * 2 + 1;
      int sw = root;
      if (cmpTrack(arr[sw], arr[child]) < 0) sw = child;
      if (child + 1 <= end && cmpTrack(arr[sw], arr[child + 1]) < 0) sw = child + 1;
      if (sw == root) return;
      swapAt(root, sw);
      root = sw;
      if ((++ops & 31) == 0) vTaskDelay(1);
    }
  };
  for (int start = (n - 2) / 2; start >= 0; --start) siftDown(start, n - 1);
  for (int end = n - 1; end > 0; --end) {
    swapAt(end, 0);
    siftDown(0, end - 1);
  }
  heap_caps_free(tmp);
}

bool isOtherAudio(const char *name) {
  static const char *const kOther[] = {"m4a", "aac", "ogg", "opus", "wma", "alac", "aiff", "aif", "ape"};
  const char *ext = Storage::extension(name);
  if (!ext || !ext[0]) return false;
  for (const char *e : kOther)
    if (!strcasecmp(ext, e)) return true;
  return false;
}

// System folders and the folders the OS keeps its own files in
bool skipDir(const char *dir, const char *name) {
  if (name[0] == '.') return true; // hidden dotfiles/macOS ._ folders
  static const char *const kSystem[] = {"$RECYCLE.BIN", "System Volume Information", "LOST.DIR", "FOUND.000", "Android"};
  for (const char *s : kSystem)
    if (!strcasecmp(name, s)) return true;
  if (!strcmp(dir, SD_ROOT)) {
    static const char *const kOs[] = {"photos", "recordings", "notes", "books"};
    for (const char *s : kOs)
      if (!strcasecmp(name, s)) return true;
  }
  return false;
}

// Reads a folder as a stream (no entry limit), probes its tracks, and walks
// the subfolders after closing it, so only one folder is open at a time.
void walk(const char *dir, int depth) {
  if (depth > kMaxDepth || s_stageN >= kMaxTracks) return;
  Storage::lock();
  DIR *d = opendir(dir);
  Storage::unlock();
  if (!d) return;
  char *subs = nullptr; // subfolder names, NUL-separated
  size_t subsLen = 0, subsCap = 0;
  const size_t dl = strlen(dir);
  Path p;
  int yielded = 0;
  for (;;) {
    if ((++yielded & 7) == 0) vTaskDelay(1); // feed IDLE0 watchdog on large SD cards
    bool fits = false, isDir = false, typeUnknown = false;
    Storage::lock();
    struct dirent *e = readdir(d);
    if (e) {
      isDir = e->d_type == DT_DIR;
      typeUnknown = e->d_type == DT_UNKNOWN;
      fits = dl + 1 + strlen(e->d_name) < sizeof(p); // never cut a path: it would open nothing
      if (fits) Storage::joinPath(p, sizeof(p), dir, e->d_name);
    }
    Storage::unlock();
    if (!e) break;
    if (!fits) {
      s_skippedLong.fetch_add(1);
      continue;
    }
    const char *name = Storage::baseName(p);
    if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
    struct stat st = {};
    bool haveStat = false;
    if (typeUnknown) {
      Storage::lock();
      haveStat = stat(p, &st) == 0;
      Storage::unlock();
      if (haveStat) isDir = S_ISDIR(st.st_mode);
    }
    if (isDir) {
      if (depth >= kMaxDepth || skipDir(dir, name)) continue;
      size_t nl = strlen(name) + 1;
      if (subsLen + nl > subsCap) {
        size_t cap = subsCap ? subsCap * 2 : 2048;
        while (cap < subsLen + nl) cap *= 2;
        char *grown = static_cast<char *>(heap_caps_realloc(subs, cap, MALLOC_CAP_SPIRAM));
        if (!grown) continue;
        subs = grown;
        subsCap = cap;
      }
      memcpy(subs + subsLen, name, nl);
      subsLen += nl;
    } else if (s_stageN < kMaxTracks && AudioService::isPlayable(name)) {
      bool ok = haveStat;
      if (!ok) {
        Storage::lock();
        ok = stat(p, &st) == 0;
        Storage::unlock();
      }
      if (ok && probeFile(p, (uint32_t)st.st_size, s_stage[s_stageN])) ++s_stageN;
      else s_skippedErr.fetch_add(1);
      s_examined.fetch_add(1);
      vTaskDelay(1);
    } else if (isOtherAudio(name)) {
      s_skippedAudio.fetch_add(1);
    }
  }
  Storage::lock();
  closedir(d);
  Storage::unlock();
  for (size_t off = 0; off < subsLen && s_stageN < kMaxTracks; off += strlen(subs + off) + 1) {
    Storage::joinPath(p, sizeof(p), dir, subs + off);
    walk(p, depth + 1);
  }
  heap_caps_free(subs);
}

void scanTask(void *) {
  Log::printf("music: scan start");
  for (int r = 0; r < 2; ++r) {
    if (r == 0 && !Storage::sdMounted()) continue;
    walk(kRoots[r], 0);
    vTaskDelay(1);
  }
  Log::printf("music: walk done (%d tracks, %d non-mp3/wav, %d long-path, %d open-err), sorting...", s_stageN,
              s_skippedAudio.load(), s_skippedLong.load(), s_skippedErr.load());
  sortTracks(s_stage, s_stageN);
  vTaskDelay(1);
  Log::printf("music: scan done (%d tracks)", s_stageN);
  s_scan.store(kDone);
  vTaskDelete(nullptr);
}

void applyFavs(Track *t, int n) {
  for (int i = 0; i < n; ++i) {
    t[i].fav = false;
    for (int k = 0; k < s_nFav && !t[i].fav; ++k) t[i].fav = s_favHash[k] == t[i].hash && !strcmp(s_favs[k], t[i].path);
  }
}

// ------------------------------------------------------------ lists file
bool plGrow(Playlist &p) {
  if (p.n < p.cap) return true;
  int cap = p.cap ? p.cap * 2 : 16;
  if (cap > kMaxPlaylistTracks) cap = kMaxPlaylistTracks;
  if (cap <= p.n) return false;
  Path *np = static_cast<Path *>(heap_caps_realloc(p.paths, sizeof(Path) * cap, MALLOC_CAP_SPIRAM));
  if (!np) return false;
  p.paths = np;
  p.cap = cap;
  return true;
}

void plFree(Playlist &p) {
  if (p.paths) heap_caps_free(p.paths);
  memset(&p, 0, sizeof(p));
}

void addFavPath(const char *path) {
  if (s_nFav >= kMaxFavs) return;
  strlcpy(s_favs[s_nFav], path, sizeof(Path));
  s_favHash[s_nFav++] = hashPath(path);
}

void load() {
  JsonDocument doc(Json::psram());
  if (!Storage::loadJson(kListsPath, doc)) return;
  for (JsonVariant v : doc["fav"].as<JsonArray>())
    if (v.is<const char *>()) addFavPath(v.as<const char *>());
  for (JsonVariant v : doc["recent"].as<JsonArray>()) {
    if (s_nRecent >= kMaxRecent || !v.is<const char *>()) continue;
    strlcpy(s_recent[s_nRecent++], v.as<const char *>(), sizeof(Path));
  }
  for (JsonObject o : doc["pl"].as<JsonArray>()) {
    if (s_nPl >= kMaxPlaylists) break;
    Playlist &p = s_pl[s_nPl];
    strlcpy(p.name, o["n"] | "Playlist", sizeof(p.name));
    JsonArray entries = o["t"].as<JsonArray>();
    for (JsonVariant v : entries) {
      if (!v.is<const char *>() || !plGrow(p)) break;
      strlcpy(p.paths[p.n++], v.as<const char *>(), sizeof(Path));
    }
    ++s_nPl;
  }
}

void save() {
  JsonDocument doc(Json::psram());
  JsonArray f = doc["fav"].to<JsonArray>();
  for (int i = 0; i < s_nFav; ++i) f.add(s_favs[i]);
  JsonArray r = doc["recent"].to<JsonArray>();
  for (int i = 0; i < s_nRecent; ++i) r.add(s_recent[i]);
  JsonArray pl = doc["pl"].to<JsonArray>();
  for (int i = 0; i < s_nPl; ++i) {
    JsonObject o = pl.add<JsonObject>();
    o["n"] = s_pl[i].name;
    JsonArray t = o["t"].to<JsonArray>();
    for (int k = 0; k < s_pl[i].n; ++k) t.add(s_pl[i].paths[k]);
  }
  Storage::saveJson(kListsPath, doc);
  s_dirty = false;
}

// ------------------------------------------------------------ groups
Group s_cmpG = Group::Album;

int parentLen(const Track &t) {
  const char *s = strrchr(t.path, '/');
  return s ? (int)(s - t.path) : 0;
}

int cmpGroup(Group g, const Track &a, const Track &b) {
  switch (g) {
  case Group::Album: return strcasecmp(albumOf(a), albumOf(b));
  case Group::Artist: return strcasecmp(artistOf(a), artistOf(b));
  default: {
    int la = parentLen(a), lb = parentLen(b);
    int r = strncasecmp(a.path, b.path, (size_t)(la < lb ? la : lb));
    return r ? r : la - lb;
  }
  }
}

int cmpIds(const void *x, const void *y) {
  uint16_t a = *static_cast<const uint16_t *>(x), b = *static_cast<const uint16_t *>(y);
  int r = cmpGroup(s_cmpG, s_table[a], s_table[b]);
  return r ? r : (int)a - (int)b;
}

int cmpAlbumOrder(const void *x, const void *y) {
  uint16_t a = *static_cast<const uint16_t *>(x), b = *static_cast<const uint16_t *>(y);
  int ta = s_table[a].trackNo ? s_table[a].trackNo : 9999, tb = s_table[b].trackNo ? s_table[b].trackNo : 9999;
  return ta != tb ? ta - tb : (int)a - (int)b;
}

} // namespace

// ------------------------------------------------------------ public
void begin() {
  if (s_table) return;
  s_table = static_cast<Track *>(psram(sizeof(Track) * kMaxTracks));
  s_favs = static_cast<Path *>(psram(sizeof(Path) * kMaxFavs));
  s_favHash = static_cast<uint32_t *>(psram(sizeof(uint32_t) * kMaxFavs));
  s_recent = static_cast<Path *>(psram(sizeof(Path) * kMaxRecent));
  if (!s_table || !s_favs || !s_favHash || !s_recent) {
    heap_caps_free(s_table);
    heap_caps_free(s_favs);
    heap_caps_free(s_favHash);
    heap_caps_free(s_recent);
    s_table = nullptr;
    s_favs = nullptr;
    s_favHash = nullptr;
    s_recent = nullptr;
    return;
  }
  load();
  rescan();
}

void rescan() {
  if (!s_table || s_scan.load() != kIdle) return;
  s_stage = static_cast<Track *>(heap_caps_malloc(sizeof(Track) * kMaxTracks, MALLOC_CAP_SPIRAM));
  if (!s_stage) return;
  s_stageN = 0;
  s_examined.store(0);
  s_skippedAudio.store(0);
  s_skippedLong.store(0);
  s_skippedErr.store(0);
  s_scan.store(kRunning);
  ++s_gen;
  if (xTaskCreatePinnedToCore(scanTask, "musicscan", 16384, nullptr, 1, nullptr, 0) != pdPASS) {
    heap_caps_free(s_stage);
    s_stage = nullptr;
    s_scan.store(kIdle);
  }
}

bool scanning() { return s_scan.load() != kIdle; }
int scanned() { return s_examined.load(); }
int skippedUnsupported() { return s_skippedAudio.load(); }
uint32_t generation() { return s_gen; }
void setRemapHook(RemapFn fn) { s_hook = fn; }

void poll() {
  if (s_scan.load() == kDone) {
    // files opened from elsewhere stay in the library
    for (int i = 0; i < s_n && s_stageN < kMaxTracks; ++i)
      if (s_table[i].extra && findIn(s_stage, s_stageN, s_table[i].path, s_table[i].hash) < 0)
        s_stage[s_stageN++] = s_table[i];
    int32_t *map = static_cast<int32_t *>(heap_caps_malloc(sizeof(int32_t) * (s_n ? s_n : 1), MALLOC_CAP_SPIRAM));
    if (map) {
      for (int i = 0; i < s_n; ++i) map[i] = findIn(s_stage, s_stageN, s_table[i].path, s_table[i].hash);
      if (s_hook) s_hook(map, s_n);
      heap_caps_free(map);
    } else if (s_hook) {
      int32_t none = -1;
      s_hook(&none, 0); // no map: the queue starts over
    }
    heap_caps_free(s_table);
    s_table = s_stage;
    s_n = s_stageN;
    s_stage = nullptr;
    applyFavs(s_table, s_n);
    ++s_gen;
    s_scan.store(kIdle);
  }
  if (s_dirty && millis() - s_dirtyAt > kSaveDelayMs) save();
}

int count() { return s_n; }

const Track *track(int id) { return id >= 0 && id < s_n ? &s_table[id] : nullptr; }

int find(const char *path) { return s_table ? findIn(s_table, s_n, path, hashPath(path)) : -1; }

int ensure(const char *path) {
  int id = find(path);
  if (id >= 0 || !s_table || s_n >= kMaxTracks || !AudioService::isPlayable(path)) return id;
  int64_t size = Storage::fileSize(path);
  if (size < 0) return -1;
  Track &t = s_table[s_n];
  if (!probeFile(path, (uint32_t)size, t) || !t.valid) return -1;
  t.extra = true;
  applyFavs(&t, 1);
  ++s_gen;
  return s_n++;
}

const char *artistOf(const Track &t) { return t.artist[0] ? t.artist : "Unknown artist"; }
const char *albumOf(const Track &t) { return t.album[0] ? t.album : "Unknown album"; }

void folderOf(const Track &t, char *out, size_t cap) {
  int l = parentLen(t);
  Path dir;
  strlcpy(dir, t.path, (size_t)l + 1 < sizeof(dir) ? (size_t)l + 1 : sizeof(dir));
  const char *base = Storage::baseName(dir);
  bool sd = !strncmp(t.path, SD_ROOT "/", strlen(SD_ROOT) + 1);
  if (!strcmp(dir, SD_ROOT) ||
      (!strcmp(base, "music") && (l == (int)strlen(SD_ROOT "/music") || l == (int)strlen(FS_ROOT "/music"))))
    strlcpy(out, sd ? "SD card" : "Internal storage", cap);
  else
    strlcpy(out, base, cap);
}

void fmtDuration(uint32_t ms, char *out, size_t cap) {
  uint32_t s = ms / 1000;
  if (s >= 3600)
    snprintf(out, cap, "%lu:%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
  else
    snprintf(out, cap, "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
}

void setFav(int id, bool on) {
  if (id < 0 || id >= s_n || s_table[id].fav == on) return;
  Track &t = s_table[id];
  t.fav = on;
  if (on) {
    addFavPath(t.path);
  } else {
    for (int k = 0; k < s_nFav; ++k) {
      if (s_favHash[k] != t.hash || strcmp(s_favs[k], t.path)) continue;
      memmove(s_favs[k], s_favs[k + 1], sizeof(Path) * (size_t)(s_nFav - k - 1));
      memmove(&s_favHash[k], &s_favHash[k + 1], sizeof(uint32_t) * (size_t)(s_nFav - k - 1));
      --s_nFav;
      break;
    }
  }
  touch();
}

int favorites(uint16_t *out, int max) {
  int n = 0;
  for (int i = 0; i < s_n && n < max; ++i)
    if (s_table[i].fav) out[n++] = (uint16_t)i;
  return n;
}

void noteRecent(int id) {
  if (id < 0 || id >= s_n || !s_recent) return;
  const char *p = s_table[id].path;
  int at = -1;
  for (int i = 0; i < s_nRecent && at < 0; ++i)
    if (!strcmp(s_recent[i], p)) at = i;
  if (at == 0) return;
  if (at < 0) at = s_nRecent < kMaxRecent ? s_nRecent++ : kMaxRecent - 1;
  memmove(s_recent[1], s_recent[0], sizeof(Path) * (size_t)at);
  strlcpy(s_recent[0], p, sizeof(Path));
  touch();
}

int recent(uint16_t *out, int max) {
  int n = 0;
  for (int i = 0; i < s_nRecent && n < max; ++i) {
    int id = find(s_recent[i]);
    if (id >= 0) out[n++] = (uint16_t)id;
  }
  return n;
}

int playlistCount() { return s_nPl; }
const char *playlistName(int i) { return i >= 0 && i < s_nPl ? s_pl[i].name : ""; }
int playlistSize(int i) { return i >= 0 && i < s_nPl ? s_pl[i].n : 0; }

int playlistCreate(const char *name) {
  if (s_nPl >= kMaxPlaylists || !name || !name[0]) return -1;
  Playlist &p = s_pl[s_nPl];
  memset(&p, 0, sizeof(p));
  strlcpy(p.name, name, sizeof(p.name));
  touch();
  return s_nPl++;
}

bool playlistRename(int i, const char *name) {
  if (i < 0 || i >= s_nPl || !name || !name[0]) return false;
  strlcpy(s_pl[i].name, name, sizeof(s_pl[i].name));
  touch();
  return true;
}

bool playlistDelete(int i) {
  if (i < 0 || i >= s_nPl) return false;
  plFree(s_pl[i]);
  memmove(&s_pl[i], &s_pl[i + 1], sizeof(Playlist) * (size_t)(s_nPl - i - 1));
  memset(&s_pl[--s_nPl], 0, sizeof(Playlist));
  touch();
  return true;
}

bool playlistAdd(int i, int id) {
  if (i < 0 || i >= s_nPl || id < 0 || id >= s_n) return false;
  Playlist &p = s_pl[i];
  if (!plGrow(p)) return false;
  strlcpy(p.paths[p.n++], s_table[id].path, sizeof(Path));
  touch();
  return true;
}

bool playlistRemoveAt(int i, int k) {
  if (i < 0 || i >= s_nPl) return false;
  Playlist &p = s_pl[i];
  for (int e = 0, seen = 0; e < p.n; ++e) {
    if (find(p.paths[e]) < 0) continue;
    if (seen++ != k) continue;
    memmove(p.paths[e], p.paths[e + 1], sizeof(Path) * (size_t)(p.n - e - 1));
    --p.n;
    touch();
    return true;
  }
  return false;
}

int playlistTracks(int i, uint16_t *out, int max) {
  if (i < 0 || i >= s_nPl) return 0;
  int n = 0;
  for (int e = 0; e < s_pl[i].n && n < max; ++e) {
    int id = find(s_pl[i].paths[e]);
    if (id >= 0) out[n++] = (uint16_t)id;
  }
  return n;
}

bool sameGroup(Group g, const Track &a, const Track &b) { return cmpGroup(g, a, b) == 0; }

int groups(Group g, uint16_t *firstIds, uint16_t *counts, int max) {
  if (s_n == 0) return 0;
  uint16_t *ids = static_cast<uint16_t *>(heap_caps_malloc(sizeof(uint16_t) * s_n, MALLOC_CAP_SPIRAM));
  if (!ids) return 0;
  for (int i = 0; i < s_n; ++i) ids[i] = (uint16_t)i;
  s_cmpG = g;
  qsort(ids, (size_t)s_n, sizeof(uint16_t), cmpIds);
  int n = 0;
  for (int i = 0; i < s_n; ++i) {
    if (n > 0 && cmpGroup(g, s_table[firstIds[n - 1]], s_table[ids[i]]) == 0) {
      ++counts[n - 1];
      continue;
    }
    if (n >= max) break;
    firstIds[n] = ids[i];
    counts[n++] = 1;
  }
  heap_caps_free(ids);
  return n;
}

int members(Group g, int rep, uint16_t *out, int max) {
  if (rep < 0 || rep >= s_n) return 0;
  int n = 0;
  for (int i = 0; i < s_n && n < max; ++i)
    if (cmpGroup(g, s_table[rep], s_table[i]) == 0) out[n++] = (uint16_t)i;
  if (g == Group::Album) qsort(out, (size_t)n, sizeof(uint16_t), cmpAlbumOrder);
  return n;
}

uint8_t *readArt(int id, size_t &len) {
  len = 0;
  const Track *t = track(id);
  if (!t || !t->artOffset || !t->artLen || t->artLen > kMaxArt) return nullptr;
  uint8_t *buf = static_cast<uint8_t *>(heap_caps_malloc(t->artLen, MALLOC_CAP_SPIRAM));
  if (!buf) return nullptr;
  Storage::lock();
  FILE *f = fopen(t->path, "rb");
  Storage::unlock();
  size_t got = 0;
  if (f) {
    // in 16 KB pieces so music playing from the same card never waits long for the FS lock
    while (got < t->artLen) {
      size_t want = t->artLen - got > 16384 ? 16384 : t->artLen - got;
      size_t r = readAt(f, t->artOffset + (uint32_t)got, buf + got, want);
      got += r;
      if (r != want) break;
    }
    Storage::lock();
    fclose(f);
    Storage::unlock();
  }
  if (got != t->artLen) {
    heap_caps_free(buf);
    return nullptr;
  }
  len = got;
  return buf;
}

} // namespace MusicLib
