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
#include <time.h>

#include "AudioService.h"
#include "Storage.h"
#include "os_logic/adts.h"
#include "os_logic/mp3meta.h"
#include "os_logic/mp4meta.h"
#include "os_logic/musicscan.h"

namespace MusicLib {
namespace {

constexpr const char *kListsPath = FS_ROOT "/music_lists.json";
// The whole SD card and the whole internal storage
constexpr const char *kRoots[2] = {SD_ROOT, FS_ROOT};
constexpr int kMaxDepth = 16;
constexpr int kMaxArtNames = 32;  // distinct folder-image names ("cover.jpg", "Folder.png", ...)
constexpr int kArtNameLen = 16;   // longest is "folder.jpeg"
constexpr int kMaxAdded = 4096;   // "added" times kept in the lists file
constexpr time_t kClockValid = 1577836800; // 2020-01-01: the clock has been set
constexpr int kMaxFavs = kMaxTracks;
constexpr uint32_t kSaveDelayMs = 1500;
constexpr size_t kMaxArt = 2 * 1024 * 1024;
using Path = char[256];

enum : uint8_t { kIdle, kRunning, kDone };

using ArtName = char[kArtNameLen];

struct Added {
  uint32_t hash; // of the path
  uint32_t at;   // epoch seconds
};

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
uint32_t s_gen = 1;
constexpr int kMaxHooks = 4;
RemapFn s_hooks[kMaxHooks] = {};
int s_skipped = 0;          // last finished scan
int s_stageSkipped = 0;     // written by the scan task
bool s_stageHadSd = false;  // the scan saw the SD card
ArtName s_art[kMaxArtNames] = {};
int s_nArt = 0;
ArtName s_stageArt[kMaxArtNames] = {};
int s_stageNArt = 0;
// First-seen times by path hash, sorted by hash. Read by the scan task, changed only while no scan runs.
Added *s_added = nullptr;
int s_nAdded = 0;
bool s_addedSeeded = false; // the lists file had "added": new files get "now", else their file time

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

void takeId3(const oslogic::Id3Info &id, Track &t) {
  strlcpy(t.title, id.title, sizeof(t.title));
  strlcpy(t.artist, id.artist, sizeof(t.artist));
  strlcpy(t.album, id.album, sizeof(t.album));
  t.trackNo = id.track;
  t.year = id.year;
  t.artOffset = id.artOffset;
  t.artLen = id.artLen;
  t.artPng = id.artPng;
}

// MP3, M4A and AAC: tags and stream details from the open file.
void probeCompressed(FILE *f, oslogic::MusicExt codec, uint32_t size, Track &t) {
  if (codec == oslogic::MusicExt::M4a) {
    oslogic::Mp4Info mi;
    if (!oslogic::probeMp4(readAt, f, size, mi)) return;
    strlcpy(t.title, mi.title, sizeof(t.title));
    strlcpy(t.artist, mi.artist, sizeof(t.artist));
    strlcpy(t.album, mi.album, sizeof(t.album));
    t.trackNo = mi.track;
    t.year = mi.year;
    t.artOffset = mi.artOffset;
    t.artLen = mi.artLen;
    t.artPng = mi.artPng;
    t.valid = mi.aac;
    t.durMs = mi.durationMs;
    t.rate = mi.rate;
    t.bitrate = mi.avgBitrate;
    t.channels = mi.channels;
    return;
  }
  oslogic::Id3Info id;
  memset(&id, 0, sizeof(id));
  if (oslogic::readId3(readAt, f, size, id)) takeId3(id, t);
  if (codec == oslogic::MusicExt::Aac) {
    uint32_t ms = 0, br = 0;
    oslogic::AdtsHeader h;
    if (oslogic::probeAdts(readAt, f, size, ms, br, h)) {
      t.valid = true;
      t.durMs = ms;
      t.rate = h.rate;
      t.bitrate = br;
      t.channels = h.channels;
    }
    return;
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
}

// Fills t for a playable file (any task). False when the file can't be read.
bool probeFile(const char *path, uint32_t size, Track &t) {
  memset(&t, 0, sizeof(t));
  strlcpy(t.path, path, sizeof(t.path));
  t.hash = hashPath(t.path);
  t.size = size;
  t.folderArt = kNoFolderArt;
  oslogic::MusicExt codec = oslogic::musicExt(Storage::baseName(path));
  t.codec = (uint8_t)codec;
  t.mp3 = codec == oslogic::MusicExt::Mp3;
  if (codec == oslogic::MusicExt::None) return false;
  if (codec != oslogic::MusicExt::Wav) {
    Storage::lock();
    FILE *f = fopen(path, "rb");
    Storage::unlock();
    if (!f) return false;
    probeCompressed(f, codec, size, t);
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

int cmpTitle(const void *a, const void *b) {
  const Track *x = static_cast<const Track *>(a), *y = static_cast<const Track *>(b);
  int r = strcasecmp(x->title, y->title);
  return r ? r : strcmp(x->path, y->path);
}

uint32_t nowEpoch() {
  time_t n = time(nullptr);
  return n >= kClockValid ? (uint32_t)n : 0;
}

const Added *findAdded(uint32_t h) {
  int lo = 0, hi = s_nAdded - 1;
  while (lo <= hi) {
    int mid = (lo + hi) / 2;
    if (s_added[mid].hash == h) return &s_added[mid];
    if (s_added[mid].hash < h) lo = mid + 1;
    else hi = mid - 1;
  }
  return nullptr;
}

// When the library first saw a file: the stored time, else (first scan after the update) the
// file's own time, else now.
uint32_t addedTime(uint32_t hash, uint32_t fileTime) {
  const Added *a = findAdded(hash);
  if (a) return a->at;
  uint32_t now = nowEpoch();
  if (s_addedSeeded) return now ? now : fileTime;
  return fileTime >= (uint32_t)kClockValid ? fileTime : now;
}

int artNameIndex(ArtName *names, int &n, const char *name) {
  for (int i = 0; i < n; ++i)
    if (!strcmp(names[i], name)) return i;
  if (n >= kMaxArtNames || strlen(name) >= sizeof(ArtName)) return -1;
  strlcpy(names[n], name, sizeof(ArtName));
  return n++;
}

// Reads a folder as a stream (no entry limit), probes its tracks, and walks
// the subfolders after closing it, so only one folder is open at a time.
void walk(const char *dir, int depth) {
  if (depth > kMaxDepth) return;
  Storage::lock();
  DIR *d = opendir(dir);
  Storage::unlock();
  if (!d) return;
  char *subs = nullptr; // subfolder names, NUL-separated
  size_t subsLen = 0, subsCap = 0;
  const size_t dl = strlen(dir);
  Path p;
  const int firstHere = s_stageN;
  int artRank = 0;
  ArtName artName = {};
  for (;;) {
    bool fits = false, isDir = false;
    Storage::lock();
    struct dirent *e = readdir(d);
    if (e) {
      isDir = e->d_type == DT_DIR;
      fits = dl + 1 + strlen(e->d_name) < sizeof(p); // never cut a path: it would open nothing
      if (fits) Storage::joinPath(p, sizeof(p), dir, e->d_name);
    }
    Storage::unlock();
    if (!e) break;
    if (!fits) continue;
    const char *name = Storage::baseName(p);
    if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
    if (isDir) {
      if (depth >= kMaxDepth || oslogic::skipScanDir(name)) continue;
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
    } else if (oslogic::musicExt(name) != oslogic::MusicExt::None) {
      s_examined.fetch_add(1);
      if (s_stageN >= kMaxTracks) {
        ++s_stageSkipped;
        continue;
      }
      struct stat st;
      Storage::lock();
      bool ok = stat(p, &st) == 0;
      Storage::unlock();
      Track &t = s_stage[s_stageN];
      if (ok && probeFile(p, (uint32_t)st.st_size, t)) {
        t.added = addedTime(t.hash, st.st_mtime > 0 ? (uint32_t)st.st_mtime : 0);
        ++s_stageN;
      }
    } else {
      int r = oslogic::folderArtRank(name);
      if (r && (!artRank || r < artRank) && strlen(name) < sizeof(artName)) {
        artRank = r;
        strlcpy(artName, name, sizeof(artName));
      }
    }
  }
  Storage::lock();
  closedir(d);
  Storage::unlock();
  if (artRank && s_stageN > firstHere) { // one folder-image check per folder
    int a = artNameIndex(s_stageArt, s_stageNArt, artName);
    if (a >= 0)
      for (int i = firstHere; i < s_stageN; ++i) s_stage[i].folderArt = (uint16_t)a;
  }
  for (size_t off = 0; off < subsLen; off += strlen(subs + off) + 1) {
    Storage::joinPath(p, sizeof(p), dir, subs + off);
    walk(p, depth + 1);
  }
  heap_caps_free(subs);
}

void scanTask(void *) {
  s_stageHadSd = Storage::sdMounted();
  for (int r = 0; r < 2; ++r) {
    if (r == 0 && !s_stageHadSd) continue;
    walk(kRoots[r], 0);
  }
  qsort(s_stage, (size_t)s_stageN, sizeof(Track), cmpTitle);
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

int cmpAdded(const void *a, const void *b) {
  uint32_t x = static_cast<const Added *>(a)->hash, y = static_cast<const Added *>(b)->hash;
  return x < y ? -1 : x > y;
}

// Sorts by hash and keeps one entry per hash.
void sortAdded(Added *a, int &n) {
  qsort(a, (size_t)n, sizeof(Added), cmpAdded);
  int k = 0;
  for (int i = 0; i < n; ++i)
    if (!k || a[k - 1].hash != a[i].hash) a[k++] = a[i];
  n = k;
}

void load() {
  JsonDocument doc(Json::psram());
  if (!Storage::loadJson(kListsPath, doc)) return;
  JsonObject added = doc["added"].as<JsonObject>();
  s_addedSeeded = !added.isNull();
  for (JsonPair kv : added) {
    if (s_nAdded >= kMaxAdded || !kv.value().is<uint32_t>()) continue;
    s_added[s_nAdded].hash = (uint32_t)strtoul(kv.key().c_str(), nullptr, 16);
    s_added[s_nAdded++].at = kv.value().as<uint32_t>();
  }
  sortAdded(s_added, s_nAdded);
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
  JsonObject added = doc["added"].to<JsonObject>();
  char key[9];
  for (int i = 0; i < s_nAdded; ++i) {
    snprintf(key, sizeof(key), "%08lx", (unsigned long)s_added[i].hash);
    added[key] = s_added[i].at;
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

// After a scan: the table's first-seen times become the stored map (paths no longer found are
// dropped, unless the SD card was out during the scan).
void rebuildAdded(bool hadSd) {
  Added *next = static_cast<Added *>(psram(sizeof(Added) * kMaxAdded));
  if (!next) return;
  int n = 0;
  uint32_t now = nowEpoch();
  for (int i = 0; i < s_n && n < kMaxAdded; ++i) {
    Track &t = s_table[i];
    if (!t.added) t.added = now;
    if (t.added) next[n++] = {t.hash, t.added};
  }
  if (!hadSd)
    for (int i = 0; i < s_nAdded && n < kMaxAdded; ++i) next[n++] = s_added[i];
  sortAdded(next, n);
  heap_caps_free(s_added);
  s_added = next;
  s_nAdded = n;
  s_addedSeeded = true;
  touch();
}

int cmpNewest(const void *x, const void *y) {
  uint16_t a = *static_cast<const uint16_t *>(x), b = *static_cast<const uint16_t *>(y);
  uint32_t ta = s_table[a].added, tb = s_table[b].added;
  if (ta != tb) return ta > tb ? -1 : 1;
  return (int)a - (int)b;
}

// Parent folder of a path into out ("" when none).
void parentDir(const char *path, char *out, size_t cap) {
  const char *s = strrchr(path, '/');
  size_t n = s ? (size_t)(s - path) : 0;
  if (n >= cap) n = cap - 1;
  memcpy(out, path, n);
  out[n] = 0;
}

// Best folder image for a file added from outside a scan (one folder listing).
uint16_t folderArtFor(const char *path) {
  Path dir;
  parentDir(path, dir, sizeof(dir));
  Storage::lock();
  DIR *d = opendir(dir);
  Storage::unlock();
  if (!d) return kNoFolderArt;
  int best = 0;
  ArtName name = {};
  for (;;) {
    Storage::lock();
    struct dirent *e = readdir(d);
    int r = e && e->d_type != DT_DIR ? oslogic::folderArtRank(e->d_name) : 0;
    if (r && (!best || r < best) && strlen(e->d_name) < sizeof(name)) {
      best = r;
      strlcpy(name, e->d_name, sizeof(name));
    }
    Storage::unlock();
    if (!e) break;
  }
  Storage::lock();
  closedir(d);
  Storage::unlock();
  int a = best ? artNameIndex(s_art, s_nArt, name) : -1;
  return a >= 0 ? (uint16_t)a : kNoFolderArt;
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
  s_added = static_cast<Added *>(psram(sizeof(Added) * kMaxAdded));
  if (!s_table || !s_favs || !s_favHash || !s_recent || !s_added) {
    heap_caps_free(s_table);
    heap_caps_free(s_favs);
    heap_caps_free(s_favHash);
    heap_caps_free(s_recent);
    heap_caps_free(s_added);
    s_table = nullptr;
    s_favs = nullptr;
    s_favHash = nullptr;
    s_recent = nullptr;
    s_added = nullptr;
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
  s_stageSkipped = 0;
  s_stageNArt = 0;
  s_examined.store(0);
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
int skippedOverLimit() { return s_skipped; }
uint32_t generation() { return s_gen; }
void addRemapHook(RemapFn fn) {
  for (RemapFn &h : s_hooks) {
    if (h == fn) return;
    if (!h) {
      h = fn;
      return;
    }
  }
}

void poll() {
  if (s_scan.load() == kDone) {
    // files opened from elsewhere stay in the library
    for (int i = 0; i < s_n && s_stageN < kMaxTracks; ++i) {
      if (!s_table[i].extra || findIn(s_stage, s_stageN, s_table[i].path, s_table[i].hash) >= 0) continue;
      Track &t = s_stage[s_stageN++];
      t = s_table[i];
      if (t.folderArt != kNoFolderArt) { // its index is into the old name table
        int a = t.folderArt < s_nArt ? artNameIndex(s_stageArt, s_stageNArt, s_art[t.folderArt]) : -1;
        t.folderArt = a >= 0 ? (uint16_t)a : kNoFolderArt;
      }
    }
    int32_t *map = static_cast<int32_t *>(heap_caps_malloc(sizeof(int32_t) * (s_n ? s_n : 1), MALLOC_CAP_SPIRAM));
    if (map) {
      for (int i = 0; i < s_n; ++i) map[i] = findIn(s_stage, s_stageN, s_table[i].path, s_table[i].hash);
      for (RemapFn h : s_hooks)
        if (h) h(map, s_n, s_stageN);
      heap_caps_free(map);
    } else {
      int32_t none = -1;
      for (RemapFn h : s_hooks)
        if (h) h(&none, 0, s_stageN); // no map: the queue starts over
    }
    heap_caps_free(s_table);
    s_table = s_stage;
    s_n = s_stageN;
    s_stage = nullptr;
    memcpy(s_art, s_stageArt, sizeof(s_art));
    s_nArt = s_stageNArt;
    s_skipped = s_stageSkipped;
    applyFavs(s_table, s_n);
    rebuildAdded(s_stageHadSd);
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
  if (id >= 0 || !s_table || s_n >= kMaxTracks || oslogic::musicExt(Storage::baseName(path)) == oslogic::MusicExt::None)
    return id;
  int64_t size = Storage::fileSize(path);
  if (size < 0) return -1;
  Track &t = s_table[s_n];
  if (!probeFile(path, (uint32_t)size, t) || !t.valid) return -1;
  t.extra = true;
  t.folderArt = folderArtFor(path);
  const Added *a = findAdded(t.hash);
  t.added = a ? a->at : nowEpoch(); // stored with the next scan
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
  if (!strcmp(dir, SD_ROOT) || !strcmp(dir, FS_ROOT) ||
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

int recentlyAdded(uint16_t *out, int max) {
  if (!s_n || max <= 0) return 0;
  uint16_t *ids = static_cast<uint16_t *>(heap_caps_malloc(sizeof(uint16_t) * s_n, MALLOC_CAP_SPIRAM));
  if (!ids) return 0;
  for (int i = 0; i < s_n; ++i) ids[i] = (uint16_t)i;
  qsort(ids, (size_t)s_n, sizeof(uint16_t), cmpNewest);
  int n = 0;
  for (int i = 0; i < s_n && n < max; ++i)
    if (s_table[ids[i]].added) out[n++] = ids[i];
  heap_caps_free(ids);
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

bool artSource(int id, char *path, size_t cap, uint32_t &off, uint32_t &len, bool &png) {
  const Track *t = track(id);
  if (!t || !path || !cap) return false;
  if (t->artOffset && t->artLen) {
    strlcpy(path, t->path, cap);
    off = t->artOffset;
    len = t->artLen;
    png = t->artPng;
    return true;
  }
  if (t->folderArt == kNoFolderArt || t->folderArt >= s_nArt) return false;
  Path dir;
  parentDir(t->path, dir, sizeof(dir));
  if (strlen(dir) + 1 + strlen(s_art[t->folderArt]) >= cap) return false;
  Storage::joinPath(path, cap, dir, s_art[t->folderArt]);
  int64_t size = Storage::fileSize(path);
  if (size <= 0 || size > (int64_t)UINT32_MAX) return false;
  off = 0;
  len = (uint32_t)size;
  png = Storage::hasExt(path, "png");
  return true;
}

uint8_t *readArt(int id, size_t &len) {
  len = 0;
  Path path;
  uint32_t off = 0, n = 0;
  bool png = false;
  if (!artSource(id, path, sizeof(path), off, n, png) || !n || n > kMaxArt) return nullptr;
  uint8_t *buf = static_cast<uint8_t *>(heap_caps_malloc(n, MALLOC_CAP_SPIRAM));
  if (!buf) return nullptr;
  Storage::lock();
  FILE *f = fopen(path, "rb");
  Storage::unlock();
  size_t got = 0;
  if (f) {
    // in 16 KB pieces so music playing from the same card never waits long for the FS lock
    while (got < n) {
      size_t want = n - got > 16384 ? 16384 : n - got;
      size_t r = readAt(f, off + (uint32_t)got, buf + got, want);
      got += r;
      if (r != want) break;
    }
    Storage::lock();
    fclose(f);
    Storage::unlock();
  }
  if (got != n) {
    heap_caps_free(buf);
    return nullptr;
  }
  len = got;
  return buf;
}

void updateTags(int id, const char *title, const char *artist, const char *album, uint16_t year, uint16_t trackNo) {
  if (id < 0 || id >= s_n) return;
  Track &t = s_table[id];
  if (title && title[0]) {
    strlcpy(t.title, title, sizeof(t.title));
  } else {
    strlcpy(t.title, Storage::baseName(t.path), sizeof(t.title));
    char *dot = strrchr(t.title, '.');
    if (dot && dot != t.title) *dot = 0;
  }
  strlcpy(t.artist, artist ? artist : "", sizeof(t.artist));
  strlcpy(t.album, album ? album : "", sizeof(t.album));
  t.year = year;
  t.trackNo = trackNo;
  ++s_gen;
}

void updateFile(int id, uint32_t size, uint32_t artOffset, uint32_t artLen, bool artPng) {
  if (id < 0 || id >= s_n) return;
  Track &t = s_table[id];
  t.size = size;
  t.artOffset = artOffset;
  t.artLen = artOffset ? artLen : 0;
  t.artPng = artPng;
  ++s_gen;
}

} // namespace MusicLib
