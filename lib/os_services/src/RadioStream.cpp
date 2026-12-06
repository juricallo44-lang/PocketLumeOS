#include "RadioStream.h"

#include <Arduino.h>
#include <atomic>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "AudioService.h"
#include "Log.h"
#include "SystemState.h"
#include "os_logic/icy.h"
#include "os_logic/playlistfile.h"
#include "os_logic/stations.h"

namespace RadioStream {
namespace {

constexpr uint32_t kRing = 256 * 1024; // a power of two: indices are free-running counters
constexpr size_t kChunk = 4096;
constexpr size_t kMaxPlaylist = 16 * 1024;
constexpr int kMaxPlaylistDepth = 3;
constexpr int kMaxRedirects = 5;
constexpr uint32_t kDefaultBitrate = 128000;
constexpr uint32_t kFirstBackoffMs = 1000;
constexpr uint32_t kMaxBackoffMs = 30000;
constexpr uint32_t kStableMs = 10000;      // streaming this long resets the backoff
constexpr uint32_t kAudioGraceMs = 3000;   // time for the audio task to pick the stream up
constexpr int kGiveUpAttempts = 3;         // failed connects before anything played: Error
constexpr size_t kUrlLen = 256;
constexpr uint32_t kNoFlush = UINT32_MAX;

enum Cmd : uint8_t { kCmdNone, kCmdPlay, kCmdStop };
enum class Result : uint8_t { Stopped, Fatal, Dropped, Call };

// ring: written by the radio task, read by the audio task
uint8_t *s_ring = nullptr;
std::atomic<uint32_t> s_head{0};
std::atomic<uint32_t> s_tail{0};
std::atomic<uint32_t> s_flushTo{kNoFlush}; // the reader skips to here (a new station)

uint8_t *s_in = nullptr;  // HTTP read buffer
uint8_t *s_out = nullptr; // audio after the ICY blocks are removed
TaskHandle_t s_task = nullptr;
portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

// commands (any task -> radio task)
char s_pendingUrl[kUrlLen] = {};
std::atomic<uint8_t> s_cmd{kCmdNone};

// published (radio task -> everyone)
std::atomic<uint8_t> s_state{(uint8_t)State::Idle};
std::atomic<uint32_t> s_gen{1};
std::atomic<uint32_t> s_bitrate{0};
std::atomic<uint8_t> s_codec{(uint8_t)AudioService::Codec::None};
char s_title[128] = {}; // under s_mux
char s_err[96] = {};    // under s_mux

// radio task only
char s_url[kUrlLen] = {};
bool s_callPaused = false;
oslogic::IcyReader s_icy;

void bump() { s_gen.fetch_add(1, std::memory_order_relaxed); }

void setState(State st) {
  if ((State)s_state.exchange((uint8_t)st) != st) bump();
}

void setError(const char *msg) {
  portENTER_CRITICAL(&s_mux);
  strlcpy(s_err, msg, sizeof(s_err));
  portEXIT_CRITICAL(&s_mux);
  bump();
}

void setTitle(const char *t) {
  portENTER_CRITICAL(&s_mux);
  strlcpy(s_title, t, sizeof(s_title));
  portEXIT_CRITICAL(&s_mux);
  bump();
}

// The reader's position, counting a flush it has not applied yet.
uint32_t effectiveTail() {
  uint32_t t = s_tail.load(std::memory_order_acquire);
  uint32_t f = s_flushTo.load(std::memory_order_acquire);
  if (f != kNoFlush && (int32_t)(f - t) > 0) t = f;
  return t;
}

uint32_t fill() { return s_head.load(std::memory_order_relaxed) - effectiveTail(); }

void flush() { s_flushTo.store(s_head.load(std::memory_order_relaxed), std::memory_order_release); }

bool inCall() { return AudioService::state() == AudioPlayState::InCall; }

bool wifiOn() { return SystemState::snapshot().wifiEnabled; }

bool cmdPending() { return s_cmd.load(std::memory_order_acquire) != kCmdNone; }

// Writes all of buf into the ring, waiting for room; false when a command or a call interrupts.
bool ringWrite(const uint8_t *buf, size_t len) {
  while (len) {
    uint32_t room = kRing - fill();
    if (!room) {
      if (cmdPending() || inCall()) return false;
      vTaskDelay(pdMS_TO_TICKS(10));
      continue;
    }
    size_t n = len < room ? len : room;
    uint32_t h = s_head.load(std::memory_order_relaxed);
    uint32_t at = h & (kRing - 1);
    size_t first = kRing - at < n ? kRing - at : n;
    memcpy(s_ring + at, buf, first);
    memcpy(s_ring, buf + first, n - first);
    s_head.store(h + (uint32_t)n, std::memory_order_release);
    buf += n;
    len -= n;
  }
  return true;
}

struct Headers {
  char ctype[64];
  uint32_t metaint;
  uint32_t br;
};

esp_err_t onHttpEvent(esp_http_client_event_t *e) {
  if (e->event_id != HTTP_EVENT_ON_HEADER || !e->user_data || !e->header_key || !e->header_value) return ESP_OK;
  Headers *h = static_cast<Headers *>(e->user_data);
  if (!strcasecmp(e->header_key, "Content-Type")) strlcpy(h->ctype, e->header_value, sizeof(h->ctype));
  else if (!strcasecmp(e->header_key, "icy-metaint")) h->metaint = (uint32_t)strtoul(e->header_value, nullptr, 10);
  else if (!strcasecmp(e->header_key, "icy-br")) h->br = (uint32_t)strtoul(e->header_value, nullptr, 10); // "128" or "128,128"
  return ESP_OK;
}

AudioService::Codec codecFor(const char *ctype, const char *url) {
  auto starts = [](const char *s, const char *p) { return !strncasecmp(s, p, strlen(p)); };
  if (ctype[0]) {
    if (starts(ctype, "audio/mpeg") || starts(ctype, "audio/mp3") || starts(ctype, "audio/x-mpeg"))
      return AudioService::Codec::Mp3;
    if (starts(ctype, "audio/aac") || starts(ctype, "audio/aacp") || starts(ctype, "audio/x-aac"))
      return AudioService::Codec::Aac;
    return AudioService::Codec::None;
  }
  size_t n = strcspn(url, "?#");
  if (n >= 4 && !strncasecmp(url + n - 4, ".mp3", 4)) return AudioService::Codec::Mp3;
  if (n >= 4 && !strncasecmp(url + n - 4, ".aac", 4)) return AudioService::Codec::Aac;
  return AudioService::Codec::None;
}

// Opens url and reads the headers, following redirects. Null on a network error.
esp_http_client_handle_t openUrl(const char *url, Headers &h, int &status) {
  esp_http_client_config_t cfg = {};
  cfg.url = url;
  cfg.timeout_ms = 8000;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.max_redirection_count = kMaxRedirects;
  cfg.buffer_size = 2048;
  cfg.buffer_size_tx = 1024;
  cfg.event_handler = onHttpEvent;
  cfg.user_data = &h;
  cfg.user_agent = "Mozilla/5.0 (Linux; ESP32-S3) PocketlumeOS/1.0 Mobile";
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  if (!c) return nullptr;
  esp_http_client_set_header(c, "Icy-MetaData", "1");
  esp_http_client_set_header(c, "Accept-Encoding", "identity");
  for (int r = 0; r <= kMaxRedirects; ++r) {
    memset(&h, 0, sizeof(h));
    if (esp_http_client_open(c, 0) != ESP_OK) break;
    if (esp_http_client_fetch_headers(c) < 0) break; // no answer: a network error, tried again
    status = esp_http_client_get_status_code(c);
    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
      esp_http_client_set_redirection(c);
      esp_http_client_close(c);
      continue;
    }
    return c;
  }
  esp_http_client_cleanup(c);
  return nullptr;
}

void closeClient(esp_http_client_handle_t c) {
  esp_http_client_close(c);
  esp_http_client_cleanup(c);
}

// Reads a playlist body (up to kMaxPlaylist) and puts its first stream URL into url.
bool resolvePlaylist(esp_http_client_handle_t c, char *url, size_t cap) {
  char *body = static_cast<char *>(heap_caps_malloc(kMaxPlaylist, MALLOC_CAP_SPIRAM));
  if (!body) return false;
  size_t got = 0;
  while (got < kMaxPlaylist) {
    int rd = esp_http_client_read(c, body + got, (int)(kMaxPlaylist - got));
    if (rd <= 0) break;
    got += (size_t)rd;
  }
  bool ok = oslogic::firstStreamUrl(body, got, url, cap);
  heap_caps_free(body);
  return ok;
}

// Connects (following playlists) and streams into the ring until something ends it.
Result connectAndStream(bool &everPlayed, bool &stable) {
  char url[kUrlLen];
  strlcpy(url, s_url, sizeof(url));
  Headers h;
  int status = 0;
  esp_http_client_handle_t c = nullptr;
  for (int level = 0;; ++level) {
    c = openUrl(url, h, status);
    if (!c) {
      setError("Can't reach the station");
      return Result::Dropped;
    }
    oslogic::HttpVerdict v = oslogic::httpVerdict(status);
    if (v == oslogic::HttpVerdict::Retry) {
      closeClient(c);
      setError("The station is not answering");
      return Result::Dropped;
    }
    if (v != oslogic::HttpVerdict::Stream) {
      closeClient(c);
      char msg[48];
      snprintf(msg, sizeof(msg), "Station error (HTTP %d)", status);
      setError(msg);
      return Result::Fatal;
    }
    if (!oslogic::looksLikePlaylist(url, h.ctype[0] ? h.ctype : nullptr)) break;
    if (level >= kMaxPlaylistDepth) {
      closeClient(c);
      setError("Too many nested playlists");
      return Result::Fatal;
    }
    char next[kUrlLen];
    bool ok = resolvePlaylist(c, next, sizeof(next));
    closeClient(c);
    if (!ok) {
      setError("No stream in the playlist");
      return Result::Fatal;
    }
    strlcpy(url, next, sizeof(url));
  }
  AudioService::Codec codec = codecFor(h.ctype, url);
  if (codec == AudioService::Codec::None) {
    closeClient(c);
    char msg[96];
    snprintf(msg, sizeof(msg), "Not an audio stream (%s)", h.ctype[0] ? h.ctype : "unknown type");
    setError(msg);
    return Result::Fatal;
  }
  // another codec: the decoder restarts. stop() is queued to the audio task, so
  // streaming() can still say true for a moment: the switch itself decides.
  bool switched = (AudioService::Codec)s_codec.load() != codec && AudioService::streaming();
  if (switched) AudioService::stop();
  s_codec.store((uint8_t)codec);
  s_bitrate.store(h.br ? h.br * 1000 : 0);
  bump();
  s_icy.begin(h.metaint);
  uint32_t threshold = (h.br ? h.br * 1000 : kDefaultBitrate) / 8 * 2; // 2 s of audio
  if (threshold > kRing / 2) threshold = kRing / 2;
  bool audioOn = !switched && AudioService::streaming();
  setState(audioOn ? State::Playing : State::Buffering);
  uint32_t startedAt = 0, connectedAt = millis();
  char title[128];
  Result r = Result::Dropped;
  for (;;) {
    if (cmdPending()) {
      r = Result::Stopped;
      break;
    }
    if (inCall()) {
      r = Result::Call;
      break;
    }
    int rd = esp_http_client_read(c, reinterpret_cast<char *>(s_in), (int)kChunk);
    if (rd <= 0) {
      setError("The stream stopped");
      break; // closed or timed out: reconnect
    }
    size_t n = s_icy.feed(s_in, (size_t)rd, s_out);
    if (s_icy.takeTitle(title, sizeof(title))) setTitle(title);
    if (n && !ringWrite(s_out, n)) continue; // the loop top sees the command or call
    uint32_t f = fill();
    if (!audioOn && f >= threshold) {
      AudioService::playStream();
      audioOn = true;
      startedAt = millis();
      everPlayed = true;
      setState(State::Playing);
    } else if (audioOn) {
      State st = (State)s_state.load();
      if (st == State::Playing && f < kChunk) setState(State::Buffering); // the audio task plays silence meanwhile
      else if (st == State::Buffering && f >= threshold) setState(State::Playing);
      // something else took the speaker (a file, the recorder, a chiptune): the radio stops;
      // or the decoder could not start: say so
      if (startedAt && (int32_t)(millis() - startedAt) > (int32_t)kAudioGraceMs && !AudioService::streaming()) {
        if (AudioService::state() == AudioPlayState::Error) {
          setError("This stream's format isn't supported");
          r = Result::Fatal;
          break;
        }
        r = Result::Stopped;
        s_cmd.store(kCmdStop, std::memory_order_release);
        break;
      }
    }
    if (!stable && (int32_t)(millis() - connectedAt) > (int32_t)kStableMs && audioOn) stable = true;
  }
  closeClient(c);
  return r;
}

// Plays s_url until stopped, a fatal error or a call.
void session() {
  uint32_t backoff = kFirstBackoffMs;
  int failures = 0;
  bool everPlayed = false;
  setError("");
  setTitle("");
  if (AudioService::streaming()) AudioService::stop(); // a new station buffers before it plays
  flush();
  for (;;) {
    if (!wifiOn()) {
      setError("Wi-Fi is off");
      setState(State::Error);
      return;
    }
    setState(failures ? State::Reconnecting : State::Connecting);
    bool stable = false;
    Result r = connectAndStream(everPlayed, stable);
    if (r == Result::Stopped) return;
    if (r == Result::Call) {
      if (AudioService::streaming()) AudioService::stop();
      s_callPaused = true;
      setState(State::Idle);
      return;
    }
    if (r == Result::Fatal) {
      if (AudioService::streaming()) AudioService::stop();
      setState(State::Error);
      return;
    }
    // dropped: try again after a pause that grows, unless it never played at all
    if (stable) {
      backoff = kFirstBackoffMs;
      failures = 0;
    }
    ++failures;
    if (!everPlayed && failures >= kGiveUpAttempts) {
      if (AudioService::streaming()) AudioService::stop();
      setState(State::Error);
      return;
    }
    setState(State::Reconnecting);
    for (uint32_t waited = 0; waited < backoff; waited += 100) {
      if (cmdPending()) return;
      if (inCall()) {
        if (AudioService::streaming()) AudioService::stop();
        s_callPaused = true;
        setState(State::Idle);
        return;
      }
      vTaskDelay(pdMS_TO_TICKS(100));
    }
    backoff = backoff * 2 > kMaxBackoffMs ? kMaxBackoffMs : backoff * 2;
  }
}

void task(void *) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(250));
    uint8_t cmd = s_cmd.exchange(kCmdNone, std::memory_order_acq_rel);
    if (cmd == kCmdPlay) {
      portENTER_CRITICAL(&s_mux);
      strlcpy(s_url, s_pendingUrl, sizeof(s_url));
      portEXIT_CRITICAL(&s_mux);
      s_callPaused = false;
    } else if (cmd == kCmdStop) {
      s_callPaused = false;
      setState(State::Idle);
      continue;
    } else if (s_callPaused && !inCall()) {
      s_callPaused = false; // the call ended: play the station again
    } else {
      continue; // nothing to do
    }
    session();
    if (s_cmd.load() == kCmdNone && (State)s_state.load() != State::Error && !s_callPaused) setState(State::Idle);
    if ((State)s_state.load() == State::Error) Log::printf("radio: %s\n", errorText());
  }
}

} // namespace

void begin() {
  if (s_task) return;
  s_ring = static_cast<uint8_t *>(heap_caps_malloc(kRing, MALLOC_CAP_SPIRAM));
  s_in = static_cast<uint8_t *>(heap_caps_malloc(kChunk, MALLOC_CAP_SPIRAM));
  s_out = static_cast<uint8_t *>(heap_caps_malloc(kChunk, MALLOC_CAP_SPIRAM));
  if (!s_ring || !s_in || !s_out) {
    heap_caps_free(s_ring);
    heap_caps_free(s_in);
    heap_caps_free(s_out);
    s_ring = s_in = s_out = nullptr;
    Log::printf("radio: no memory for the stream buffer\n");
    return;
  }
  if (xTaskCreatePinnedToCore(task, "radio", 10 * 1024, nullptr, 3, &s_task, 0) != pdPASS) {
    s_task = nullptr;
    Log::printf("radio: task not started\n");
  }
}

void play(const char *url) {
  if (!s_task || !url) return;
  if (!oslogic::validStreamUrl(url)) {
    setError("Not a station address (http:// or https://)");
    setState(State::Error);
    return;
  }
  portENTER_CRITICAL(&s_mux);
  strlcpy(s_pendingUrl, url, sizeof(s_pendingUrl));
  portEXIT_CRITICAL(&s_mux);
  s_cmd.store(kCmdPlay, std::memory_order_release);
  setState(State::Connecting);
  xTaskNotifyGive(s_task);
}

void stop() {
  if (!s_task) return;
  s_cmd.store(kCmdStop, std::memory_order_release);
  if (AudioService::streaming()) AudioService::stop();
  setState(State::Idle);
  xTaskNotifyGive(s_task);
}

State state() { return (State)s_state.load(); }

uint8_t bufferPct() { return s_ring ? (uint8_t)((uint64_t)fill() * 100 / kRing) : 0; }

uint32_t bitrate() { return s_bitrate.load(); }

AudioService::Codec codec() { return (AudioService::Codec)s_codec.load(); }

bool title(char *out, size_t cap) {
  if (!out || !cap) return false;
  portENTER_CRITICAL(&s_mux);
  strlcpy(out, s_title, cap);
  portEXIT_CRITICAL(&s_mux);
  return out[0] != 0;
}

uint32_t generation() { return s_gen.load(); }

const char *errorText() {
  static char copy[sizeof(s_err)];
  portENTER_CRITICAL(&s_mux);
  strlcpy(copy, s_err, sizeof(copy));
  portEXIT_CRITICAL(&s_mux);
  return copy;
}

size_t read(uint8_t *buf, size_t len) {
  if (!s_ring || !buf || !len) return 0;
  uint32_t f = s_flushTo.exchange(kNoFlush, std::memory_order_acq_rel);
  uint32_t t = s_tail.load(std::memory_order_relaxed);
  if (f != kNoFlush && (int32_t)(f - t) > 0) t = f;
  uint32_t avail = s_head.load(std::memory_order_acquire) - t;
  size_t n = len < avail ? len : avail;
  uint32_t at = t & (kRing - 1);
  size_t first = kRing - at < n ? kRing - at : n;
  memcpy(buf, s_ring + at, first);
  memcpy(buf + first, s_ring, n - first);
  s_tail.store(t + (uint32_t)n, std::memory_order_release);
  return n;
}

} // namespace RadioStream
