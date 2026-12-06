#include "MusicTags.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <lvgl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "EventBus.h"
#include "MusicLibrary.h"
#include "MusicPlayer.h"
#include "Storage.h"
#include "os_logic/mp3meta.h"

namespace MusicTags {
namespace {

constexpr size_t kMaxOldTag = 3 * 1024 * 1024; // larger tags are left alone
constexpr size_t kPadding = 2048;              // room for later edits in place
constexpr size_t kCopyChunk = 16 * 1024;

enum : int32_t {
  kOk = 0,
  kErrOpen = -1,
  kErrRead = -2,
  kErrTooLarge = -3,
  kErrMemory = -4,
  kErrWrite = -5,
  kErrVerify = -6,
  kErrReplace = -7,  // the original is unchanged
  kErrLeftTmp = -8,  // the original was removed; the new copy is <path>.tmp
};

// Everything the worker needs, owned by this module until the UI has taken the result.
struct Job {
  int id;
  char path[256];
  char title[128], artist[128], album[128], albumArtist[128], genre[64];
  oslogic::TagEdit edit;
  uint8_t *art;
  bool held;          // MusicPlayer stopped the track for the save
  // results (written by the worker before `done`)
  int32_t result;
  uint32_t newSize;
  oslogic::Id3Info info;
  bool done; // set last by the worker (release), read by the UI timer (acquire)
};

Job *s_job = nullptr;
lv_timer_t *s_timer = nullptr;

void copyField(char *dst, size_t cap, const char *src, const char *&field) {
  if (!src || !src[0]) {
    field = nullptr;
    return;
  }
  strlcpy(dst, src, cap);
  field = dst;
}

size_t fileReadAt(void *ctx, uint32_t off, uint8_t *buf, size_t len) {
  FILE *f = static_cast<FILE *>(ctx);
  FsLock l;
  if (fseek(f, (long)off, SEEK_SET) != 0) return 0;
  return fread(buf, 1, len, f);
}

FILE *openFile(const char *path, const char *mode) {
  FsLock l;
  return fopen(path, mode);
}

void closeFile(FILE *f, bool sync) {
  FsLock l;
  if (sync) {
    fflush(f);
    fsync(fileno(f));
  }
  fclose(f);
}

bool writeAt(FILE *f, uint32_t off, const uint8_t *buf, size_t len) {
  FsLock l;
  return fseek(f, (long)off, SEEK_SET) == 0 && fwrite(buf, 1, len, f) == len;
}

int64_t sizeOf(const char *path) {
  FsLock l;
  struct stat st;
  return stat(path, &st) == 0 ? (int64_t)st.st_size : -1;
}

// Size of the ID3v2 tag at the start of the file (header, footer included), 0 when none.
uint32_t oldTagSize(FILE *f) {
  uint8_t h[10];
  if (fileReadAt(f, 0, h, sizeof(h)) != sizeof(h) || memcmp(h, "ID3", 3) || h[3] < 2 || h[3] > 4) return 0;
  uint32_t size = (uint32_t)(h[6] & 0x7F) << 21 | (uint32_t)(h[7] & 0x7F) << 14 | (uint32_t)(h[8] & 0x7F) << 7 |
                  (uint32_t)(h[9] & 0x7F);
  return 10 + size + ((h[3] == 4 && (h[5] & 0x10)) ? 10 : 0);
}

// Writes the new tag over the old one (same size).
int32_t saveInPlace(Job &j, const uint8_t *old, uint32_t oldTotal) {
  uint8_t *tag = static_cast<uint8_t *>(heap_caps_malloc(oldTotal, MALLOC_CAP_SPIRAM));
  if (!tag) return kErrMemory;
  int32_t r = kOk;
  if (!oslogic::buildId3(old, oldTotal, j.edit, tag, oldTotal)) r = kErrWrite;
  FILE *f = r == kOk ? openFile(j.path, "r+b") : nullptr;
  if (r == kOk && !f) r = kErrOpen;
  if (f) {
    if (!writeAt(f, 0, tag, oldTotal)) r = kErrWrite;
    closeFile(f, true);
  }
  heap_caps_free(tag);
  return r;
}

// New tag + the audio after the old tag into <path>.tmp, checked, then put in place of the original.
int32_t saveRewrite(Job &j, FILE *src, const uint8_t *old, uint32_t oldTotal, uint32_t fileSize) {
  char tmp[sizeof(j.path) + 4];
  if (strlen(j.path) + 4 >= sizeof(tmp) || strlen(j.path) + 4 >= 256) return kErrOpen;
  snprintf(tmp, sizeof(tmp), "%s.tmp", j.path);
  size_t total = oslogic::id3TagSize(old, oldTotal, j.edit) + kPadding;
  uint8_t *tag = static_cast<uint8_t *>(heap_caps_malloc(total, MALLOC_CAP_SPIRAM));
  uint8_t *buf = static_cast<uint8_t *>(heap_caps_malloc(kCopyChunk, MALLOC_CAP_SPIRAM));
  int32_t r = tag && buf ? kOk : kErrMemory;
  if (r == kOk && !oslogic::buildId3(old, oldTotal, j.edit, tag, total)) r = kErrWrite;
  FILE *out = r == kOk ? openFile(tmp, "wb") : nullptr;
  if (r == kOk && !out) r = kErrOpen;
  if (out) {
    uint32_t pos = (uint32_t)total;
    if (!writeAt(out, 0, tag, total)) r = kErrWrite;
    for (uint32_t off = oldTotal; r == kOk && off < fileSize;) {
      size_t want = fileSize - off < kCopyChunk ? fileSize - off : kCopyChunk;
      size_t got = fileReadAt(src, off, buf, want);
      if (got != want) r = kErrRead;
      else if (!writeAt(out, pos, buf, got)) r = kErrWrite;
      off += (uint32_t)got;
      pos += (uint32_t)got;
    }
    closeFile(out, true);
  }
  heap_caps_free(tag);
  heap_caps_free(buf);
  uint64_t expect = (uint64_t)total + (fileSize - oldTotal);
  if (r == kOk && sizeOf(tmp) != (int64_t)expect) r = kErrVerify;
  if (r != kOk) {
    FsLock l;
    remove(tmp);
    return r;
  }
  FsLock l;
  if (rename(tmp, j.path) == 0) return kOk; // LittleFS replaces atomically
  // FAT does not rename over an existing file: the checked copy is complete, so the original can go
  if (remove(j.path) != 0) {
    remove(tmp);
    return kErrReplace;
  }
  return rename(tmp, j.path) == 0 ? kOk : kErrLeftTmp;
}

void worker(void *) {
  Job &j = *s_job;
  int32_t r = kOk;
  FILE *f = openFile(j.path, "rb");
  uint8_t *old = nullptr;
  uint32_t oldTotal = 0, fileSize = 0;
  if (!f) r = kErrOpen;
  if (r == kOk) {
    int64_t sz = sizeOf(j.path);
    fileSize = sz > 0 ? (uint32_t)sz : 0;
    oldTotal = oldTagSize(f);
    if (oldTotal > fileSize) r = kErrRead;
    else if (oldTotal > kMaxOldTag) r = kErrTooLarge;
  }
  if (r == kOk && oldTotal) {
    old = static_cast<uint8_t *>(heap_caps_malloc(oldTotal, MALLOC_CAP_SPIRAM));
    if (!old) r = kErrMemory;
    else if (fileReadAt(f, 0, old, oldTotal) != oldTotal) r = kErrRead;
  }
  if (r == kOk) {
    size_t need = oslogic::id3TagSize(old, oldTotal, j.edit);
    if (oldTotal && need <= oldTotal) {
      closeFile(f, false);
      f = nullptr;
      r = saveInPlace(j, old, oldTotal);
    } else {
      r = saveRewrite(j, f, old, oldTotal, fileSize);
    }
  }
  if (f) closeFile(f, false);
  heap_caps_free(old);
  // where the cover is now, for the library
  memset(&j.info, 0, sizeof(j.info));
  FILE *nf = openFile(j.path, "rb");
  if (nf) {
    int64_t sz = sizeOf(j.path);
    j.newSize = sz > 0 ? (uint32_t)sz : 0;
    oslogic::readId3(fileReadAt, nf, j.newSize, j.info);
    closeFile(nf, false);
  }
  j.result = r;
  __atomic_store_n(&j.done, true, __ATOMIC_RELEASE);
  vTaskDelete(nullptr);
}

void finish(lv_timer_t *) {
  if (!s_job || !__atomic_load_n(&s_job->done, __ATOMIC_ACQUIRE)) return;
  lv_timer_del(s_timer);
  s_timer = nullptr;
  Job *j = s_job;
  int id = MusicLib::find(j->path); // ids may have changed if a rescan finished meanwhile
  if (j->result == kOk && id >= 0) {
    MusicLib::updateTags(id, j->edit.title, j->edit.artist, j->edit.album, j->edit.year, j->edit.track);
    MusicLib::updateFile(id, j->newSize, j->info.artOffset, j->info.artLen, j->info.artPng);
  }
  if (j->held) MusicPlayer::endEdit();
  EventBus::postUi(EventType::MusicTagsSaved, id >= 0 ? id : j->id, j->result);
  heap_caps_free(j->art);
  heap_caps_free(j);
  s_job = nullptr;
}

} // namespace

bool save(int id, const oslogic::TagEdit &edit) {
  const MusicLib::Track *t = MusicLib::track(id);
  if (s_job || !t || !t->mp3) return false;
  Job *j = static_cast<Job *>(heap_caps_calloc(1, sizeof(Job), MALLOC_CAP_SPIRAM));
  if (!j) return false;
  j->id = id;
  strlcpy(j->path, t->path, sizeof(j->path));
  j->edit = edit;
  copyField(j->title, sizeof(j->title), edit.title, j->edit.title);
  copyField(j->artist, sizeof(j->artist), edit.artist, j->edit.artist);
  copyField(j->album, sizeof(j->album), edit.album, j->edit.album);
  copyField(j->albumArtist, sizeof(j->albumArtist), edit.albumArtist, j->edit.albumArtist);
  copyField(j->genre, sizeof(j->genre), edit.genre, j->edit.genre);
  j->edit.artData = nullptr;
  if (edit.art == oslogic::TagEdit::Art::Replace) {
    if (!edit.artData || !edit.artLen) {
      heap_caps_free(j);
      return false;
    }
    j->art = static_cast<uint8_t *>(heap_caps_malloc(edit.artLen, MALLOC_CAP_SPIRAM));
    if (!j->art) {
      heap_caps_free(j);
      return false;
    }
    memcpy(j->art, edit.artData, edit.artLen);
    j->edit.artData = j->art;
  }
  s_job = j;
  j->held = MusicPlayer::beginEdit(id);
  s_timer = lv_timer_create(finish, 100, nullptr);
  if (xTaskCreatePinnedToCore(worker, "musictags", 8192, nullptr, 1, nullptr, 0) != pdPASS) {
    j->result = kErrMemory;
    j->done = true; // finish() reports it and restarts playback
  }
  return true;
}

bool busy() { return s_job != nullptr; }

const char *errorText(int32_t code) {
  switch (code) {
  case kOk: return "Saved";
  case kErrOpen: return "Couldn't open the file";
  case kErrRead: return "Couldn't read the file";
  case kErrTooLarge: return "The file's tag is too large";
  case kErrMemory: return "Not enough memory";
  case kErrWrite: return "Couldn't write the file";
  case kErrVerify: return "The new copy didn't check out; the file is unchanged";
  case kErrReplace: return "Couldn't replace the file; it is unchanged";
  case kErrLeftTmp: return "Saved as a .tmp copy next to the file";
  default: return "Couldn't save the tags";
  }
}

} // namespace MusicTags
