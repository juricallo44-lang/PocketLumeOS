#include "MusicPlayer.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <lvgl.h>

#include "AppKit.h"
#include "AudioService.h"
#include "ControlCenter.h"
#include "MusicLibrary.h"
#include "Settings.h"

namespace MusicPlayer {
namespace {

constexpr uint32_t kFadeMs = 20000;
constexpr uint32_t kStartTimeoutMs = 3000;

oslogic::PlayQueue s_q;
lv_timer_t *s_timer = nullptr;
bool s_active = false;
bool s_waiting = false;
uint32_t s_waitMs = 0;
int s_errors = 0;
oslogic::Repeat s_repeat = oslogic::Repeat::Off;
bool s_shuffle = false;
bool s_fade = true;
uint32_t s_changes = 0;

bool s_sleep = false;
bool s_sleepEot = false;
uint32_t s_sleepAt = 0;
uint32_t s_sleepMin = 0;
bool s_fading = false;
uint8_t s_baseVol = 0;

uint32_t rnd(uint32_t n) { return Kit::randBelow(n); }

void endFade() {
  if (s_fading) AudioService::setVolume(s_baseVol);
  s_fading = false;
}

void cancelSleep() {
  endFade();
  s_sleep = s_sleepEot = false;
  s_sleepMin = 0;
}

void startCurrent() {
  const MusicLib::Track *t = MusicLib::track(s_q.current());
  if (!t) {
    s_active = false;
    ++s_changes;
    return;
  }
  s_active = true;
  s_waiting = true;
  s_waitMs = millis();
  AudioService::playFile(t->path);
  MusicLib::noteRecent(s_q.current());
  ++s_changes;
}

void advance(int dir, bool automatic) {
  if (s_q.step(dir, s_repeat, automatic) < 0) {
    s_active = false; // end of the queue
    ++s_changes;
    return;
  }
  startCurrent();
}

void onRemap(const int32_t *map, int oldCount) {
  bool kept = s_q.remap(map, oldCount);
  if (s_active && !kept) {
    AudioService::stop(); // the playing file is gone from the library
    s_active = false;
  }
  ++s_changes;
}

void tickSleep() {
  if (!s_sleep || s_sleepEot) return;
  int32_t left = (int32_t)(s_sleepAt - millis());
  if (left <= 0) {
    bool wasFading = s_fading;
    if (AudioService::state() == AudioPlayState::Playing && AudioService::mainActive()) AudioService::pause();
    cancelSleep();
    if (wasFading) ++s_changes;
    return;
  }
  if (!s_fade || (uint32_t)left > kFadeMs || !playing()) return;
  if (!s_fading) {
    s_fading = true;
    s_baseVol = AudioService::volume();
  }
  uint8_t v = (uint8_t)((uint32_t)s_baseVol * (uint32_t)left / kFadeMs);
  if (v != AudioService::volume()) AudioService::setVolume(v);
}

void tick(lv_timer_t *) {
  MusicLib::poll();
  tickSleep();
  if (!s_active) return;
  AudioPlayState st = AudioService::state();
  if (s_waiting) {
    if (st == AudioPlayState::Playing || st == AudioPlayState::Paused) {
      s_waiting = false;
      s_errors = 0;
    } else if (st == AudioPlayState::Error || millis() - s_waitMs > kStartTimeoutMs) {
      s_waiting = false;
      // unreadable file: try the next one, but never loop over a whole broken queue
      if (++s_errors < s_q.count()) advance(1, false);
      else {
        s_active = false;
        ++s_changes;
      }
    }
    return;
  }
  if (st == AudioPlayState::Finished) {
    if (s_sleep && s_sleepEot) {
      cancelSleep();
      s_active = false;
      ++s_changes;
      return;
    }
    advance(1, true);
  } else if (st == AudioPlayState::Error || !AudioService::mainActive()) {
    s_active = false; // something else (chiptune, recorder, a call) took over the speaker
    ++s_changes;
  }
}

} // namespace

void begin() {
  if (s_timer) return;
  MusicLib::begin();
  MusicLib::setRemapHook(onRemap);
  int r = Settings::getInt("music", "rep", 0);
  s_repeat = r == 1 ? oslogic::Repeat::All : (r == 2 ? oslogic::Repeat::One : oslogic::Repeat::Off);
  s_shuffle = Settings::getInt("music", "shuf", 0) != 0;
  s_fade = Settings::getInt("music", "fade", 1) != 0;
  s_timer = lv_timer_create(tick, 300, nullptr);
  ControlCenter::MediaHooks mh;
  mh.hasTrack = []() { return current() >= 0; };
  mh.playing = []() { return playing(); };
  mh.title = [](char *out, size_t cap) {
    const MusicLib::Track *t = MusicLib::track(current());
    strlcpy(out, t ? t->title : "", cap);
  };
  mh.artist = [](char *out, size_t cap) {
    const MusicLib::Track *t = MusicLib::track(current());
    strlcpy(out, t ? MusicLib::artistOf(*t) : "", cap);
  };
  mh.prev = []() { prev(); };
  mh.togglePlay = []() { togglePlay(); };
  mh.next = []() { next(); };
  ControlCenter::setMediaHooks(mh);
}

void playIds(const uint16_t *ids, int n, int start, bool shuffle) {
  if (n <= 0) return;
  if (shuffle && !s_shuffle) {
    s_shuffle = true;
    Settings::setInt("music", "shuf", 1);
  }
  s_q.set(ids, n, start, s_shuffle ? rnd : nullptr);
  s_errors = 0;
  startCurrent();
}

bool playPath(const char *path) {
  int id = MusicLib::ensure(path);
  if (id < 0) return false;
  uint16_t one = (uint16_t)id;
  s_q.set(&one, 1, 0);
  s_errors = 0;
  startCurrent();
  return true;
}

void playNext(int id) {
  if (!MusicLib::track(id)) return;
  bool wasEmpty = s_q.count() == 0;
  if (!s_q.insertNext((uint16_t)id)) return;
  if (wasEmpty) startCurrent();
  else ++s_changes;
}

void addToQueue(int id) {
  if (!MusicLib::track(id)) return;
  bool wasEmpty = s_q.count() == 0;
  if (!s_q.append((uint16_t)id)) return;
  if (wasEmpty) startCurrent();
  else ++s_changes;
}

void togglePlay() {
  AudioPlayState st = AudioService::state();
  if (s_active && st == AudioPlayState::Playing && AudioService::mainActive()) {
    AudioService::pause();
  } else if (s_active && st == AudioPlayState::Paused) {
    AudioService::resume();
  } else if (s_q.count()) {
    startCurrent();
    return;
  } else if (MusicLib::count()) {
    uint16_t *all = static_cast<uint16_t *>(heap_caps_malloc(sizeof(uint16_t) * MusicLib::count(), MALLOC_CAP_SPIRAM));
    if (!all) return;
    for (int i = 0; i < MusicLib::count(); ++i) all[i] = (uint16_t)i;
    playIds(all, MusicLib::count(), 0, s_shuffle);
    heap_caps_free(all);
    return;
  }
  ++s_changes;
}

void next() {
  s_errors = 0;
  advance(1, false);
}

void prev() {
  s_errors = 0;
  if (s_active && AudioService::positionMs() > 3000) {
    AudioService::seekMs(0);
    return;
  }
  advance(-1, false);
}

void jump(int pos) {
  if (pos < 0 || pos >= s_q.count()) return;
  s_q.setPos(pos);
  s_errors = 0;
  startCurrent();
}

void stop() {
  if (s_active) AudioService::stop();
  s_active = false;
  ++s_changes;
}

void release() {
  s_active = false;
  ++s_changes;
}

bool active() { return s_active; }
bool playing() {
  return s_active && AudioService::mainActive() &&
         (s_waiting || AudioService::state() == AudioPlayState::Playing);
}
int current() { return s_q.current(); }
const oslogic::PlayQueue &queue() { return s_q; }

bool queueRemove(int pos) {
  bool changed = false;
  if (!s_q.remove(pos, &changed)) return false;
  if (changed && s_active) startCurrent();
  else if (s_q.count() == 0) stop();
  ++s_changes;
  return true;
}

bool queueMove(int from, int to) {
  if (!s_q.move(from, to)) return false;
  ++s_changes;
  return true;
}

void queueClearUpcoming() {
  s_q.clearUpcoming();
  ++s_changes;
}

oslogic::Repeat repeat() { return s_repeat; }
void setRepeat(oslogic::Repeat r) {
  s_repeat = r;
  Settings::setInt("music", "rep", (int)r);
}
bool shuffle() { return s_shuffle; }
void setShuffle(bool on) {
  s_shuffle = on;
  Settings::setInt("music", "shuf", on ? 1 : 0);
  if (on) {
    s_q.shuffleUpcoming(rnd);
    ++s_changes;
  }
}

void setSleepMinutes(uint32_t minutes) {
  cancelSleep();
  if (!minutes) return;
  s_sleep = true;
  s_sleepMin = minutes;
  s_sleepAt = millis() + minutes * 60000u;
}

void setSleepEndOfTrack() {
  cancelSleep();
  s_sleep = s_sleepEot = true;
}

bool sleepOn() { return s_sleep; }
bool sleepEndOfTrack() { return s_sleep && s_sleepEot; }
uint32_t sleepLeftMs() {
  if (!s_sleep || s_sleepEot) return 0;
  int32_t left = (int32_t)(s_sleepAt - millis());
  return left > 0 ? (uint32_t)left : 0;
}
uint32_t sleepMinutes() { return s_sleep && !s_sleepEot ? s_sleepMin : 0; }
bool fade() { return s_fade; }
void setFade(bool on) {
  s_fade = on;
  Settings::setInt("music", "fade", on ? 1 : 0);
  if (!on) endFade();
}

uint32_t changes() { return s_changes; }

} // namespace MusicPlayer
