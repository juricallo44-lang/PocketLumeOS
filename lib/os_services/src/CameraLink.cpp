#include "CameraLink.h"

#include <Arduino.h>
#include <atomic>
#include <esp_heap_caps.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <stdio.h>
#include <lvgl.h> // for LVGL's TJpgDec only; no LVGL calls here (not the UI task)
#include <string.h>
#include <time.h>

// The decoder that LVGL builds. Not esp_jpeg: esp_jpeg is written for the ROM
// TJpgDec, but at link time its jd_prepare/jd_decomp resolve to LVGL's newer
// copy, whose JDEC layout differs, and the first decode crashes.
#include "src/extra/libs/sjpg/tjpgd.h"
// LVGL's bundled lodepng (compiled as C, encoder included) writes lossless photos.
#define LODEPNG_NO_COMPILE_CPP
extern "C" {
#include "src/extra/libs/png/lodepng.h"
}

#include "CamCrypto.h"
#include "EspNowHub.h"
#include "EventBus.h"
#include "Log.h"
#include "Settings.h"
#include "Storage.h"
#include "SystemState.h"
#include "os_logic/avi.h"
#include "os_logic/camproto.h"
#include "os_logic/pixels.h"
#include "os_logic/qr.h"

using namespace oslogic::cam;
using CameraLink::NodeInfo;
using CameraLink::Options;
using CameraLink::State;

namespace {
constexpr const char *kNs = "camlink";
constexpr uint32_t kNearbyMs = 10000;
constexpr uint32_t kSearchMs = 8000;     // "Searching..." before "No camera node found"
constexpr uint32_t kHereGapMs = 150;     // at most one reply per node per dwell
constexpr uint32_t kStartRetryMs = 1000;
constexpr uint32_t kBusyRetryMs = 3000;
constexpr uint32_t kPairRetryMs = 600;
constexpr int kPairTries = 8;
constexpr uint32_t kStallMs = 150;       // a stream frame with no chunk for this long is dropped
constexpr uint32_t kResendGapMs = 300;   // snapshot: ask for missing chunks this often
constexpr uint32_t kSnapTimeoutMs = 12000;
constexpr uint32_t kRawSnapTimeoutMs = 45000; // a raw 640x480 frame is 614 KB
constexpr uint32_t kFrameStaleMs = 3000; // "Connected" needs a frame in the last 3 s
constexpr uint8_t kQualities[] = {40, 60, 80, 95}; // CameraLink::Quality
constexpr int kRxDepth = 48;
constexpr size_t kJpegWork = 6144;       // TJpgDec work area (JD_FASTDECODE 1 needs up to about 4.4 KB)
constexpr size_t kDecodeCap = 256 * 1024; // largest stream frame the decoder takes (a 640x480 JPEG is far smaller)

Res resOf(CameraLink::Size s) { return s == CameraLink::Size::Small ? Res::Qqvga : s == CameraLink::Size::Large ? Res::Vga : Res::Qvga; }
uint8_t qualityOf(CameraLink::Quality q) { return kQualities[(uint8_t)q < sizeof(kQualities) ? (uint8_t)q : 2]; }
const uint8_t kBcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

struct Stored {
  uint8_t mac[6];
  uint8_t key[kKeyLen];
  char name[kNameLen + 1];
  char alias[kNameLen + 1];
};

struct Node {
  uint8_t mac[6];
  char name[kNameLen + 1];
  int8_t rssi;
  uint8_t channel;
  uint8_t caps;
  bool busy;
  bool linked;
  bool prompted; // the pairing prompt was shown this boot
  uint32_t lastHeard;
  uint32_t lastLinked;
  uint32_t lastHere;
  uint32_t lastBeat;
  // from its heartbeats
  uint8_t state, fps, quality, res, flags, rate;
};

struct Rx {
  uint8_t mac[6];
  uint8_t unicast;
  int8_t rssi;
  uint16_t len;
  uint8_t data[kEspNowMax];
};

enum class Op : uint8_t { View, Opts, Qr, Snap, Rec, Connect, PairReply, Forget, Rename };
struct UiCmd {
  Op op;
  uint8_t mac[6];
  uint8_t a, b;
  char text[kNameLen + 1];
  Options opts;
};

// ---- shared with the UI (s_mx)
SemaphoreHandle_t s_mx = nullptr;
Stored s_trusted[CameraLink::kMaxTrusted];
int s_nTrusted = 0;
Node s_nodes[CameraLink::kMaxNodes];
int s_nNodes = 0;
uint8_t s_pref[6] = {0};
bool s_havePref = false;
int s_active = -1; // node index the viewfinder uses
std::atomic<uint8_t> s_state{(uint8_t)State::Idle};
CameraLink::Stats s_stats = {};
Options s_opts; // written by the camera task (and begin) under s_mx

// ---- task only
QueueHandle_t s_rx = nullptr;
QueueHandle_t s_cmd = nullptr;
uint8_t s_mac[6] = {0};
bool s_ok = false;
bool s_viewing = false;
uint32_t s_viewStart = 0;
Options s_applied; // the options the node was last told
std::atomic<bool> s_qr{false};
bool s_streamOn = false; // the active node accepted Start
bool s_busy = false;
uint32_t s_lastStartTx = 0;
uint16_t s_seq = 0;
uint16_t s_startSeq = 0, s_snapSeq = 0;
std::atomic<uint32_t> s_lastFrameAt{0};

struct Pairing {
  bool active = false;
  uint8_t mac[6];
  char name[kNameLen + 1];
  uint8_t priv[32];
  uint8_t pub[32];
  int tries = 0;
  uint32_t lastTx = 0;
} s_pair;

// frames
FrameAssembler s_asm;
uint8_t *s_asmBuf = nullptr;
uint32_t s_lastChunkAt = 0;
uint32_t s_lastResendAt = 0;
uint16_t *s_fb[2] = {nullptr, nullptr};
std::atomic<int> s_shown{0};
std::atomic<bool> s_uiPending{false};
uint8_t *s_jpegWork = nullptr; // camera task (snapshot thumbnails)
std::atomic<uint32_t> s_framesShown{0}, s_dropped{0};
uint32_t s_fpsWindowStart = 0, s_rxBytes = 0;
bool s_snapPending = false;
uint32_t s_snapStarted = 0, s_snapTimeout = kSnapTimeoutMs;

// decoder task: one stream frame at a time, copied out of the assembler
TaskHandle_t s_decTask = nullptr;
uint8_t *s_decBuf = nullptr;
uint8_t *s_decWork = nullptr;
size_t s_decLen = 0;
uint8_t s_decScale = 0;
std::atomic<bool> s_decBusy{false};
std::atomic<uint32_t> s_decMs{0};

// lossless photo being encoded and saved
std::atomic<bool> s_saving{false};

// QR
uint8_t *s_gray = nullptr;
uint8_t *s_qrWork = nullptr;
size_t s_qrWorkLen = 0;
uint32_t s_qrFrame = 0;
char s_lastQr[96] = {0};
uint32_t s_lastQrAt = 0;

// forgotten nodes: the peer is removed after the Forget packet had time to leave
uint8_t s_dropPeer[6];
uint32_t s_dropPeerAt = 0;

bool macEq(const uint8_t *a, const uint8_t *b) { return memcmp(a, b, 6) == 0; }

// The channel to tell nodes: the router's while Wi-Fi is connected, else the
// ESP-NOW home channel. Not the radio's current channel, which is briefly
// another one while a Wi-Fi scan runs.
uint8_t homeChannel() {
  uint8_t ch = SystemState::snapshot().channel;
  return ch >= kFirstChannel && ch <= kLastChannel ? ch : EspNowHub::channel();
}

void lock() { xSemaphoreTake(s_mx, portMAX_DELAY); }
void unlock() { xSemaphoreGive(s_mx); }

// ------------------------------------------------------------ storage (call with s_mx held)
int trustedIndex(const uint8_t *mac) {
  for (int i = 0; i < s_nTrusted; ++i)
    if (macEq(s_trusted[i].mac, mac)) return i;
  return -1;
}

void saveTrusted() {
  Settings::setInt(kNs, "n", s_nTrusted);
  Settings::setBlob(kNs, "nodes", s_trusted, sizeof(s_trusted));
  if (s_havePref) Settings::setBlob(kNs, "pref", s_pref, 6);
  else Settings::remove(kNs, "pref");
}

void loadTrusted() {
  s_nTrusted = Settings::getInt(kNs, "n", 0);
  if (s_nTrusted < 0 || s_nTrusted > CameraLink::kMaxTrusted ||
      Settings::getBlob(kNs, "nodes", s_trusted, sizeof(s_trusted)) != sizeof(s_trusted)) {
    s_nTrusted = 0;
    memset(s_trusted, 0, sizeof(s_trusted));
  }
  for (Stored &t : s_trusted) { // NVS data is not trusted to be terminated
    t.name[kNameLen] = 0;
    t.alias[kNameLen] = 0;
  }
  s_havePref = Settings::getBlob(kNs, "pref", s_pref, 6) == 6 && trustedIndex(s_pref) >= 0;
  Options o;
  auto pick = [](const char *key, int def, int count) {
    int v = Settings::getInt(kNs, key, def);
    return (uint8_t)(v >= 0 && v < count ? v : def);
  };
  // "qqvga" is the 160x120 switch of earlier versions
  o.liveSize = (CameraLink::Size)pick("live", Settings::getInt(kNs, "qqvga", 0) ? 0 : 1, 3);
  o.liveQuality = (CameraLink::Quality)pick("lq", (int)CameraLink::Quality::High, 4);
  o.photoSize = (CameraLink::Size)pick("psize", (int)CameraLink::Size::Large, 3);
  o.photoFormat = (CameraLink::PhotoFormat)pick("pfmt", 0, 2);
  o.radio = (CameraLink::Radio)pick("radio", 0, kRadioModeCount);
  o.vflip = Settings::getInt(kNs, "vflip", 0) != 0;
  o.mirror = Settings::getInt(kNs, "mirror", 0) != 0;
  s_opts = o;
}

void saveOptions(const Options &o) {
  Settings::setInt(kNs, "live", (int)o.liveSize);
  Settings::setInt(kNs, "lq", (int)o.liveQuality);
  Settings::setInt(kNs, "psize", (int)o.photoSize);
  Settings::setInt(kNs, "pfmt", (int)o.photoFormat);
  Settings::setInt(kNs, "radio", (int)o.radio);
  Settings::setInt(kNs, "vflip", o.vflip);
  Settings::setInt(kNs, "mirror", o.mirror);
}

Options optionsCopy() {
  lock();
  Options o = s_opts;
  unlock();
  return o;
}

const char *displayName(const uint8_t *mac, const char *fallback) {
  int t = trustedIndex(mac);
  if (t >= 0 && s_trusted[t].alias[0]) return s_trusted[t].alias;
  if (fallback && fallback[0]) return fallback;
  if (t >= 0 && s_trusted[t].name[0]) return s_trusted[t].name;
  return "Camera node";
}

int nodeIndex(const uint8_t *mac) {
  for (int i = 0; i < s_nNodes; ++i)
    if (macEq(s_nodes[i].mac, mac)) return i;
  return -1;
}

// call with s_mx held
int addNode(const uint8_t *mac, uint32_t now) {
  int i = nodeIndex(mac);
  if (i >= 0) return i;
  if (s_nNodes == CameraLink::kMaxNodes) { // replace the longest-silent node that is not in use
    int old = -1;
    for (int k = 0; k < s_nNodes; ++k)
      if (k != s_active && !s_nodes[k].linked && (old < 0 || s_nodes[k].lastHeard < s_nodes[old].lastHeard)) old = k;
    if (old < 0) return -1;
    i = old;
  } else {
    i = s_nNodes++;
  }
  Node &n = s_nodes[i];
  memset(&n, 0, sizeof(n));
  memcpy(n.mac, mac, 6);
  n.lastHeard = now;
  int t = trustedIndex(mac);
  if (t >= 0) memcpy(n.name, s_trusted[t].name, sizeof(n.name));
  return i;
}

// ------------------------------------------------------------ transmit
void myNick(char out[kNameLen + 1]) {
  SysSettings s = Settings::get();
  memset(out, 0, kNameLen + 1);
  strlcpy(out, s.nick, kNameLen + 1);
}

void sendBeat(Node &n, uint32_t now) {
  Beat b{};
  b.state = (s_viewing && s_active >= 0 && &s_nodes[s_active] == &n) ? 1 : 0;
  b.channel = homeChannel();
  uint8_t pkt[kCtrlMax];
  size_t len = encodeBeat(b, pkt, sizeof(pkt));
  if (len) esp_now_send(n.mac, pkt, len); // an encrypted peer
  n.lastBeat = now;
}

void sendCmd(const uint8_t *mac, CmdId id, uint8_t a0, uint8_t a1, uint16_t *seqOut = nullptr) {
  Cmd c{++s_seq, (uint8_t)id, a0, a1};
  if (seqOut) *seqOut = c.seq;
  uint8_t pkt[kCtrlMax];
  size_t len = encodeCmd(c, pkt, sizeof(pkt));
  if (len) esp_now_send(mac, pkt, len);
}

void sendHere(const Node &n) {
  Here h{};
  memcpy(h.target, n.mac, 6);
  memcpy(h.mac, s_mac, 6);
  myNick(h.nick);
  h.channel = homeChannel();
  h.trusted = trustedIndex(n.mac) >= 0 ? 1 : 0;
  uint8_t pkt[kCtrlMax];
  size_t len = encodeHere(h, pkt, sizeof(pkt));
  if (len) EspNowHub::send(kBcast, pkt, len);
}

void sendFrameAck(const uint8_t *mac, uint16_t id, bool ok, bool slow, uint32_t busyMs) {
  FrameAck a{id, (uint8_t)(ok ? 1 : 0), (uint8_t)(slow ? AckHint::SlowDown : AckHint::None),
             (uint16_t)(busyMs > 0xFFFF ? 0xFFFF : busyMs)};
  uint8_t pkt[kCtrlMax];
  size_t len = encodeFrameAck(a, pkt, sizeof(pkt));
  if (len) esp_now_send(mac, pkt, len);
}

void sendPairReq() {
  PairReq p{};
  memcpy(p.target, s_pair.mac, 6);
  memcpy(p.mac, s_mac, 6);
  myNick(p.nick);
  memcpy(p.pub, s_pair.pub, kPubLen);
  uint8_t pkt[kCtrlMax];
  size_t len = encodePairReq(p, pkt, sizeof(pkt));
  if (len) EspNowHub::send(kBcast, pkt, len);
  s_pair.lastTx = millis();
  ++s_pair.tries;
}

// ------------------------------------------------------------ state
void publish(bool force) {
  static uint8_t lastState = 0xFF;
  static uint32_t lastSig = 0;
  uint32_t now = millis();
  State st = State::Idle;
  bool anyLinked = false;
  uint32_t sig = 0;
  lock();
  for (int i = 0; i < s_nNodes; ++i) {
    const Node &n = s_nodes[i];
    bool nearby = now - n.lastHeard < kNearbyMs;
    anyLinked |= n.linked;
    sig = sig * 31 + (uint32_t)(n.mac[5] | (nearby << 8) | (n.linked << 9) | (n.busy << 10) | ((n.caps & kCapPairing) << 8));
  }
  sig = sig * 31 + (uint32_t)s_nTrusted * 7 + (uint32_t)(s_active + 1);
  if (!s_viewing) st = State::Idle;
  else if (s_pair.active) st = State::Pairing;
  else if (s_active >= 0 && s_busy) st = State::Busy;
  else if (s_active >= 0 && s_streamOn && s_lastFrameAt && now - s_lastFrameAt < kFrameStaleMs) st = State::Connected;
  else if (s_active >= 0 || anyLinked) st = State::Connecting;
  else {
    bool trustedNearby = false;
    for (int i = 0; i < s_nNodes; ++i)
      trustedNearby |= trustedIndex(s_nodes[i].mac) >= 0 && now - s_nodes[i].lastHeard < kNearbyMs;
    st = trustedNearby ? State::Connecting : now - s_viewStart < kSearchMs ? State::Searching : State::NoNodes;
  }
  unlock();
  s_state = (uint8_t)st;
  SystemState::update([anyLinked](SystemStateData &d) { d.camConnected = anyLinked; });
  if (force || (uint8_t)st != lastState || sig != lastSig) {
    lastState = (uint8_t)st;
    lastSig = sig;
    EventBus::postUi(EventType::CamState, (int32_t)st);
  }
}

void chooseActive() {
  // the preferred node if it is linked, otherwise any linked paired node
  int pick = -1;
  lock();
  for (int i = 0; i < s_nNodes; ++i) {
    if (!s_nodes[i].linked || trustedIndex(s_nodes[i].mac) < 0) continue;
    if (s_havePref && macEq(s_nodes[i].mac, s_pref)) {
      pick = i;
      break;
    }
    if (pick < 0) pick = i;
  }
  if (pick != s_active) {
    s_active = pick;
    s_streamOn = false;
    s_busy = false;
    s_lastStartTx = 0;
    s_asm.reset();
  }
  unlock();
}

// ------------------------------------------------------------ video recording (camera task)
constexpr uint32_t kRecIdleStopMs = 5000; // no frame this long: save what there is
constexpr uint32_t kRecMaxFrames = 36000; // an hour at 10 fps
constexpr uint32_t kRecIdxStart = 1024;
constexpr size_t kRecVbuf = 32 * 1024;    // SD writes in large blocks

struct Rec {
  FILE *f = nullptr;
  char *vbuf = nullptr;
  uint32_t *idx = nullptr; // per frame: offset from 'movi', JPEG length
  uint32_t idxCap = 0;
  oslogic::AviInfo info = {};
  uint8_t res = 0;
  uint32_t startMs = 0, firstMs = 0, lastMs = 0;
  char path[96] = "";
};
Rec s_rec;
std::atomic<bool> s_recOn{false};
std::atomic<uint32_t> s_recStart{0};

void recPost(int32_t state, uint32_t ms, const char *text) {
  UiEvent ev;
  ev.type = EventType::CamRecord;
  ev.i0 = state;
  ev.i1 = (int32_t)ms;
  ev.payload = text ? EventBus::dupString(text) : nullptr;
  EventBus::postUi(ev);
}

bool recWrite(const void *p, size_t n) {
  Storage::lock();
  bool ok = fwrite(p, 1, n, s_rec.f) == n;
  Storage::unlock();
  return ok;
}

void recRelease() {
  heap_caps_free(s_rec.vbuf);
  heap_caps_free(s_rec.idx);
  s_rec = Rec{};
  s_recOn = false;
}

void recStart(uint32_t now) {
  if (s_rec.f) return;
  if (!Storage::sdMounted()) {
    recPost(-1, 0, "Insert an SD card to record video");
    return;
  }
  if (s_active < 0 || !s_viewing || !s_streamOn) {
    recPost(-1, 0, "Connect a camera node first");
    return;
  }
  const char *dir = SD_ROOT "/videos";
  Storage::mkdirs(dir);
  char name[40];
  time_t t = time(nullptr);
  struct tm tmv;
  localtime_r(&t, &tmv);
  if (tmv.tm_year >= 120) strftime(name, sizeof(name), "cam_%Y%m%d_%H%M%S.avi", &tmv);
  else snprintf(name, sizeof(name), "cam_%lu.avi", (unsigned long)now);
  Storage::joinPath(s_rec.path, sizeof(s_rec.path), dir, name);
  s_rec.idx = static_cast<uint32_t *>(heap_caps_malloc(sizeof(uint32_t) * 2 * kRecIdxStart, MALLOC_CAP_SPIRAM));
  s_rec.idxCap = kRecIdxStart;
  s_rec.vbuf = static_cast<char *>(heap_caps_malloc(kRecVbuf, MALLOC_CAP_SPIRAM));
  if (s_rec.idx && s_rec.vbuf) {
    Storage::lock();
    s_rec.f = fopen(s_rec.path, "wb");
    if (s_rec.f) setvbuf(s_rec.f, s_rec.vbuf, _IOFBF, kRecVbuf);
    Storage::unlock();
  }
  uint8_t hdr[oslogic::kAviHeaderSize];
  bool ok = s_rec.f && oslogic::aviHeader(s_rec.info, hdr, sizeof(hdr)) && recWrite(hdr, sizeof(hdr));
  if (!ok) {
    if (s_rec.f) {
      Storage::lock();
      fclose(s_rec.f);
      Storage::unlock();
      Storage::remove(s_rec.path);
    }
    recRelease();
    recPost(-1, 0, "The video file could not be created");
    return;
  }
  s_rec.startMs = now;
  s_recStart = now;
  s_recOn = true;
  Log::printf("camera: recording to %s\n", s_rec.path);
  recPost(1, 0, s_rec.path);
}

// failure: why the clip ended early (nullptr = a normal stop)
void recStop(uint32_t now, const char *failure) {
  if (!s_rec.f) return;
  oslogic::AviInfo &in = s_rec.info;
  bool ok = in.frames > 0;
  if (ok) {
    uint32_t span = s_rec.lastMs - s_rec.firstMs;
    in.usPerFrame = in.frames > 1 ? (uint32_t)((uint64_t)span * 1000u / (in.frames - 1)) : 100000;
    if (in.usPerFrame < 1000) in.usPerFrame = 1000;
    // the index goes right after the last whole frame (a failed write may have left part of one)
    Storage::lock();
    ok = fflush(s_rec.f) == 0 && fseek(s_rec.f, (long)(oslogic::kAviHeaderSize + in.moviBytes), SEEK_SET) == 0;
    Storage::unlock();
    uint8_t buf[oslogic::kAviIndexEntry * 32];
    oslogic::aviIndexHeader(in.frames, buf);
    ok = ok && recWrite(buf, 8);
    for (uint32_t i = 0; ok && i < in.frames;) {
      uint32_t n = 0;
      for (; n < 32 && i < in.frames; ++n, ++i)
        oslogic::aviIndexEntry(s_rec.idx[2 * i], s_rec.idx[2 * i + 1], buf + n * oslogic::kAviIndexEntry);
      ok = recWrite(buf, n * oslogic::kAviIndexEntry);
    }
    uint8_t hdr[oslogic::kAviHeaderSize];
    Storage::lock();
    ok = ok && fflush(s_rec.f) == 0 && fseek(s_rec.f, 0, SEEK_SET) == 0;
    Storage::unlock();
    ok = ok && oslogic::aviHeader(in, hdr, sizeof(hdr)) && recWrite(hdr, sizeof(hdr));
  }
  Storage::lock();
  ok = fclose(s_rec.f) == 0 && ok;
  Storage::unlock();
  uint32_t ms = in.frames ? s_rec.lastMs - s_rec.firstMs : now - s_rec.startMs;
  if (!in.frames) {
    Storage::remove(s_rec.path);
    recPost(-1, 0, failure ? failure : "No frames arrived from the camera");
  } else if (!ok) {
    recPost(-1, ms, failure ? failure : "The video could not be saved");
  } else {
    Log::printf("camera: video %s (%lu frames, %lu ms)%s%s\n", s_rec.path, (unsigned long)in.frames,
                (unsigned long)ms, failure ? ": " : "", failure ? failure : "");
    recPost(0, ms, s_rec.path);
  }
  recRelease();
}

void recFrame(const uint8_t *jpg, size_t len, uint8_t res, uint32_t now) {
  if (!s_rec.f || !len) return;
  oslogic::AviInfo &in = s_rec.info;
  if (!in.frames) {
    s_rec.res = res;
    in.width = (uint16_t)resWidth((Res)res);
    in.height = (uint16_t)resHeight((Res)res);
    s_rec.firstMs = now;
  } else if (res != s_rec.res) {
    recStop(now, nullptr); // one clip has one picture size
    return;
  }
  uint32_t bytes = oslogic::aviFrameBytes((uint32_t)len);
  if (in.frames >= kRecMaxFrames || in.moviBytes + bytes > oslogic::kAviMaxMovi) {
    recStop(now, nullptr);
    return;
  }
  if (in.frames >= s_rec.idxCap) {
    uint32_t cap = s_rec.idxCap * 2;
    auto *grown = static_cast<uint32_t *>(heap_caps_realloc(s_rec.idx, sizeof(uint32_t) * 2 * cap, MALLOC_CAP_SPIRAM));
    if (!grown) {
      recStop(now, "Out of memory");
      return;
    }
    s_rec.idx = grown;
    s_rec.idxCap = cap;
  }
  uint8_t ch[oslogic::kAviChunkHeader];
  oslogic::aviFrameHeader((uint32_t)len, ch);
  static const uint8_t kPad = 0;
  if (!recWrite(ch, sizeof(ch)) || !recWrite(jpg, len) || ((len & 1) && !recWrite(&kPad, 1))) {
    recStop(now, "The SD card is full or was removed");
    return;
  }
  s_rec.idx[2 * in.frames] = 4 + in.moviBytes;
  s_rec.idx[2 * in.frames + 1] = (uint32_t)len;
  in.moviBytes += bytes;
  if (len > in.maxFrame) in.maxFrame = (uint32_t)len;
  ++in.frames;
  s_rec.lastMs = now;
}

void stopStream() {
  recStop(millis(), nullptr);
  if (s_active >= 0 && s_streamOn) sendCmd(s_nodes[s_active].mac, CmdId::Stop, 0, 0);
  s_streamOn = false;
  s_busy = false;
  s_snapPending = false;
  s_asm.reset();
}

// ------------------------------------------------------------ frames
struct JpegIo {
  const uint8_t *data;
  size_t len;
  size_t pos;
  uint8_t *out; // RGB565, high byte first (LV_COLOR_16_SWAP)
  int w, h;     // output size after scaling
};

size_t jpegIn(JDEC *jd, uint8_t *buf, size_t n) {
  auto *io = static_cast<JpegIo *>(jd->device);
  size_t left = io->len - io->pos;
  if (n > left) n = left;
  if (buf) memcpy(buf, io->data + io->pos, n);
  io->pos += n;
  return n;
}

int jpegOut(JDEC *jd, void *bitmap, JRECT *r) {
  auto *io = static_cast<JpegIo *>(jd->device);
  const uint8_t *s = static_cast<const uint8_t *>(bitmap); // RGB888 (JD_FORMAT 0)
  int bw = r->right - r->left + 1;
  int n = bw;
  if (r->left + n > io->w) n = io->w - r->left;
  for (int y = r->top; y <= r->bottom && y < io->h; ++y) {
    uint8_t *d = io->out + ((size_t)y * (size_t)io->w + r->left) * 2;
    for (int x = 0; x < n; ++x) {
      const uint8_t *p = s + x * 3;
      uint16_t c = (uint16_t)((p[0] & 0xF8) << 8 | (p[1] & 0xFC) << 3 | p[2] >> 3);
      d[x * 2] = (uint8_t)(c >> 8);
      d[x * 2 + 1] = (uint8_t)c;
    }
    s += (size_t)bw * 3;
  }
  return 1;
}

// Decodes a baseline JPEG to RGB565 (high byte first) at 1/2^scale size
// (scale 0..3). w and h are the output size.
// work: a kJpegWork area that only this caller uses.
bool decodeTo(const uint8_t *jpg, size_t len, uint8_t *out, size_t cap, uint8_t scale, uint8_t *work, int &w, int &h) {
  if (!jpg || len < 4 || scale > 3 || !work) return false;
  JDEC jd;
  JpegIo io{jpg, len, 0, out, 0, 0};
  if (jd_prepare(&jd, jpegIn, work, kJpegWork, &io) != JDR_OK) return false;
  io.w = (jd.width + (1 << scale) - 1) >> scale;
  io.h = (jd.height + (1 << scale) - 1) >> scale;
  if (io.w <= 0 || io.h <= 0 || (size_t)io.w * (size_t)io.h * 2 > cap) return false;
  if (jd_decomp(&jd, jpegOut, scale) != JDR_OK) return false;
  w = io.w;
  h = io.h;
  return true;
}

void scanQr(const uint16_t *px, int w, int h, uint32_t now) {
  if (!s_gray || !s_qrWork) return;
  int n = w * h;
  for (int i = 0; i < n; ++i) {
    uint16_t c = px[i];
    c = (uint16_t)(c >> 8 | c << 8); // stored high byte first
    uint32_t r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    s_gray[i] = (uint8_t)((r * 8 * 77 + g * 4 * 150 + b * 8 * 29) >> 8);
  }
  oslogic::QrResult res;
  if (!oslogic::qrDecode(s_gray, w, h, s_qrWork, s_qrWorkLen, res) || !res.len) return;
  if (!strncmp(res.text, s_lastQr, sizeof(s_lastQr) - 1) && now - s_lastQrAt < 4000) {
    s_lastQrAt = now;
    return;
  }
  strlcpy(s_lastQr, res.text, sizeof(s_lastQr));
  s_lastQrAt = now;
  UiEvent ev;
  ev.type = EventType::CamQr;
  ev.payload = EventBus::dupString(res.text);
  if (ev.payload) EventBus::postUi(ev);
}

// Decoder task: decodes the frame queueFrame copied into s_decBuf into the
// screen buffer the UI is not showing, and scans it for QR codes.
void decodeTask(void *) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    uint32_t t0 = millis();
    bool shown = false;
    if (!s_uiPending) { // otherwise the UI has not drawn the previous frame yet
      int idx = 1 - s_shown;
      int w = 0, h = 0;
      if (decodeTo(s_decBuf, s_decLen, reinterpret_cast<uint8_t *>(s_fb[idx]),
                   (size_t)CameraLink::kFrameW * CameraLink::kFrameH * 2, s_decScale, s_decWork, w, h)) {
        s_uiPending = true;
        if (EventBus::postUi(EventType::CamFrame, idx, w | h << 16)) {
          shown = true;
          ++s_framesShown;
          if (s_qr && (++s_qrFrame % 3) == 0) scanQr(s_fb[idx], w, h, millis());
        } else {
          s_uiPending = false;
        }
      }
    }
    if (!shown) ++s_dropped;
    s_decMs = millis() - t0;
    s_decBusy = false;
  }
}

// A stream frame is complete: hand it to the decoder if it is free and ack at
// once, so the node sends the next frame while this one is decoded. A frame
// the decoder has no time for is still recorded; the slow-down hint asks the
// node for fewer frames only when nothing is recording them.
void queueFrame(const Node &n, uint32_t now) {
  bool queued = false;
  if (!s_decBusy && s_decTask && s_asm.length() <= kDecodeCap) {
    memcpy(s_decBuf, s_asm.data(), s_asm.length());
    s_decLen = s_asm.length();
    s_decScale = s_asm.res() == (uint8_t)Res::Vga ? 1 : 0; // 640x480 is shown at 320x240
    s_decBusy = true;
    xTaskNotifyGive(s_decTask);
    queued = true;
  } else {
    ++s_dropped;
  }
  s_lastFrameAt = now;
  sendFrameAck(n.mac, s_asm.frameId(), true, !queued && !s_rec.f, s_decMs);
}

void saveSnapshot(const uint8_t *jpg, size_t len) {
  const char *dir = Storage::sdMounted() ? SD_ROOT "/photos" : FS_ROOT "/photos";
  Storage::mkdirs(dir);
  char name[40];
  time_t t = time(nullptr);
  struct tm tmv;
  localtime_r(&t, &tmv);
  if (tmv.tm_year >= 120) strftime(name, sizeof(name), "cam_%Y%m%d_%H%M%S.jpg", &tmv);
  else snprintf(name, sizeof(name), "cam_%lu.jpg", (unsigned long)millis());
  auto *snap = static_cast<CameraLink::Snapshot *>(EventBus::alloc(sizeof(CameraLink::Snapshot)));
  if (!snap) {
    EventBus::postUi(EventType::CamSnapshot, 0);
    return;
  }
  Storage::joinPath(snap->path, sizeof(snap->path), dir, name);
  if (!Storage::writeAtomic(snap->path, jpg, len)) {
    heap_caps_free(snap);
    EventBus::postUi(EventType::CamSnapshot, 0);
    return;
  }
  int w = 0, h = 0;
  uint8_t res = s_asm.res();
  uint8_t sc = res == (uint8_t)Res::Qqvga ? 1 : res == (uint8_t)Res::Vga ? 3 : 2; // 80x60 thumbnail
  if (decodeTo(jpg, len, reinterpret_cast<uint8_t *>(snap->px), sizeof(snap->px), sc, s_jpegWork, w, h)) {
    snap->w = (uint16_t)w;
    snap->h = (uint16_t)h;
  }
  Log::printf("camera: snapshot %s (%u bytes)\n", snap->path, (unsigned)len);
  UiEvent ev;
  ev.type = EventType::CamSnapshot;
  ev.i0 = 1;
  ev.payload = snap;
  EventBus::postUi(ev);
}

// ------------------------------------------------------------ lossless photos
struct RawJob {
  uint8_t *px;  // the sensor's pixels (2 bytes each)
  uint8_t res;  // Res
  bool yuv;     // YUV 4:2:2, else RGB565 high byte first
};

void rawFailed(const char *why) {
  Log::printf("camera: lossless photo failed: %s\n", why);
  EventBus::postUi(EventType::CamSnapshot, 0);
}

// Worker task: RGB888, PNG (lodepng), file, thumbnail. Seconds of work, so it
// runs apart from the camera task and the stream goes on meanwhile.
void rawSaveTask(void *arg) {
  RawJob *job = static_cast<RawJob *>(arg);
  uint32_t t0 = millis();
  int w = resWidth((Res)job->res), h = resHeight((Res)job->res);
  auto *rgb = static_cast<uint8_t *>(heap_caps_malloc((size_t)w * h * 3, MALLOC_CAP_SPIRAM));
  auto *snap = static_cast<CameraLink::Snapshot *>(EventBus::alloc(sizeof(CameraLink::Snapshot)));
  unsigned char *png = nullptr;
  size_t pngLen = 0;
  bool ok = rgb && snap;
  if (ok) {
    if (job->yuv) oslogic::yuyvToRgb888(job->px, w, h, rgb);
    else oslogic::rgb565beToRgb888(job->px, w, h, rgb);
    heap_caps_free(job->px);
    job->px = nullptr;
    LodePNGState st;
    lodepng_state_init(&st);
    st.info_raw.colortype = LCT_RGB;
    st.info_raw.bitdepth = 8;
    st.info_png.color.colortype = LCT_RGB;
    st.info_png.color.bitdepth = 8;
    st.encoder.auto_convert = 0;
    st.encoder.zlibsettings.lazymatching = 0; // a little larger, noticeably faster
    unsigned err = lodepng_encode(&png, &pngLen, rgb, (unsigned)w, (unsigned)h, &st);
    lodepng_state_cleanup(&st);
    ok = err == 0 && png && pngLen;
    if (!ok) Log::printf("camera: PNG encoder: %s\n", lodepng_error_text(err));
  }
  if (ok) {
    const char *dir = Storage::sdMounted() ? SD_ROOT "/photos" : FS_ROOT "/photos";
    Storage::mkdirs(dir);
    char name[40];
    time_t t = time(nullptr);
    struct tm tmv;
    localtime_r(&t, &tmv);
    if (tmv.tm_year >= 120) strftime(name, sizeof(name), "cam_%Y%m%d_%H%M%S.png", &tmv);
    else snprintf(name, sizeof(name), "cam_%lu.png", (unsigned long)millis());
    Storage::joinPath(snap->path, sizeof(snap->path), dir, name);
    ok = Storage::writeAtomic(snap->path, png, pngLen);
  }
  if (ok) {
    int f = w / CameraLink::kThumbW;
    oslogic::rgb888Thumb(rgb, w, h, f, reinterpret_cast<uint8_t *>(snap->px));
    snap->w = (uint16_t)(w / f);
    snap->h = (uint16_t)(h / f);
    Log::printf("camera: lossless photo %s (%dx%d, %u bytes, %lu ms)\n", snap->path, w, h, (unsigned)pngLen,
                (unsigned long)(millis() - t0));
    UiEvent ev;
    ev.type = EventType::CamSnapshot;
    ev.i0 = 1;
    ev.payload = snap;
    EventBus::postUi(ev);
  } else {
    heap_caps_free(snap);
    rawFailed(rgb ? "not saved (SD card full or missing?)" : "not enough memory");
  }
  if (png) lv_mem_free(png); // lodepng allocates with lv_mem_alloc
  heap_caps_free(rgb);
  heap_caps_free(job->px);
  heap_caps_free(job);
  s_saving = false;
  vTaskDelete(nullptr);
}

void saveRaw(const uint8_t *px, size_t len, uint8_t res, bool yuv) {
  if (!validRes(res) || len != rawFrameLen((Res)res)) return rawFailed("unexpected frame size");
  auto *job = static_cast<RawJob *>(heap_caps_malloc(sizeof(RawJob), MALLOC_CAP_SPIRAM));
  uint8_t *copy = static_cast<uint8_t *>(heap_caps_malloc(len, MALLOC_CAP_SPIRAM));
  if (!job || !copy) {
    heap_caps_free(job);
    heap_caps_free(copy);
    return rawFailed("not enough memory");
  }
  memcpy(copy, px, len);
  *job = RawJob{copy, res, yuv};
  s_saving = true;
  if (xTaskCreatePinnedToCore(rawSaveTask, "campng", 12 * 1024, job, 1, nullptr, 1) != pdPASS) {
    s_saving = false;
    heap_caps_free(copy);
    heap_caps_free(job);
    rawFailed("no task");
  }
}

void onChunk(Node &n, const uint8_t *data, size_t len, uint32_t now) {
  ChunkHdr h;
  const uint8_t *payload = nullptr;
  size_t pn = 0;
  if (decodeChunk(data, len, h, payload, pn) != Decode::Ok) return;
  s_lastChunkAt = now;
  FrameAssembler::Add r = s_asm.add(h, payload, pn);
  if (r == FrameAssembler::Add::Accepted || r == FrameAssembler::Add::Complete) s_rxBytes += (uint32_t)pn;
  if (r == FrameAssembler::Add::Complete) {
    if (s_asm.snapshot()) {
      sendFrameAck(n.mac, s_asm.frameId(), true, false, 0);
      s_snapPending = false;
      if (s_asm.flags() & kChunkRaw)
        saveRaw(s_asm.data(), s_asm.length(), s_asm.res(), (s_asm.flags() & kChunkYuv) != 0);
      else
        saveSnapshot(s_asm.data(), s_asm.length());
    } else if (s_viewing) {
      recFrame(s_asm.data(), s_asm.length(), s_asm.res(), now); // every frame, even ones the screen skips
      queueFrame(n, now);
    }
  } else if (r == FrameAssembler::Add::Corrupt) {
    ++s_dropped;
    if (!s_asm.snapshot()) sendFrameAck(n.mac, h.frameId, false, false, 0);
  }
}

void framesTick(uint32_t now) {
  if (s_rec.f && now - (s_rec.info.frames ? s_rec.lastMs : s_rec.startMs) > kRecIdleStopMs)
    recStop(now, s_rec.info.frames ? "The camera stopped sending" : nullptr);
  if (s_active < 0) return;
  Node &n = s_nodes[s_active];
  if (s_asm.active() && now - s_lastChunkAt > kStallMs) {
    if (s_asm.snapshot()) {
      if (now - s_lastResendAt > kResendGapMs) {
        Resend rs{};
        rs.frameId = s_asm.frameId();
        rs.n = (uint8_t)s_asm.missing(rs.idx, kResendMax);
        uint8_t pkt[kCtrlMax];
        size_t len = encodeResend(rs, pkt, sizeof(pkt));
        if (len && rs.n) esp_now_send(n.mac, pkt, len);
        s_lastResendAt = now;
      }
    } else { // lost chunks: tell the node now instead of letting it time out
      sendFrameAck(n.mac, s_asm.frameId(), false, true, 0);
      ++s_dropped;
      s_asm.reset();
    }
  }
  if (s_snapPending && now - s_snapStarted > s_snapTimeout) {
    s_snapPending = false;
    EventBus::postUi(EventType::CamSnapshot, 0);
  }
  if (now - s_fpsWindowStart >= 2000) {
    uint32_t span = now - s_fpsWindowStart;
    float fps = (float)s_framesShown.exchange(0) * 1000.0f / (float)span;
    uint32_t kbps = (uint32_t)((uint64_t)s_rxBytes * 8u / span); // bits per ms = kbit/s
    s_rxBytes = 0;
    lock();
    s_stats.fps = fps;
    s_stats.rssi = n.rssi;
    s_stats.quality = n.quality;
    s_stats.nodeFps = n.fps;
    s_stats.rateMbps = n.rate;
    s_stats.kbps = kbps;
    s_stats.dropped = s_dropped;
    unlock();
    s_fpsWindowStart = now;
  }
}

// ------------------------------------------------------------ pairing
void startPairing(const uint8_t *mac) {
  if (s_pair.active) return;
  lock();
  bool known = trustedIndex(mac) >= 0;
  bool full = !known && s_nTrusted >= CameraLink::kMaxTrusted;
  int ni = nodeIndex(mac);
  char name[kNameLen + 1] = {0};
  strlcpy(name, ni >= 0 ? s_nodes[ni].name : "", sizeof(name));
  unlock();
  if (full) {
    EventBus::toast(ToastKind::Warning, "Forget a camera node first (6 at most)");
    return;
  }
  if (!CamCrypto::keypair(s_pair.priv, s_pair.pub)) {
    EventBus::toast(ToastKind::Error, "Pairing failed");
    return;
  }
  memcpy(s_pair.mac, mac, 6);
  strlcpy(s_pair.name, name[0] ? name : "Camera node", sizeof(s_pair.name));
  s_pair.tries = 0;
  s_pair.active = true;
  sendPairReq();
  publish(false);
}

void endPairing() {
  CamCrypto::wipe(s_pair.priv, sizeof(s_pair.priv));
  s_pair.active = false;
}

void onPairAck(const PairAck &a, uint32_t now) {
  if (!s_pair.active || !macEq(a.target, s_mac) || !macEq(a.mac, s_pair.mac)) return;
  char msg[64];
  switch ((PairStatus)a.status) {
  case PairStatus::Ok: break;
  case PairStatus::Closed:
    endPairing();
    EventBus::toast(ToastKind::Warning, "Press BOOT on the camera node, then try again");
    publish(false);
    return;
  case PairStatus::Full:
    endPairing();
    EventBus::toast(ToastKind::Warning, "The camera node already knows 4 devices");
    publish(false);
    return;
  default:
    endPairing();
    EventBus::toast(ToastKind::Error, "Pairing failed");
    publish(false);
    return;
  }
  uint8_t shared[32], key[kKeyLen], tag[kTagLen];
  bool ok = CamCrypto::shared(s_pair.priv, a.pub, shared);
  endPairing();
  if (ok) {
    deriveLinkKey(shared, s_mac, a.mac, key);
    confirmTag(key, tag);
    ok = memcmp(tag, a.tag, kTagLen) == 0;
  }
  CamCrypto::wipe(shared, sizeof(shared));
  if (!ok) {
    CamCrypto::wipe(key, sizeof(key));
    EventBus::toast(ToastKind::Error, "Pairing failed");
    publish(false);
    return;
  }
  lock();
  int t = trustedIndex(a.mac);
  if (t < 0 && s_nTrusted < CameraLink::kMaxTrusted) {
    t = s_nTrusted++;
    memset(&s_trusted[t], 0, sizeof(Stored));
  }
  if (t >= 0) {
    Stored &st = s_trusted[t];
    memcpy(st.mac, a.mac, 6);
    memcpy(st.key, key, kKeyLen);
    strlcpy(st.name, s_pair.name, sizeof(st.name));
    if (!s_havePref) {
      memcpy(s_pref, a.mac, 6);
      s_havePref = true;
    }
    saveTrusted();
  }
  int ni = addNode(a.mac, now);
  unlock();
  if (t >= 0) {
    EspNowHub::setEncryptedPeer(a.mac, key);
    snprintf(msg, sizeof(msg), "Paired with %s", s_pair.name);
    EventBus::toast(ToastKind::Success, msg);
    if (ni >= 0) sendBeat(s_nodes[ni], now);
  }
  CamCrypto::wipe(key, sizeof(key));
  publish(false);
}

void pairingTick(uint32_t now) {
  if (!s_pair.active || now - s_pair.lastTx < kPairRetryMs) return;
  if (s_pair.tries >= kPairTries) {
    endPairing();
    EventBus::toast(ToastKind::Warning, "The camera node did not answer");
    publish(false);
    return;
  }
  sendPairReq();
}

// ------------------------------------------------------------ receive
void onHello(const Rx &r, uint32_t now) {
  Hello h;
  if (decodeHello(r.data, r.len, h) != Decode::Ok || !macEq(h.mac, r.mac)) return;
  bool prompt = false;
  lock();
  int i = addNode(r.mac, now);
  if (i < 0) {
    unlock();
    return;
  }
  Node &n = s_nodes[i];
  memcpy(n.name, h.name, sizeof(n.name));
  n.rssi = r.rssi;
  n.caps = h.caps;
  n.busy = h.busy != 0;
  n.lastHeard = now;
  bool trusted = trustedIndex(n.mac) >= 0;
  bool reply = now - n.lastHere >= kHereGapMs;
  if (reply) n.lastHere = now;
  if (!trusted && (h.caps & kCapPairing) && !n.prompted && !s_pair.active) {
    n.prompted = true;
    prompt = true;
  }
  unlock();
  if (reply) {
    sendHere(n);
    if (trusted && !n.linked) sendBeat(n, now); // an acknowledged unicast tells the node it found us
  }
  if (prompt) {
    auto *p = static_cast<CameraLink::PairPrompt *>(EventBus::alloc(sizeof(CameraLink::PairPrompt)));
    if (p) {
      memcpy(p->mac, n.mac, 6);
      memcpy(p->name, n.name, sizeof(p->name));
      UiEvent ev;
      ev.type = EventType::CamPairPrompt;
      ev.payload = p;
      EventBus::postUi(ev);
    }
  }
}

void onLinked(Node &n, uint32_t now) {
  n.lastLinked = now;
  if (n.linked) return;
  n.linked = true;
  sendBeat(n, now);
  char msg[48];
  lock();
  snprintf(msg, sizeof(msg), "Camera connected: %s", displayName(n.mac, n.name));
  unlock();
  Log::printf("camera: %s\n", msg);
  EventBus::toast(ToastKind::Info, "Camera connected");
}

void handle(const Rx &r, uint32_t now) {
  Type t;
  if (peek(r.data, r.len, t) != Decode::Ok) return;
  if (t == Type::Hello) return onHello(r, now);
  if (t == Type::PairAck) {
    PairAck a;
    if (decodePairAck(r.data, r.len, a) == Decode::Ok && macEq(a.mac, r.mac)) onPairAck(a, now);
    return;
  }
  // everything else comes unicast from a paired node over its encrypted peer
  lock();
  bool trusted = trustedIndex(r.mac) >= 0;
  int i = trusted && r.unicast ? addNode(r.mac, now) : -1;
  unlock();
  if (i < 0) return;
  Node &n = s_nodes[i];
  n.lastHeard = now;
  n.rssi = r.rssi;
  onLinked(n, now);
  switch (t) {
  case Type::Beat: {
    Beat b;
    if (decodeBeat(r.data, r.len, b) != Decode::Ok) return;
    n.state = b.state;
    n.fps = b.fps;
    n.quality = b.quality;
    n.res = b.res;
    n.flags = b.flags;
    n.rate = b.rate;
    n.channel = b.channel;
    n.busy = (b.flags & 4) != 0;
    if (i == s_active) {
      if (!s_viewing && b.state == (uint8_t)NodeState::Streaming) sendCmd(n.mac, CmdId::Stop, 0, 0);
      if (s_streamOn && s_viewing && b.state == (uint8_t)NodeState::Idle && !s_snapPending) {
        s_streamOn = false; // the node restarted: ask again
        s_lastStartTx = 0;
      }
    }
    return;
  }
  case Type::CmdReply: {
    CmdReply c;
    if (decodeCmdReply(r.data, r.len, c) != Decode::Ok || i != s_active) return;
    if (c.seq == s_startSeq) {
      s_streamOn = c.status == (uint8_t)CmdStatus::Ok;
      s_busy = c.status == (uint8_t)CmdStatus::Busy;
      if (s_streamOn) {
        s_fpsWindowStart = now;
        s_framesShown = 0;
        s_rxBytes = 0;
      }
    } else if (c.seq == s_snapSeq && c.status != (uint8_t)CmdStatus::Ok && s_snapPending) {
      s_snapPending = false;
      EventBus::postUi(EventType::CamSnapshot, 0);
    }
    return;
  }
  case Type::Chunk:
    if (i == s_active) onChunk(n, r.data, r.len, now);
    return;
  default: return;
  }
}

// ------------------------------------------------------------ periodic
void linksTick(uint32_t now) {
  bool changed = false;
  for (int i = 0; i < s_nNodes; ++i) {
    Node &n = s_nodes[i];
    bool trusted;
    lock();
    trusted = trustedIndex(n.mac) >= 0;
    unlock();
    if (n.linked && now - n.lastLinked > kLinkTimeoutMs) {
      n.linked = false;
      changed = true;
      Log::printf("camera: link to %s lost\n", n.name);
    }
    // heartbeats keep the link (and tell the node our channel); probe paired nodes heard recently
    if (trusted && (n.linked || now - n.lastHeard < kNearbyMs) && now - n.lastBeat >= kHeartbeatMs) sendBeat(n, now);
  }
  if (s_dropPeerAt && (int32_t)(now - s_dropPeerAt) >= 0) {
    EspNowHub::removePeer(s_dropPeer);
    s_dropPeerAt = 0;
  }
  chooseActive();
  if (changed && s_active < 0) s_streamOn = false;
  // start the stream
  if (s_viewing && s_active >= 0 && !s_streamOn) {
    uint32_t gap = s_busy ? kBusyRetryMs : kStartRetryMs;
    if (!s_lastStartTx || now - s_lastStartTx >= gap) {
      Node &n = s_nodes[s_active];
      Options o = optionsCopy();
      sendCmd(n.mac, CmdId::SetFlip, (uint8_t)((o.vflip ? 1 : 0) | (o.mirror ? 2 : 0)), 0);
      sendCmd(n.mac, CmdId::SetRadio, (uint8_t)o.radio, 0);
      sendCmd(n.mac, CmdId::Start, (uint8_t)resOf(o.liveSize), qualityOf(o.liveQuality), &s_startSeq);
      s_lastStartTx = now;
    }
  }
}

void ensureQrBuffers(bool on) {
  if (on && !s_gray) {
    s_qrWorkLen = oslogic::qrWorkSize(CameraLink::kFrameW, CameraLink::kFrameH);
    s_gray = static_cast<uint8_t *>(heap_caps_malloc((size_t)CameraLink::kFrameW * CameraLink::kFrameH, MALLOC_CAP_SPIRAM));
    s_qrWork = static_cast<uint8_t *>(heap_caps_malloc(s_qrWorkLen, MALLOC_CAP_SPIRAM));
    if (!s_gray || !s_qrWork) on = false;
  }
  if (!on) {
    s_qr = false;
    for (int i = 0; i < 100 && s_decBusy; ++i) vTaskDelay(pdMS_TO_TICKS(5)); // the decoder may be scanning
    heap_caps_free(s_gray);
    heap_caps_free(s_qrWork);
    s_gray = s_qrWork = nullptr;
  }
}

void handleCmd(const UiCmd &c, uint32_t now) {
  switch (c.op) {
  case Op::View:
    if (c.a && !s_viewing) {
      s_viewing = true;
      s_viewStart = now;
      s_dropped = 0;
      s_lastFrameAt = 0;
      s_lastStartTx = 0;
      s_lastQr[0] = 0;
      s_uiPending = false; // a frame posted to an earlier viewer is never answered
      lock();
      s_stats = CameraLink::Stats{};
      unlock();
    } else if (!c.a && s_viewing) {
      stopStream();
      s_viewing = false;
      ensureQrBuffers(false);
    }
    break;
  case Op::Opts: {
    Options old = s_applied;
    const Options &o = c.opts;
    s_applied = o;
    lock();
    s_opts = o;
    unlock();
    saveOptions(o);
    if (s_active < 0) break;
    const uint8_t *mac = s_nodes[s_active].mac;
    if (o.vflip != old.vflip || o.mirror != old.mirror)
      sendCmd(mac, CmdId::SetFlip, (uint8_t)((o.vflip ? 1 : 0) | (o.mirror ? 2 : 0)), 0);
    if (o.radio != old.radio) sendCmd(mac, CmdId::SetRadio, (uint8_t)o.radio, 0);
    if (s_streamOn && o.liveSize != old.liveSize) sendCmd(mac, CmdId::SetRes, (uint8_t)resOf(o.liveSize), 0);
    if (s_streamOn && o.liveQuality != old.liveQuality) sendCmd(mac, CmdId::SetQuality, qualityOf(o.liveQuality), 0);
    break;
  }
  case Op::Qr: {
    bool on = c.a != 0 && s_viewing;
    if (on) ensureQrBuffers(true);
    s_qr = on && s_gray && s_qrWork;
    if (!on) ensureQrBuffers(false);
    s_lastQr[0] = 0;
    break;
  }
  case Op::Snap: {
    if (s_active < 0 || !s_viewing || s_snapPending || s_saving) {
      if (s_saving) EventBus::toast(ToastKind::Info, "Still saving the last photo");
      EventBus::postUi(EventType::CamSnapshot, 0);
      break;
    }
    Options o = optionsCopy();
    bool raw = o.photoFormat == CameraLink::PhotoFormat::Png;
    s_snapPending = true;
    s_snapStarted = now;
    s_snapTimeout = raw ? kRawSnapTimeoutMs : kSnapTimeoutMs;
    sendCmd(s_nodes[s_active].mac, CmdId::Snapshot, (uint8_t)resOf(o.photoSize),
            (uint8_t)(raw ? SnapFormat::Raw : SnapFormat::Jpeg), &s_snapSeq);
    break;
  }
  case Op::Rec:
    if (c.a) recStart(now);
    else recStop(now, nullptr);
    break;
  case Op::Connect: {
    lock();
    bool trusted = trustedIndex(c.mac) >= 0;
    if (trusted) {
      memcpy(s_pref, c.mac, 6);
      s_havePref = true;
      saveTrusted();
    }
    unlock();
    if (!trusted) {
      startPairing(c.mac);
    } else {
      stopStream();
      chooseActive();
    }
    break;
  }
  case Op::PairReply:
    if (c.a) startPairing(c.mac);
    break;
  case Op::Forget: {
    lock();
    int t = trustedIndex(c.mac);
    int ni = nodeIndex(c.mac);
    bool linked = ni >= 0 && s_nodes[ni].linked;
    unlock();
    if (t < 0) break;
    if (ni >= 0 && ni == s_active) stopStream();
    if (linked) { // tell the node; the peer (and its key) goes once the packet has left
      uint8_t pkt[kCtrlMax];
      size_t len = encodeForget(pkt, sizeof(pkt));
      if (len) esp_now_send(c.mac, pkt, len);
      if (s_dropPeerAt) EspNowHub::removePeer(s_dropPeer);
      memcpy(s_dropPeer, c.mac, 6);
      s_dropPeerAt = now + 300;
    } else {
      EspNowHub::removePeer(c.mac);
    }
    lock();
    t = trustedIndex(c.mac);
    if (t >= 0) {
      CamCrypto::wipe(s_trusted[t].key, kKeyLen);
      for (int k = t; k < s_nTrusted - 1; ++k) s_trusted[k] = s_trusted[k + 1];
      --s_nTrusted;
      memset(&s_trusted[s_nTrusted], 0, sizeof(Stored));
    }
    if (s_havePref && macEq(s_pref, c.mac)) s_havePref = false;
    if (ni >= 0) {
      s_nodes[ni].linked = false;
      s_nodes[ni].prompted = true; // no pairing prompt right after forgetting it
    }
    saveTrusted();
    unlock();
    chooseActive();
    break;
  }
  case Op::Rename: {
    lock();
    int t = trustedIndex(c.mac);
    if (t >= 0) {
      memcpy(s_trusted[t].alias, c.text, sizeof(s_trusted[t].alias));
      s_trusted[t].alias[kNameLen] = 0;
      saveTrusted();
    }
    unlock();
    break;
  }
  }
  publish(true);
}

void onEspNowRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  if (!s_rx || !info || len < (int)kHeaderLen || len > (int)kEspNowMax) return;
  Rx r;
  memcpy(r.mac, info->src_addr, 6);
  r.unicast = info->des_addr && !macEq(info->des_addr, kBcast);
  r.rssi = info->rx_ctrl ? (int8_t)info->rx_ctrl->rssi : (int8_t)-90;
  r.len = (uint16_t)len;
  memcpy(r.data, data, (size_t)len);
  xQueueSend(s_rx, &r, 0);
}

bool post(const UiCmd &c) { return s_cmd && xQueueSend(s_cmd, &c, pdMS_TO_TICKS(10)) == pdTRUE; }

void postSimple(Op op, uint8_t a, const uint8_t *mac = nullptr, const char *text = nullptr) {
  UiCmd c = {};
  c.op = op;
  c.a = a;
  if (mac) memcpy(c.mac, mac, 6);
  if (text) strlcpy(c.text, text, sizeof(c.text));
  post(c);
}
} // namespace

namespace CameraLink {

void begin() {
  s_mx = xSemaphoreCreateMutex();
  s_cmd = xQueueCreate(12, sizeof(UiCmd));
  // the receive queue holds a few dozen chunks: keep its storage in PSRAM
  static StaticQueue_t qs;
  auto *store = static_cast<uint8_t *>(heap_caps_malloc((size_t)kRxDepth * sizeof(Rx), MALLOC_CAP_SPIRAM));
  if (store) s_rx = xQueueCreateStatic(kRxDepth, sizeof(Rx), store, &qs);
  s_asmBuf = static_cast<uint8_t *>(heap_caps_malloc(kMaxFrameBytes, MALLOC_CAP_SPIRAM));
  for (auto &fb : s_fb)
    fb = static_cast<uint16_t *>(heap_caps_calloc((size_t)kFrameW * kFrameH, 2, MALLOC_CAP_SPIRAM));
  s_jpegWork = static_cast<uint8_t *>(heap_caps_malloc(kJpegWork, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  s_decWork = static_cast<uint8_t *>(heap_caps_malloc(kJpegWork, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  s_decBuf = static_cast<uint8_t *>(heap_caps_malloc(kDecodeCap, MALLOC_CAP_SPIRAM));
  if (!s_mx || !s_cmd || !s_rx || !s_asmBuf || !s_fb[0] || !s_fb[1] || !s_jpegWork || !s_decWork || !s_decBuf) {
    Log::printf("camera: not enough memory, camera nodes disabled\n");
    return;
  }
  s_asm.attach(s_asmBuf, kMaxFrameBytes);
  loadTrusted();
  s_applied = s_opts;
  // core 1, below the UI: decoding never holds up the radio side on core 0
  if (xTaskCreatePinnedToCore(decodeTask, "camdec", 6 * 1024, nullptr, 2, &s_decTask, 1) != pdPASS) s_decTask = nullptr;
  if (!EspNowHub::begin() || !EspNowHub::addHandler(kMagic0, kMagic1, &onEspNowRecv, nullptr)) {
    Log::printf("camera: ESP-NOW unavailable\n");
    return;
  }
  EspNowHub::myMac(s_mac);
  for (int i = 0; i < s_nTrusted; ++i) EspNowHub::setEncryptedPeer(s_trusted[i].mac, s_trusted[i].key);
  s_ok = true;
  Log::printf("camera: ready, %d paired node(s)\n", s_nTrusted);
}

void task(void *) {
  uint32_t lastTick = 0;
  for (;;) {
    if (!s_ok) {
      vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }
    Rx r;
    if (xQueueReceive(s_rx, &r, pdMS_TO_TICKS(20)) == pdTRUE) {
      uint32_t now = millis();
      handle(r, now);
      for (int i = 0; i < 32 && xQueueReceive(s_rx, &r, 0) == pdTRUE; ++i) handle(r, now);
    }
    UiCmd c;
    while (xQueueReceive(s_cmd, &c, 0) == pdTRUE) handleCmd(c, millis());
    uint32_t now = millis();
    framesTick(now);
    if (now - lastTick >= 100) {
      lastTick = now;
      pairingTick(now);
      linksTick(now);
      publish(false);
    }
  }
}

void setViewing(bool on) { postSimple(Op::View, on ? 1 : 0); }

Options options() {
  if (!s_mx) return s_opts;
  return optionsCopy();
}

void setOptions(const Options &o) {
  if (s_mx) { // shown at once by options(); the camera task saves and sends it
    lock();
    s_opts = o;
    unlock();
  }
  UiCmd c = {};
  c.op = Op::Opts;
  c.opts = o;
  post(c);
}
void setQrScan(bool on) { postSimple(Op::Qr, on ? 1 : 0); }
void snapshot() { postSimple(Op::Snap, 1); }
void record(bool on) { postSimple(Op::Rec, on ? 1 : 0); }
bool recording() { return s_recOn.load(); }
uint32_t recordingMs() { return s_recOn.load() ? millis() - s_recStart.load() : 0; }
State state() { return (State)s_state.load(); }

bool activeName(char out[17]) {
  out[0] = 0;
  if (!s_mx) return false;
  lock();
  int a = s_active;
  if (a >= 0) strlcpy(out, displayName(s_nodes[a].mac, s_nodes[a].name), 17);
  unlock();
  return a >= 0;
}

Stats stats() {
  Stats s = {};
  if (!s_mx) return s;
  lock();
  s = s_stats;
  unlock();
  return s;
}


const uint16_t *frameBuffer(int idx) { return (idx == 0 || idx == 1) ? s_fb[idx] : nullptr; }

void frameShown(int idx) {
  if (idx != 0 && idx != 1) return;
  s_shown = idx;
  s_uiPending = false;
}

int nodes(NodeInfo *out, int max) {
  if (!s_mx) return 0;
  uint32_t now = millis();
  int n = 0;
  lock();
  // paired nodes first (also those not heard), then other nearby ones
  for (int t = 0; t < s_nTrusted && n < max; ++t) {
    NodeInfo &o = out[n++];
    memset(&o, 0, sizeof(o));
    memcpy(o.mac, s_trusted[t].mac, 6);
    strlcpy(o.name, s_trusted[t].name, sizeof(o.name));
    strlcpy(o.alias, s_trusted[t].alias, sizeof(o.alias));
    o.trusted = true;
    o.rssi = -127;
    o.preferred = s_havePref && macEq(s_pref, o.mac);
    int i = nodeIndex(o.mac);
    if (i >= 0) {
      const Node &nd = s_nodes[i];
      if (nd.name[0]) strlcpy(o.name, nd.name, sizeof(o.name));
      o.rssi = nd.rssi;
      o.channel = nd.channel;
      o.nearby = now - nd.lastHeard < kNearbyMs;
      o.linked = nd.linked;
      o.busy = nd.busy;
    }
  }
  for (int i = 0; i < s_nNodes && n < max; ++i) {
    const Node &nd = s_nodes[i];
    if (trustedIndex(nd.mac) >= 0 || now - nd.lastHeard >= kNearbyMs) continue;
    NodeInfo &o = out[n++];
    memset(&o, 0, sizeof(o));
    memcpy(o.mac, nd.mac, 6);
    strlcpy(o.name, nd.name, sizeof(o.name));
    o.rssi = nd.rssi;
    o.channel = nd.channel;
    o.nearby = true;
    o.busy = nd.busy;
    o.pairable = (nd.caps & kCapPairing) != 0;
  }
  unlock();
  return n;
}

void connect(const uint8_t mac[6]) { postSimple(Op::Connect, 1, mac); }
void pairReply(const uint8_t mac[6], bool allow) { postSimple(Op::PairReply, allow ? 1 : 0, mac); }
void forget(const uint8_t mac[6]) { postSimple(Op::Forget, 1, mac); }
void rename(const uint8_t mac[6], const char *alias) { postSimple(Op::Rename, 1, mac, alias ? alias : ""); }

} // namespace CameraLink
