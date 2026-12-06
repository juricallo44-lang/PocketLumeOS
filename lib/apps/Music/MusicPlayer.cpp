#include "MusicPlayer.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <lvgl.h>

#include "AppKit.h"
#include "AudioService.h"
#include "MediaSession.h"
#include "MusicLibrary.h"
#include "MusicWorker.h"
#include "RadioStream.h"
#include "Settings.h"
#include "os_logic/stations.h"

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

const oslogic::StationList *s_stations = nullptr;
bool s_radio = false; // the radio is the source (s_active is about files)
int s_station = -1;

bool s_editing = false; // the current track is stopped for a tag save
uint32_t s_editPos = 0;
bool s_editPaused = false;
uint32_t s_editChanges = 0;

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

void stopRadio() {
  if (s_radio) RadioStream::stop();
  s_radio = false;
  s_station = -1;
}

bool radioBusy() {
  RadioStream::State st = RadioStream::state();
  return st == RadioStream::State::Connecting || st == RadioStream::State::Buffering ||
         st == RadioStream::State::Playing || st == RadioStream::State::Reconnecting;
}

static_assert((int)RadioStream::State::Idle == (int)oslogic::RadioPhase::Idle &&
                  (int)RadioStream::State::Connecting == (int)oslogic::RadioPhase::Connecting &&
                  (int)RadioStream::State::Buffering == (int)oslogic::RadioPhase::Buffering &&
                  (int)RadioStream::State::Playing == (int)oslogic::RadioPhase::Playing &&
                  (int)RadioStream::State::Reconnecting == (int)oslogic::RadioPhase::Reconnecting &&
                  (int)RadioStream::State::Error == (int)oslogic::RadioPhase::Error,
              "RadioPhase mirrors RadioStream::State");

void publishSession() {
  MediaSession::Info i = {};
  if (s_radio && s_stations && s_station >= 0 && s_station < s_stations->count()) {
    const oslogic::Station &st = s_stations->at(s_station);
    char title[sizeof(i.title)] = "", err[64];
    i.source = MediaSession::Source::Radio;
    i.playing = radioBusy();
    RadioStream::title(title, sizeof(title));
    strlcpy(err, RadioStream::errorText(), sizeof(err));
    // the song title only while the stream plays: never a stale one over "Reconnecting..."
    oslogic::RadioLines l = oslogic::radioLines((oslogic::RadioPhase)RadioStream::state(), title, st.name, err);
    strlcpy(i.title, l.title, sizeof(i.title));
    strlcpy(i.sub, l.sub, sizeof(i.sub));
  } else if (s_active) {
    const MusicLib::Track *t = MusicLib::track(s_q.current());
    if (t) {
      i.source = MediaSession::Source::File;
      i.playing = playing();
      strlcpy(i.title, t->title, sizeof(i.title));
      strlcpy(i.sub, MusicLib::artistOf(*t), sizeof(i.sub));
      i.posMs = AudioService::positionMs();
      i.durMs = t->durMs ? t->durMs : AudioService::durationMs();
    }
  }
  MediaSession::publish(i);
}

void startCurrent(uint32_t startMs = 0) {
  s_editing = false;
  stopRadio();
  const MusicLib::Track *t = MusicLib::track(s_q.current());
  if (!t) {
    s_active = false;
    ++s_changes;
    return;
  }
  s_active = true;
  s_waiting = true;
  s_waitMs = millis();
  AudioService::playFile(t->path, startMs);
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

void onRemap(const int32_t *map, int oldCount, int) {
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

void tickFiles();

// The system media card's cover (lock screen, Control Center): the playing
// file's cover at Media size (96 px, MediaSession::kCover) once MusicWorker has
// it in its cache; none for radio or a file without a picture.
int s_coverFor = -2;
bool s_coverDone = true;

void tickCover() {
  int want = !s_radio && s_active ? s_q.current() : -1;
  if (want != s_coverFor) {
    s_coverFor = want;
    MediaSession::setCover(nullptr);
    const MusicLib::Track *t = MusicLib::track(want);
    s_coverDone = !t || (!t->artLen && t->folderArt == MusicLib::kNoFolderArt); // nothing to show
  }
  if (s_coverDone) return;
  const lv_img_dsc_t *a = MusicWorker::art(want, ArtSize::Media);
  if (!a || a->header.w != MediaSession::kCover || a->header.h != MediaSession::kCover) return;
  MediaSession::setCover(reinterpret_cast<const uint16_t *>(a->data));
  s_coverDone = true;
}

void tick(lv_timer_t *) {
  MusicLib::poll();
  tickSleep();
  static uint32_t radioGen = 0;
  if (s_radio && RadioStream::generation() != radioGen) {
    radioGen = RadioStream::generation();
    ++s_changes;
  }
  tickFiles();
  tickCover();
  publishSession();
}

void onMedia(MediaSession::Cmd c, uint32_t arg) {
  switch (c) {
  case MediaSession::Cmd::PlayPause: togglePlay(); break;
  case MediaSession::Cmd::Next: next(); break;
  case MediaSession::Cmd::Prev: prev(); break;
  case MediaSession::Cmd::Seek:
    if (!s_radio && s_active) AudioService::seekMs(arg);
    break;
  }
}

void tickFiles() {
  if (!s_active || s_editing) return;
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
  MusicLib::addRemapHook(onRemap);
  int r = Settings::getInt("music", "rep", 0);
  s_repeat = r == 1 ? oslogic::Repeat::All : (r == 2 ? oslogic::Repeat::One : oslogic::Repeat::Off);
  s_shuffle = Settings::getInt("music", "shuf", 0) != 0;
  s_fade = Settings::getInt("music", "fade", 1) != 0;
  MediaSession::setHandler(onMedia);
  s_timer = lv_timer_create(tick, 300, nullptr);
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
  if (s_radio) { // live radio: stop, and start again from now
    if (radioBusy()) RadioStream::stop();
    else playStation(s_station);
    ++s_changes;
    return;
  }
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
  if (s_radio && s_stations && s_stations->count()) {
    playStation((s_station + 1) % s_stations->count());
    return;
  }
  s_errors = 0;
  advance(1, false);
}

void prev() {
  if (s_radio && s_stations && s_stations->count()) {
    int n = s_stations->count();
    playStation((s_station + n - 1) % n);
    return;
  }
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
  s_editing = false;
  stopRadio();
  ++s_changes;
}

bool beginEdit(int id) {
  if (!s_active || s_editing || s_q.current() != id) return false;
  s_editPaused = AudioService::state() == AudioPlayState::Paused;
  s_editPos = AudioService::positionMs();
  s_editing = true;
  s_editChanges = s_changes;
  AudioService::stop();
  return true;
}

void endEdit() {
  if (!s_editing) return;
  s_editing = false;
  if (!s_active || s_changes != s_editChanges) return; // something else started or it was stopped
  startCurrent(s_editPos);
  if (s_editPaused) AudioService::pause();
}

void release() {
  s_active = false;
  stopRadio();
  ++s_changes;
}

bool active() { return s_active; }
bool playing() {
  if (s_radio) return radioBusy();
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

void setStations(const oslogic::StationList *list) {
  s_stations = list;
  if (s_radio && (!list || s_station >= list->count())) stopRadio();
  ++s_changes;
}

bool playStation(int index) {
  if (!s_stations || index < 0 || index >= s_stations->count()) return false;
  if (s_active) { // the radio replaces the file
    AudioService::stop();
    s_active = false;
    s_editing = false;
  }
  s_radio = true;
  s_station = index;
  RadioStream::play(s_stations->at(index).url);
  ++s_changes;
  publishSession();
  return true;
}

bool radio() { return s_radio; }
int station() { return s_radio ? s_station : -1; }

void stationMoved(int index) {
  if (!s_radio) return;
  if (index < 0) {
    stopRadio();
  } else {
    s_station = index;
    publishSession();
  }
  ++s_changes;
}

const oslogic::Station *currentStation() {
  if (!s_radio || !s_stations || s_station < 0 || s_station >= s_stations->count()) return nullptr;
  return &s_stations->at(s_station);
}

} // namespace MusicPlayer
