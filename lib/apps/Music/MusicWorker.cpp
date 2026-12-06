#include "MusicWorker.h"

#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "Browser/WebImage.h"
#include "EventBus.h"
#include "MusicLibrary.h"
#include "MusicStyle.h"
#include "Storage.h"
#include "Theme.h"
#include "os_logic/lrc.h"
#include "os_logic/thumbcache.h"

namespace {

constexpr int kSizes = 4;
constexpr int kCap[kSizes] = {96, 3, 24, 8}; // Row, Media, Grid, Cover thumbnails kept in RAM (never more)
constexpr int kMaxEntries = 96 + 3 + 24 + 8;
constexpr int kNoRoom = 16;                   // thumbnails refused for lack of room, not asked for again until one is unpinned
constexpr size_t kPiece = 16 * 1024;          // file I/O per FS lock: music on the same card never waits long
constexpr int kQueue = 16;
constexpr int kDone = 8;
constexpr int kFailed = 64;
constexpr size_t kMaxSource = 3 * 1024 * 1024;
constexpr size_t kMaxLyrics = 64 * 1024;
constexpr uint32_t kThumbMagic = 0x3154484Du; // "MHT1"

int sizeIndex(uint8_t px) {
  switch (px) {
  case (uint8_t)ArtSize::Row: return 0;
  case (uint8_t)ArtSize::Media: return 1;
  case (uint8_t)ArtSize::Grid: return 2;
  default: return 3;
  }
}

struct Entry {
  uint32_t key;
  lv_color_t *px;
  oslogic::ThumbSlot s; // live, size, refs (cover widgets showing it), last use
  lv_img_dsc_t dsc;
};

struct Request {
  uint32_t key;
  uint32_t off;
  uint32_t len;
  uint32_t bg; // lv_color_to32 of the tile colour (behind transparent PNG pixels)
  int trackId;
  uint8_t size;
  char path[256];
};

struct Done {
  uint32_t key;
  int trackId;
  uint8_t size;
  lv_color_t *px; // nullptr = failed
};

struct LyricsReq {
  int trackId;
  bool pending;
  char path[256];
};

// UI task only
Entry *s_entries = nullptr;
uint32_t s_clock = 0;
uint32_t s_failed[kFailed] = {0};
int s_failedPos = 0;
uint32_t s_noRoom[kNoRoom] = {0};
int s_noRoomPos = 0;
oslogic::ThumbSlot *s_slots = nullptr; // scratch copy of the entries' slots for pickThumbSlot

// shared, under s_mx
SemaphoreHandle_t s_mx = nullptr;
TaskHandle_t s_task = nullptr;
Request *s_queue = nullptr; // [0] oldest .. [s_qCount - 1] newest
int s_qCount = 0;
uint32_t s_busyKey = 0;
uint8_t s_busySize = 0;
Done s_done[kDone];
int s_doneCount = 0;
LyricsReq *s_lyrReq = nullptr;
char *s_lyrText = nullptr;
int s_lyrKind = -1;
int s_lyrTrack = -1;

// task only
bool s_diskOk = true;
bool s_diskDir = false;

struct Lock {
  Lock() { xSemaphoreTake(s_mx, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(s_mx); }
  Lock(const Lock &) = delete;
  Lock &operator=(const Lock &) = delete;
};

uint32_t keyOf(const char *path, uint32_t off, uint32_t len) {
  uint32_t h = 2166136261u;
  for (const char *p = path; *p; ++p) h = (h ^ (uint8_t)*p) * 16777619u;
  for (int i = 0; i < 4; ++i) h = (h ^ ((off >> (8 * i)) & 0xFF)) * 16777619u;
  for (int i = 0; i < 4; ++i) h = (h ^ ((len >> (8 * i)) & 0xFF)) * 16777619u;
  return h ? h : 1;
}

// ------------------------------------------------------------ task side

FILE *openLocked(const char *path, const char *mode) {
  FsLock l;
  return fopen(path, mode);
}

int closeLocked(FILE *f) {
  FsLock l;
  return fclose(f);
}

// n bytes from off, one FS lock per piece.
bool readPieces(FILE *f, uint32_t off, void *dst, size_t n) {
  {
    FsLock l;
    if (fseek(f, (long)off, SEEK_SET) != 0) return false;
  }
  uint8_t *p = static_cast<uint8_t *>(dst);
  for (size_t got = 0; got < n;) {
    size_t want = n - got > kPiece ? kPiece : n - got;
    FsLock l;
    if (fread(p + got, 1, want, f) != want) return false;
    got += want;
  }
  return true;
}

bool writePieces(FILE *f, const void *src, size_t n) {
  const uint8_t *p = static_cast<const uint8_t *>(src);
  for (size_t put = 0; put < n;) {
    size_t want = n - put > kPiece ? kPiece : n - put;
    FsLock l;
    if (fwrite(p + put, 1, want, f) != want) return false;
    put += want;
  }
  return true;
}

lv_color_t *cropScale(const lv_color_t *src, int w, int h, int t) {
  lv_color_t *out = static_cast<lv_color_t *>(heap_caps_malloc((size_t)t * t * sizeof(lv_color_t), MALLOC_CAP_SPIRAM));
  if (!out) return nullptr;
  int s = w < h ? w : h;
  int x0 = (w - s) / 2, y0 = (h - s) / 2;
  for (int oy = 0; oy < t; ++oy) {
    int sy0 = y0 + oy * s / t, sy1 = y0 + (oy + 1) * s / t;
    if (sy1 <= sy0) sy1 = sy0 + 1;
    for (int ox = 0; ox < t; ++ox) {
      int sx0 = x0 + ox * s / t, sx1 = x0 + (ox + 1) * s / t;
      if (sx1 <= sx0) sx1 = sx0 + 1;
      uint32_t r = 0, g = 0, b = 0, n = 0;
      for (int y = sy0; y < sy1; ++y)
        for (int x = sx0; x < sx1; ++x) {
          uint32_t c = lv_color_to32(src[y * w + x]);
          r += (c >> 16) & 0xFF;
          g += (c >> 8) & 0xFF;
          b += c & 0xFF;
          ++n;
        }
      out[oy * t + ox] = lv_color_make((uint8_t)(r / n), (uint8_t)(g / n), (uint8_t)(b / n));
    }
  }
  return out;
}

bool thumbPath(const Request &r, char *out, size_t cap) {
  if (!s_diskOk || !Storage::sdMounted()) return false;
  snprintf(out, cap, SD_ROOT "/music/.thumbs/%08lx-%u.bin", (unsigned long)r.key, (unsigned)r.size);
  return true;
}

lv_color_t *readThumb(const Request &r) {
  char path[64];
  if (!thumbPath(r, path, sizeof(path))) return nullptr;
  size_t n = (size_t)r.size * r.size * sizeof(lv_color_t);
  lv_color_t *px = static_cast<lv_color_t *>(heap_caps_malloc(n, MALLOC_CAP_SPIRAM));
  if (!px) return nullptr;
  bool ok = false;
  FILE *f = openLocked(path, "rb");
  if (f) {
    uint32_t hdr[2] = {0, 0};
    ok = readPieces(f, 0, hdr, sizeof(hdr)) && hdr[0] == kThumbMagic && hdr[1] == ((uint32_t)r.size << 16 | r.size) &&
         readPieces(f, sizeof(hdr), px, n);
    closeLocked(f);
  }
  if (!ok) {
    heap_caps_free(px);
    return nullptr;
  }
  return px;
}

void writeThumb(const Request &r, const lv_color_t *px) {
  char path[64];
  if (!thumbPath(r, path, sizeof(path))) return;
  if (!s_diskDir) {
    s_diskDir = true;
    FsLock l;
    Storage::mkdirs(SD_ROOT "/music/.thumbs");
  }
  FILE *f = openLocked(path, "wb");
  if (!f) {
    s_diskOk = false; // any disk error: no disk cache for this session
    return;
  }
  size_t n = (size_t)r.size * r.size * sizeof(lv_color_t);
  uint32_t hdr[2] = {kThumbMagic, (uint32_t)r.size << 16 | r.size};
  bool ok = writePieces(f, hdr, sizeof(hdr)) && writePieces(f, px, n);
  if (closeLocked(f) != 0) ok = false;
  if (!ok) {
    FsLock l;
    ::remove(path); // a short file would only be rejected later; drop it now
    s_diskOk = false;
  }
}

lv_color_t *decode(const Request &r) {
  if (r.len == 0 || r.len > kMaxSource) return nullptr;
  uint8_t *data = static_cast<uint8_t *>(heap_caps_malloc(r.len, MALLOC_CAP_SPIRAM));
  if (!data) return nullptr;
  bool ok = false;
  FILE *f = openLocked(r.path, "rb");
  if (f) {
    ok = readPieces(f, r.off, data, r.len); // embedded art can be megabytes
    closeLocked(f);
  }
  if (!ok) {
    heap_caps_free(data);
    return nullptr;
  }
  // decode to fit 2x the target (never enlarged), then crop to a square and scale
  WebImage::Job *j = WebImage::start(data, r.len, r.size * 2, r.size * 2, lv_color_hex(r.bg), nullptr);
  if (!j) return nullptr;
  while (WebImage::state(j) == WebImage::State::Running) vTaskDelay(pdMS_TO_TICKS(10));
  lv_color_t *out = nullptr;
  if (WebImage::state(j) == WebImage::State::Done) {
    int w = 0, h = 0;
    lv_color_t *src = WebImage::takePixels(j, w, h);
    if (src && w > 0 && h > 0) out = cropScale(src, w, h, r.size);
    heap_caps_free(src);
  }
  WebImage::release(j);
  return out;
}

bool readSmall(const char *path, char *&text, size_t &len) {
  FILE *f = openLocked(path, "rb");
  if (!f) return false;
  text = static_cast<char *>(heap_caps_malloc(kMaxLyrics + 1, MALLOC_CAP_SPIRAM));
  len = 0;
  while (text && len < kMaxLyrics) {
    size_t want = kMaxLyrics - len > kPiece ? kPiece : kMaxLyrics - len;
    FsLock l;
    size_t got = fread(text + len, 1, want, f);
    len += got;
    if (got != want) break;
  }
  closeLocked(f);
  if (!text) return false;
  text[len] = 0;
  return true;
}

void doLyrics(const LyricsReq &q) {
  char base[256], cand[300];
  strlcpy(base, q.path, sizeof(base));
  char *dot = strrchr(base, '.');
  char *slash = strrchr(base, '/');
  if (dot && (!slash || dot > slash)) *dot = 0;
  const char *name = strrchr(base, '/') ? strrchr(base, '/') + 1 : base;
  const char *root = strncmp(q.path, SD_ROOT "/", strlen(SD_ROOT "/")) == 0 ? SD_ROOT : FS_ROOT;
  char *text = nullptr;
  size_t len = 0;
  snprintf(cand, sizeof(cand), "%s.lrc", base);
  bool found = readSmall(cand, text, len);
  if (!found) {
    snprintf(cand, sizeof(cand), "%s/music/lyrics/%s.lrc", root, name);
    found = readSmall(cand, text, len);
  }
  if (!found) {
    snprintf(cand, sizeof(cand), "%s.txt", base);
    found = readSmall(cand, text, len);
  }
  int kind = -1;
  if (found) {
    oslogic::LrcLine probe[4];
    kind = oslogic::parseLrc(text, len, probe, 4) > 0 ? 1 : 0;
  }
  {
    Lock l;
    heap_caps_free(s_lyrText);
    s_lyrText = text;
    s_lyrKind = kind;
    s_lyrTrack = q.trackId;
  }
  EventBus::postUi(EventType::MusicLyrics, q.trackId, kind);
}

void task(void *) {
  Request *r = static_cast<Request *>(heap_caps_malloc(sizeof(Request), MALLOC_CAP_SPIRAM));
  LyricsReq *lq = static_cast<LyricsReq *>(heap_caps_malloc(sizeof(LyricsReq), MALLOC_CAP_SPIRAM));
  for (;;) {
    bool haveArt = false, haveLyr = false;
    {
      Lock l;
      if (s_lyrReq->pending && lq) {
        *lq = *s_lyrReq;
        s_lyrReq->pending = false;
        haveLyr = true;
      } else if (s_qCount > 0 && r) {
        *r = s_queue[--s_qCount];
        s_busyKey = r->key;
        s_busySize = r->size;
        haveArt = true;
      }
    }
    if (haveLyr) {
      doLyrics(*lq);
      vTaskDelay(1);
      continue;
    }
    if (!haveArt) {
      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      continue;
    }
    lv_color_t *px = readThumb(*r);
    if (!px) {
      px = decode(*r);
      if (px) writeThumb(*r, px);
    }
    bool posted = false;
    {
      Lock l;
      s_busyKey = 0;
      if (s_doneCount < kDone) {
        s_done[s_doneCount++] = {r->key, r->trackId, r->size, px};
        posted = true;
      }
    }
    if (posted) EventBus::postUi(EventType::MusicArt, r->trackId, r->size);
    else heap_caps_free(px); // nobody is collecting (the app is closed); decoded again on request
    vTaskDelay(1);
  }
}

// ------------------------------------------------------------ UI side

Entry *find(uint32_t key, uint8_t size) {
  for (int i = 0; i < kMaxEntries; ++i)
    if (s_entries[i].s.live && s_entries[i].key == key && s_entries[i].s.size == size) return &s_entries[i];
  return nullptr;
}

void freeEntry(Entry &e) {
  lv_img_cache_invalidate_src(&e.dsc);
  heap_caps_free(e.px);
  e.px = nullptr;
  e.s.live = false;
  e.s.refs = 0;
}

bool failed(uint32_t key) {
  for (uint32_t k : s_failed)
    if (k == key) return true;
  for (uint32_t k : s_noRoom)
    if (k == key) return true;
  return false;
}

// A thumbnail stopped being shown: there is room again for ones refused before.
void unpin(Entry *e) {
  if (!e) return;
  if (--e->s.refs <= 0) {
    e->s.refs = 0;
    memset(s_noRoom, 0, sizeof(s_noRoom));
  }
}

void insert(const Done &d) {
  if (!d.px) {
    s_failed[s_failedPos] = d.key;
    s_failedPos = (s_failedPos + 1) % kFailed;
    return;
  }
  if (find(d.key, d.size)) { // already there (asked twice)
    heap_caps_free(d.px);
    return;
  }
  for (int i = 0; i < kMaxEntries; ++i) s_slots[i] = s_entries[i].s;
  int at = oslogic::pickThumbSlot(s_slots, kMaxEntries, d.size, kCap[sizeIndex(d.size)]);
  if (at < 0) { // every thumbnail of this size is on screen: not again until one is unpinned
    heap_caps_free(d.px);
    s_noRoom[s_noRoomPos] = d.key;
    s_noRoomPos = (s_noRoomPos + 1) % kNoRoom;
    return;
  }
  Entry *slot = &s_entries[at];
  if (slot->s.live) freeEntry(*slot);
  slot->key = d.key;
  slot->px = d.px;
  slot->s = {true, d.size, 0, ++s_clock};
  memset(&slot->dsc, 0, sizeof(slot->dsc));
  slot->dsc.header.cf = LV_IMG_CF_TRUE_COLOR;
  slot->dsc.header.w = d.size;
  slot->dsc.header.h = d.size;
  slot->dsc.data_size = (uint32_t)d.size * d.size * sizeof(lv_color_t);
  slot->dsc.data = reinterpret_cast<const uint8_t *>(d.px);
}

void drain() {
  Done got[kDone];
  int n = 0;
  {
    Lock l;
    n = s_doneCount;
    memcpy(got, s_done, sizeof(Done) * (size_t)n);
    s_doneCount = 0;
  }
  for (int i = 0; i < n; ++i) insert(got[i]);
}

void enqueue(const Request &q) {
  {
    Lock l;
    if (s_busyKey == q.key && s_busySize == q.size) return;
    for (int i = 0; i < s_qCount; ++i)
      if (s_queue[i].key == q.key && s_queue[i].size == q.size) {
        Request keep = s_queue[i]; // move it to the newest end
        memmove(&s_queue[i], &s_queue[i + 1], sizeof(Request) * (size_t)(s_qCount - i - 1));
        s_queue[s_qCount - 1] = keep;
        return;
      }
    if (s_qCount == kQueue) { // full: drop the oldest
      memmove(&s_queue[0], &s_queue[1], sizeof(Request) * (kQueue - 1));
      --s_qCount;
    }
    s_queue[s_qCount++] = q;
  }
  xTaskNotifyGive(s_task);
}

Entry *entryOf(const lv_img_dsc_t *d) {
  return d ? reinterpret_cast<Entry *>(reinterpret_cast<uintptr_t>(d) - offsetof(Entry, dsc)) : nullptr;
}

} // namespace

namespace MusicWorker {

void begin() {
  if (s_task) return;
  s_entries = static_cast<Entry *>(heap_caps_calloc(kMaxEntries, sizeof(Entry), MALLOC_CAP_SPIRAM));
  s_queue = static_cast<Request *>(heap_caps_calloc(kQueue, sizeof(Request), MALLOC_CAP_SPIRAM));
  s_lyrReq = static_cast<LyricsReq *>(heap_caps_calloc(1, sizeof(LyricsReq), MALLOC_CAP_SPIRAM));
  s_slots = static_cast<oslogic::ThumbSlot *>(heap_caps_calloc(kMaxEntries, sizeof(oslogic::ThumbSlot), MALLOC_CAP_SPIRAM));
  s_mx = xSemaphoreCreateMutex();
  if (!s_entries || !s_queue || !s_lyrReq || !s_slots || !s_mx) return;
  // priority 1 on core 0: below the audio and network tasks
  xTaskCreatePinnedToCore(task, "musicwk", 6144, nullptr, 1, &s_task, 0);
}

const lv_img_dsc_t *art(int trackId, ArtSize s) {
  if (!s_task) return nullptr;
  drain();
  Request q;
  bool png = false;
  if (!MusicLib::artSource(trackId, q.path, sizeof(q.path), q.off, q.len, png)) return nullptr;
  q.key = keyOf(q.path, q.off, q.len);
  q.size = (uint8_t)s;
  Entry *e = find(q.key, q.size);
  if (e) {
    e->s.used = ++s_clock;
    return &e->dsc;
  }
  if (failed(q.key)) return nullptr;
  q.trackId = trackId;
  q.bg = lv_color_to32(Theme::pal().tile);
  enqueue(q);
  return nullptr;
}

void show(lv_obj_t *cover, int trackId, ArtSize s) {
  if (!cover) return;
  const lv_img_dsc_t *d = trackId >= 0 ? art(trackId, s) : nullptr;
  Entry *now = entryOf(d);
  Entry *old = static_cast<Entry *>(lv_obj_get_user_data(cover));
  if (old != now) {
    if (now) ++now->s.refs;
    unpin(old);
    lv_obj_set_user_data(cover, now);
  }
  if (!lv_obj_has_flag(cover, LV_OBJ_FLAG_USER_1)) { // unpin when the widget goes away
    lv_obj_add_flag(cover, LV_OBJ_FLAG_USER_1);
    lv_obj_add_event_cb(
        cover, [](lv_event_t *e) {
          unpin(static_cast<Entry *>(lv_obj_get_user_data(lv_event_get_target(e))));
        },
        LV_EVENT_DELETE, nullptr);
  }
  MStyle::setCover(cover, d);
}

void release(lv_obj_t *cover) {
  if (!cover || !lv_obj_get_user_data(cover)) return;
  unpin(static_cast<Entry *>(lv_obj_get_user_data(cover)));
  lv_obj_set_user_data(cover, nullptr);
  MStyle::setCover(cover, nullptr);
}

bool showing(lv_obj_t *cover) { return cover && lv_obj_get_user_data(cover); }

void keepOnly(const int *trackIds, int n, ArtSize s) {
  if (!s_task) return;
  Lock l;
  int w = 0;
  for (int i = 0; i < s_qCount; ++i) {
    bool keep = s_queue[i].size != (uint8_t)s;
    for (int k = 0; !keep && k < n; ++k) keep = s_queue[i].trackId == trackIds[k];
    if (keep) s_queue[w++] = s_queue[i];
  }
  s_qCount = w;
}

void loadLyrics(int trackId) {
  const MusicLib::Track *t = MusicLib::track(trackId);
  if (!s_task || !t) {
    EventBus::postUi(EventType::MusicLyrics, trackId, -1);
    return;
  }
  {
    Lock l;
    s_lyrReq->trackId = trackId;
    strlcpy(s_lyrReq->path, t->path, sizeof(s_lyrReq->path));
    s_lyrReq->pending = true;
  }
  xTaskNotifyGive(s_task);
}

char *takeLyrics(int trackId, int &kind) {
  kind = -1;
  if (!s_task) return nullptr;
  Lock l;
  if (s_lyrTrack != trackId) return nullptr;
  char *t = s_lyrText;
  kind = s_lyrKind;
  s_lyrText = nullptr;
  s_lyrTrack = -1;
  return t;
}

void clearMemory() {
  if (!s_task) return;
  drain();
  for (int i = 0; i < kMaxEntries; ++i)
    if (s_entries[i].s.live && s_entries[i].s.refs <= 0) freeEntry(s_entries[i]);
  Lock l;
  s_qCount = 0;
  heap_caps_free(s_lyrText);
  s_lyrText = nullptr;
  s_lyrTrack = -1;
}

} // namespace MusicWorker
