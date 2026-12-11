// PocketlumeOS camera node: an ESP32-S3 with an OV7670 that finds PocketlumeOS
// devices over ESP-NOW and streams JPEG frames to the one that asks.
//
// Tasks: loop() (Arduino task, core 1) runs discovery, pairing, commands and
// sending; the "enc" task (core 0) captures frames and encodes them to JPEG, so
// encoding the next frame overlaps sending the current one. The ESP-NOW
// callbacks only queue packets and count send results.
//
// Pixels: YUV 4:2:2 when the sensor driver offers it (8-bit brightness, no
// RGB565 banding, and the JPEG encoder needs no colour conversion), otherwise
// RGB565. The radio sends stream chunks at a rate chosen per RadioMode; in Auto
// it steps up while chunks get through and down when they start to fail.
//
// Protocol: lib/os_logic/include/os_logic/camproto.h (shared with PocketlumeOS).
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <atomic>
#include <esp_camera.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <string.h>

#include "CamCrypto.h"
#include "cam_pins.h"
#if !CAM_USE_HW_JPEG
#include "esp_jpeg_enc.h"
#endif
#include "os_logic/camproto.h"
#include "os_logic/pixels.h"

#ifndef CAM_PAIR_BUTTON
#define CAM_PAIR_BUTTON 0 // BOOT button; -1 = none
#endif

using namespace oslogic::cam;

namespace {
constexpr int kMaxTrusted = 4;   // encrypted ESP-NOW peers are limited (7 per chip)
constexpr int kMaxDevices = 8;
constexpr uint8_t kDefaultQuality = 60;
constexpr uint8_t kSnapshotQuality = 95;
constexpr uint32_t kSnapshotGiveUpMs = 30000; // a raw 640x480 frame needs a few seconds at 1 Mbit/s
constexpr uint32_t kPairWindowMs = 5 * 60 * 1000;
constexpr int kChunksInFlight = 6;
constexpr int kTxFifo = 24;
constexpr int kRxDepth = 24;

uint8_t maxFps(Res r) { return r == Res::Qqvga ? 30 : r == Res::Vga ? 15 : 25; }
#if CAM_USE_HW_JPEG
Res sensorRes(Res r) { return r; }
framesize_t frameSize(Res r) {
  return r == Res::Vga ? FRAMESIZE_VGA : (r == Res::Qqvga ? FRAMESIZE_QQVGA : FRAMESIZE_QVGA);
}
int hwJpegQuality(uint8_t q) {
  // OV2640/OV3660/OV5640 quality is inverted (4 = highest, 63 = lowest)
  int v = 63 - ((int)q * 55) / 100;
  if (v < 6) v = 6;
  if (v > 60) v = 60;
  return v;
}
#else
// The OV7670 driver's own 160x120 mode gives frames of the wrong length
// (30720 bytes, not 38400), which it then drops: 160x120 is captured at
// 320x240 and halved here (oslogic::halveYuyv / halveRgb565be).
Res sensorRes(Res r) { return r == Res::Qqvga ? Res::Qvga : r; }
framesize_t frameSize(Res r) { return r == Res::Vga ? FRAMESIZE_VGA : FRAMESIZE_QVGA; }
#endif

uint8_t *allocFrameBuf(size_t n) {
  uint8_t *p = static_cast<uint8_t *>(heap_caps_malloc(n, MALLOC_CAP_SPIRAM));
  return p ? p : static_cast<uint8_t *>(heap_caps_malloc(n, MALLOC_CAP_DEFAULT));
}

// Radio rates for stream chunks, slowest (longest range) first.
struct RateStep {
  wifi_phy_mode_t mode;
  wifi_phy_rate_t rate;
  uint8_t mbps;
};
const RateStep kRates[] = {
    {WIFI_PHY_MODE_11B, WIFI_PHY_RATE_1M_L, 1},       {WIFI_PHY_MODE_11G, WIFI_PHY_RATE_6M, 6},
    {WIFI_PHY_MODE_11G, WIFI_PHY_RATE_12M, 12},       {WIFI_PHY_MODE_11G, WIFI_PHY_RATE_24M, 24},
    {WIFI_PHY_MODE_HT20, WIFI_PHY_RATE_MCS3_LGI, 26}, {WIFI_PHY_MODE_HT20, WIFI_PHY_RATE_MCS5_LGI, 52},
    {WIFI_PHY_MODE_HT20, WIFI_PHY_RATE_MCS7_LGI, 65},
};
constexpr int kRateCount = sizeof(kRates) / sizeof(kRates[0]);
constexpr int kRateAutoStart = 4;   // 26 Mbit/s
constexpr int kRateWindow = 64;     // chunk results per decision
constexpr int kRateFailPct = 20;    // more failures than this: one step down
constexpr int kRateCleanWindows = 2; // windows without a failure before one step up
const uint8_t kBcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// esp_now_send_cb_t changed its first parameter in IDF 5.5; take it from the typedef
template <typename T> struct SendCbTraits;
template <typename A> struct SendCbTraits<void (*)(A, esp_now_send_status_t)> {
  using Arg = A;
};
using SendCbArg = SendCbTraits<esp_now_send_cb_t>::Arg;

// ------------------------------------------------------------ state
struct Trusted {
  uint8_t mac[6];
  uint8_t key[kKeyLen];
  char nick[kNameLen + 1];
};

struct Device {
  uint8_t mac[6];
  char nick[kNameLen + 1];
  uint32_t lastSeen;  // any packet
  uint32_t lastBeat;  // last Beat we sent
  int trusted;        // index into g_trusted, -1 = not paired
  bool linked;        // encrypted traffic from it in the last kLinkTimeoutMs
  bool viewing;       // its last Beat said it is showing our stream
};

struct Rx {
  uint8_t mac[6];
  uint8_t unicast;
  uint16_t len;
  uint8_t data[kEspNowMax];
};

enum class TxKind : uint8_t { Other, Chunk, Probe };
struct TxRec {
  TxKind kind;
  uint16_t idx; // chunk index, or device index for a probe
};

Trusted g_trusted[kMaxTrusted];
int g_nTrusted = 0;
Device g_dev[kMaxDevices];
int g_nDev = 0;
char g_name[kNameLen + 1] = {0};
uint8_t g_mac[6] = {0};
Preferences g_prefs;
ChannelScan g_scan;
RateControl g_rate;
QueueHandle_t g_rx = nullptr;
std::atomic<bool> g_cameraOk{false}; // the encoder clears it if a camera restart fails
uint32_t g_pairOpenUntil = 0;

// transmit bookkeeping: callbacks arrive in send order
portMUX_TYPE g_txMux = portMUX_INITIALIZER_UNLOCKED;
TxRec g_txFifo[kTxFifo];
int g_txHead = 0, g_txCount = 0;
volatile int g_chunksInFlight = 0;
uint16_t g_retry[kTxFifo];
volatile int g_retryCount = 0;
volatile int g_probeOk = -1; // device index whose probe was acknowledged
volatile uint16_t g_chunkResults = 0, g_chunkFails = 0; // since the last rate decision

// radio rate of the stream
RadioMode g_radioMode = RadioMode::Auto;
int g_rateIdx = kRateAutoStart;
int g_cleanWindows = 0;

// streaming
int g_viewer = -1;
bool g_streaming = false;
bool g_snapPending = false;
Res g_snapRes = Res::Vga;
bool g_snapRaw = false;
bool g_yuv = false; // the sensor delivers YUV 4:2:2 (else RGB565)
Res g_res = Res::Qvga;
uint8_t g_maxQ = kDefaultQuality;
std::atomic<bool> g_wantVflip{false}, g_wantMirror{false};
uint16_t g_frameId = 0;
uint32_t g_nextCaptureAt = 0;

struct OutFrame {
  uint8_t *jpg = nullptr;
  size_t len = 0;
  uint16_t id = 0;
  uint16_t count = 0;
  uint16_t next = 0;
  uint32_t crc = 0;
  Res res = Res::Qvga;
  bool snapshot = false;
  uint8_t flags = 0; // kChunk* bits
  bool sending = false;
  bool waitingAck = false;
  uint32_t firstTx = 0;
  uint32_t doneTx = 0;
  uint32_t started = 0;
  uint16_t resend[kResendMax];
  int resendN = 0;
  int resendPos = 0;
  int retries = 0;
} g_out;

// encoder task hand-off
struct EncJob {
  uint8_t quality;
  bool snapshot;
  bool raw; // copy the sensor's pixels instead of encoding them
  Res res;
};
QueueHandle_t g_encReq = nullptr;
std::atomic<bool> g_encBusy{false};
std::atomic<bool> g_encReady{false};
// Stream statistics, logged every 5 s: capture and encode times from the
// encoder task, send times (first chunk to ack) and ack hints from the loop.
std::atomic<uint32_t> g_statCapMs{0}, g_statEncMs{0}, g_statEncN{0};
uint32_t g_statSendMs = 0, g_statAcks = 0, g_statSlow = 0, g_statBad = 0, g_statAt = 0;
uint8_t *g_encBuf = nullptr;
size_t g_encLen = 0;
bool g_encSnapshot = false;
bool g_encRaw = false;
Res g_encRes = Res::Qvga;

// ------------------------------------------------------------ helpers
bool macEq(const uint8_t *a, const uint8_t *b) { return memcmp(a, b, 6) == 0; }

void macStr(const uint8_t *m, char out[18]) {
  snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
}

int findTrusted(const uint8_t *mac) {
  for (int i = 0; i < g_nTrusted; ++i)
    if (macEq(g_trusted[i].mac, mac)) return i;
  return -1;
}

int findDevice(const uint8_t *mac) {
  for (int i = 0; i < g_nDev; ++i)
    if (macEq(g_dev[i].mac, mac)) return i;
  return -1;
}

int addDevice(const uint8_t *mac, uint32_t now) {
  int i = findDevice(mac);
  if (i >= 0) return i;
  if (g_nDev == kMaxDevices) { // replace the device heard from least recently that is not the viewer
    int old = -1;
    for (int k = 0; k < g_nDev; ++k)
      if (k != g_viewer && (old < 0 || g_dev[k].lastSeen < g_dev[old].lastSeen)) old = k;
    if (old < 0) return -1;
    i = old;
  } else {
    i = g_nDev++;
  }
  Device &d = g_dev[i];
  memset(&d, 0, sizeof(d));
  memcpy(d.mac, mac, 6);
  d.lastSeen = now;
  d.trusted = findTrusted(mac);
  return i;
}

void saveTrusted() {
  g_prefs.putUChar("n", (uint8_t)g_nTrusted);
  g_prefs.putBytes("t", g_trusted, sizeof(g_trusted));
}

void loadTrusted() {
  g_nTrusted = g_prefs.getUChar("n", 0);
  if (g_nTrusted > kMaxTrusted || !g_prefs.isKey("t") ||
      g_prefs.getBytes("t", g_trusted, sizeof(g_trusted)) != sizeof(g_trusted)) {
    g_nTrusted = 0;
    memset(g_trusted, 0, sizeof(g_trusted));
  }
}

bool setPeer(const uint8_t *mac, const uint8_t *key) {
  esp_now_peer_info_t pi = {};
  memcpy(pi.peer_addr, mac, 6);
  pi.channel = 0; // follow the radio's channel
  pi.ifidx = WIFI_IF_STA;
  pi.encrypt = key != nullptr;
  if (key) memcpy(pi.lmk, key, kKeyLen);
  esp_err_t e = esp_now_is_peer_exist(mac) ? esp_now_mod_peer(&pi) : esp_now_add_peer(&pi);
  return e == ESP_OK;
}

// Radio rate for everything sent to this peer.
void setPeerRate(const uint8_t *mac, int idx) {
  if (idx < 0) idx = 0;
  if (idx >= kRateCount) idx = kRateCount - 1;
  esp_now_rate_config_t rc = {};
  rc.phymode = kRates[idx].mode;
  rc.rate = kRates[idx].rate;
  rc.ersu = false;
  rc.dcm = false;
  esp_err_t e = esp_now_set_peer_rate_config(mac, &rc);
  if (e != ESP_OK) Serial.printf("radio: rate %u Mbit/s not set (0x%x)\n", (unsigned)kRates[idx].mbps, (unsigned)e);
}

int rateForMode(RadioMode m) {
  return m == RadioMode::LongRange ? 0 : m == RadioMode::MaxSpeed ? kRateCount - 1 : kRateAutoStart;
}

// ------------------------------------------------------------ status LED
void led(uint8_t r, uint8_t g, uint8_t b) {
#if CAM_LED_PIN >= 0
#if CAM_LED_RGB
  static uint32_t last = 0xFFFFFFFF;
  uint32_t c = (uint32_t)r << 16 | (uint32_t)g << 8 | b;
  if (c == last) return;
  last = c;
  rgbLedWrite(CAM_LED_PIN, r, g, b);
#else
  bool on = (r | g | b) != 0;
  digitalWrite(CAM_LED_PIN, (on ^ (CAM_LED_ACTIVE_LOW != 0)) ? HIGH : LOW);
#endif
#else
  (void)r;
  (void)g;
  (void)b;
#endif
}

void ledTick(uint32_t now) {
  if (!g_cameraOk) { // camera missing: fast red blink
    led((now / 150) % 2 ? 24 : 0, 0, 0);
    return;
  }
  if (g_streaming || g_snapPending || g_out.jpg) {
    led(28, 0, 0);
    return;
  }
  bool linked = false;
  for (int i = 0; i < g_nDev; ++i) linked |= g_dev[i].linked;
  if (linked) led(0, 20, 0);
  else if (g_scan.state() == ChannelScan::State::Locked) led(0, 0, 10);
  else led(0, 0, (now % 1000) < 120 ? 24 : 0); // searching
}

// ------------------------------------------------------------ transmit
bool send(const uint8_t *mac, const uint8_t *pkt, size_t len, TxKind kind = TxKind::Other, uint16_t idx = 0) {
  if (!len) return false;
  portENTER_CRITICAL(&g_txMux);
  bool room = g_txCount < kTxFifo;
  portEXIT_CRITICAL(&g_txMux);
  if (!room) return false;
  if (esp_now_send(mac, pkt, len) != ESP_OK) return false;
  portENTER_CRITICAL(&g_txMux);
  g_txFifo[(g_txHead + g_txCount) % kTxFifo] = TxRec{kind, idx};
  ++g_txCount;
  if (kind == TxKind::Chunk) ++g_chunksInFlight;
  portEXIT_CRITICAL(&g_txMux);
  return true;
}

void onSent(SendCbArg, esp_now_send_status_t status) {
  portENTER_CRITICAL_ISR(&g_txMux);
  if (g_txCount > 0) {
    TxRec r = g_txFifo[g_txHead];
    g_txHead = (g_txHead + 1) % kTxFifo;
    --g_txCount;
    if (r.kind == TxKind::Chunk) {
      --g_chunksInFlight;
      ++g_chunkResults;
      if (status != ESP_NOW_SEND_SUCCESS) ++g_chunkFails;
      if (status != ESP_NOW_SEND_SUCCESS && g_retryCount < kTxFifo) g_retry[g_retryCount++] = r.idx;
    } else if (r.kind == TxKind::Probe && status == ESP_NOW_SEND_SUCCESS) {
      g_probeOk = r.idx; // a paired device acknowledged us on this channel
    }
  }
  portEXIT_CRITICAL_ISR(&g_txMux);
}

void onRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  if (!info || !data || len < (int)kHeaderLen || len > (int)kEspNowMax || data[0] != kMagic0 || data[1] != kMagic1)
    return;
  Rx r;
  memcpy(r.mac, info->src_addr, 6);
  r.len = (uint16_t)len;
  r.unicast = info->des_addr && !macEq(info->des_addr, kBcast);
  memcpy(r.data, data, (size_t)len);
  xQueueSend(g_rx, &r, 0);
}

void sendHello() {
  Hello h{};
  memcpy(h.name, g_name, sizeof(h.name));
  memcpy(h.mac, g_mac, 6);
  h.caps = g_cameraOk ? (kCapQvga | kCapQqvga | kCapVga | kCapJpeg | kCapRaw) : 0;
  if (g_nTrusted < kMaxTrusted && (g_nTrusted == 0 || (int32_t)(g_pairOpenUntil - millis()) > 0)) h.caps |= kCapPairing;
  h.busy = g_streaming ? 1 : 0;
  uint8_t pkt[kCtrlMax];
  send(kBcast, pkt, encodeHello(h, pkt, sizeof(pkt)));
}

void sendBeat(int di, uint32_t now, TxKind kind) {
  Device &d = g_dev[di];
  Beat b{};
  b.state = (uint8_t)(g_viewer == di && g_streaming ? NodeState::Streaming
                      : g_viewer == di && g_snapPending ? NodeState::Snapshot
                                                        : NodeState::Idle);
  b.channel = g_scan.channel();
  b.fps = g_streaming ? g_rate.fps() : 0;
  b.quality = g_rate.quality();
  b.res = (uint8_t)g_res;
  b.flags = (uint8_t)((g_wantVflip ? 1 : 0) | (g_wantMirror ? 2 : 0) | (g_viewer >= 0 && g_viewer != di ? 4 : 0));
  b.rate = g_viewer == di && g_streaming ? kRates[g_rateIdx].mbps : 0;
  uint8_t pkt[kCtrlMax];
  send(d.mac, pkt, encodeBeat(b, pkt, sizeof(pkt)), kind, (uint16_t)di);
  d.lastBeat = now;
}

void reply(int di, const Cmd &c, CmdStatus st) {
  CmdReply r{c.seq, c.id, (uint8_t)st};
  uint8_t pkt[kCtrlMax];
  send(g_dev[di].mac, pkt, encodeCmdReply(r, pkt, sizeof(pkt)));
}

// ------------------------------------------------------------ camera
// The driver checks every raw frame against the size it was started at and
// drops any other, so a size change restarts it (about a quarter of a second).
// The first start tries YUV 4:2:2 and keeps whichever format works.
bool cameraStart(Res r, bool first) {
  camera_config_t c = {};
  c.ledc_channel = LEDC_CHANNEL_0;
  c.ledc_timer = LEDC_TIMER_0;
  c.pin_d0 = CAM_PIN_D0;
  c.pin_d1 = CAM_PIN_D1;
  c.pin_d2 = CAM_PIN_D2;
  c.pin_d3 = CAM_PIN_D3;
  c.pin_d4 = CAM_PIN_D4;
  c.pin_d5 = CAM_PIN_D5;
  c.pin_d6 = CAM_PIN_D6;
  c.pin_d7 = CAM_PIN_D7;
  c.pin_xclk = CAM_PIN_XCLK;
  c.pin_pclk = CAM_PIN_PCLK;
  c.pin_vsync = CAM_PIN_VSYNC;
  c.pin_href = CAM_PIN_HREF;
  c.pin_sccb_sda = CAM_PIN_SIOD;
  c.pin_sccb_scl = CAM_PIN_SIOC;
  c.pin_pwdn = CAM_PIN_PWDN;
  c.pin_reset = CAM_PIN_RESET;
  c.xclk_freq_hz = CAM_XCLK_HZ;
#if CAM_USE_HW_JPEG
  c.pixel_format = PIXFORMAT_JPEG;
  c.frame_size = frameSize(r);
  c.jpeg_quality = hwJpegQuality(kDefaultQuality);
  c.fb_count = psramFound() ? 2 : 1;
  c.fb_location = psramFound() ? CAMERA_FB_IN_PSRAM : CAMERA_FB_IN_DRAM;
  c.grab_mode = CAMERA_GRAB_LATEST;
  if (!first) esp_camera_deinit();
  esp_err_t e = esp_camera_init(&c);
#else
  // The OV7670 has no JPEG engine: frames are encoded in software.
  c.pixel_format = first || g_yuv ? PIXFORMAT_YUV422 : PIXFORMAT_RGB565;
  c.frame_size = frameSize(r);
  c.fb_count = 2;
  c.fb_location = CAMERA_FB_IN_PSRAM;
  c.grab_mode = CAMERA_GRAB_LATEST;
  if (!first) esp_camera_deinit();
  esp_err_t e = esp_camera_init(&c);
  if (e != ESP_OK && first) {
    Serial.printf("camera: YUV 4:2:2 not available (0x%x), using RGB565\n", (unsigned)e);
    esp_camera_deinit();
    c.pixel_format = PIXFORMAT_RGB565;
    e = esp_camera_init(&c);
  }
#endif
  if (e != ESP_OK) {
    Serial.printf("camera: init at %dx%d failed (0x%x) - check the wiring in cam_pins.h\n", resWidth(r), resHeight(r),
                  (unsigned)e);
    return false;
  }
  g_yuv = c.pixel_format == PIXFORMAT_YUV422;
  sensor_t *s = esp_camera_sensor_get();
  if (s) {
    if (s->set_whitebal) s->set_whitebal(s, 1);
    if (s->set_awb_gain) s->set_awb_gain(s, 1);
    if (s->set_exposure_ctrl) s->set_exposure_ctrl(s, 1);
    if (s->set_gain_ctrl) s->set_gain_ctrl(s, 1);
    if (first)
      Serial.printf("camera: %s PID 0x%02X ready, %s\n", CAM_BOARD_NAME, (unsigned)s->id.PID,
                    CAM_USE_HW_JPEG ? "HW-JPEG" : (g_yuv ? "YUV 4:2:2" : "RGB565"));
  }
  return true;
}

bool cameraInit() { return cameraStart(Res::Qvga, true); }

#if !CAM_USE_HW_JPEG
// JPEG encoding with Espressif's esp_new_jpeg (lib/esp_new_jpeg):
// it takes the sensor's YUYV straight (no RGB step) and is several times
// faster than esp32-camera's frame2jpg on the ESP32-S3. Each frame opens its
// own encoder with that frame's quality (the rate control changes it often);
// opening is cheap next to the encode. The input must be 16-byte aligned on
// the ESP32-S3, so a frame that is not is copied first.
uint8_t *g_jpegAligned = nullptr; // used only by the encoder task
size_t g_jpegAlignedCap = 0;

bool encodeJpeg(const camera_fb_t &f, bool yuv, uint8_t quality, uint8_t *&out, size_t &outLen) {
  jpeg_enc_config_t c = {};
  c.width = (int)f.width;
  c.height = (int)f.height;
  c.src_type = yuv ? JPEG_PIXEL_FORMAT_YCbYCr : JPEG_PIXEL_FORMAT_RGB565_BE;
  c.subsampling = JPEG_SUBSAMPLE_420;
  c.quality = quality;
  c.rotate = JPEG_ROTATE_0D;
  c.task_enable = false; // the second task only helps RGB input
  const uint8_t *in = f.buf;
  if (reinterpret_cast<uintptr_t>(in) & 15u) {
    if (g_jpegAlignedCap < f.len) {
      if (g_jpegAligned) jpeg_free_align(g_jpegAligned);
      g_jpegAligned = static_cast<uint8_t *>(jpeg_calloc_align(f.len, 16));
      g_jpegAlignedCap = g_jpegAligned ? f.len : 0;
      if (!g_jpegAligned) return false;
    }
    memcpy(g_jpegAligned, f.buf, f.len);
    in = g_jpegAligned;
  }
  // a JPEG of a camera frame is far smaller than the 2-byte-per-pixel input
  size_t cap = f.len < 32768 ? 32768 : f.len;
  uint8_t *buf = static_cast<uint8_t *>(heap_caps_malloc(cap, MALLOC_CAP_SPIRAM));
  if (!buf) return false;
  jpeg_enc_handle_t h = nullptr;
  jpeg_error_t e = jpeg_enc_open(&c, &h);
  int n = 0;
  if (e == JPEG_ERR_OK) {
    e = jpeg_enc_process(h, in, (int)f.len, buf, (int)cap, &n);
    jpeg_enc_close(h);
  }
  if (e != JPEG_ERR_OK || n <= 0) {
    Serial.printf("jpeg: %dx%d encode failed (%d)\n", c.width, c.height, (int)e);
    free(buf);
    return false;
  }
  uint8_t *fit = static_cast<uint8_t *>(heap_caps_realloc(buf, (size_t)n, MALLOC_CAP_SPIRAM));
  out = fit ? fit : buf;
  outLen = (size_t)n;
  return true;
}
#endif

void encTask(void *) {
  Res cur = Res::Qvga; // cameraInit starts the sensor at 320x240
  bool vflip = false, mirror = false;
  int settle = 0; // frames to skip after a restart while exposure settles
#if CAM_USE_HW_JPEG
  int curHwQ = hwJpegQuality(kDefaultQuality);
#else
  uint8_t *halfBuf = nullptr; // 160x120 frames, made from 320x240 ones
#endif
  for (;;) {
    EncJob j;
    if (xQueueReceive(g_encReq, &j, portMAX_DELAY) != pdTRUE) continue;
    bool restarted = false;
    sensor_t *s = g_cameraOk ? esp_camera_sensor_get() : nullptr;
    if (sensorRes(j.res) != cur) {
      uint32_t t0 = millis();
#if CAM_USE_HW_JPEG
      if (s && s->set_framesize && s->set_framesize(s, frameSize(j.res)) == 0) {
        cur = j.res;
        settle = 2;
      } else
#endif
      {
        if (cameraStart(sensorRes(j.res), false)) {
          cur = sensorRes(j.res);
        } else if (!cameraStart(cur, false)) { // back to the size that worked
          g_cameraOk = false;
        }
        restarted = true;
        settle = 4;
      }
      s = g_cameraOk ? esp_camera_sensor_get() : nullptr;
      Serial.printf("camera: now %dx%d (%lu ms)\n", resWidth(cur), resHeight(cur), (unsigned long)(millis() - t0));
    }
    if (s && (restarted || vflip != g_wantVflip || mirror != g_wantMirror)) {
      vflip = g_wantVflip;
      mirror = g_wantMirror;
      if (s->set_vflip) s->set_vflip(s, vflip ? 1 : 0);
      if (s->set_hmirror) s->set_hmirror(s, mirror ? 1 : 0);
    }
#if CAM_USE_HW_JPEG
    int wantQ = hwJpegQuality(j.quality);
    if (s && s->set_quality && (restarted || wantQ != curHwQ)) {
      curHwQ = wantQ;
      s->set_quality(s, curHwQ);
    }
#endif
    uint32_t tCap = millis();
    camera_fb_t *fb = s ? esp_camera_fb_get() : nullptr;
    for (; settle > 0 && fb; --settle) {
      esp_camera_fb_return(fb);
      fb = esp_camera_fb_get();
    }
    uint32_t tEnc = millis();
    uint8_t *out = nullptr;
    size_t len = 0;
    Res outRes = sensorRes(j.res) == cur ? j.res : cur; // a failed restart keeps the old size
#if CAM_USE_HW_JPEG
    bool ok = fb && fb->format == PIXFORMAT_JPEG && fb->len > 0;
    if (ok) {
      out = allocFrameBuf(fb->len);
      ok = out != nullptr;
      if (ok) {
        memcpy(out, fb->buf, fb->len);
        len = fb->len;
      }
    }
    // Hardware JPEG sensors deliver JPEG even on snapshot requests
    j.raw = false;
#else
    bool ok = fb && fb->width == (size_t)resWidth(cur) && fb->len == rawFrameLen(cur);
    camera_fb_t half;
    camera_fb_t *src = fb;
    if (ok && outRes != cur) { // 160x120 from a 320x240 frame
      if (!halfBuf) // 16-byte aligned for the JPEG encoder
        halfBuf = static_cast<uint8_t *>(heap_caps_aligned_alloc(16, rawFrameLen(outRes), MALLOC_CAP_SPIRAM));
      ok = halfBuf != nullptr;
      if (ok) {
        if (g_yuv) oslogic::halveYuyv(fb->buf, resWidth(cur), resHeight(cur), halfBuf);
        else oslogic::halveRgb565be(fb->buf, resWidth(cur), resHeight(cur), halfBuf);
        half = *fb;
        half.buf = halfBuf;
        half.len = rawFrameLen(outRes);
        half.width = (size_t)resWidth(outRes);
        half.height = (size_t)resHeight(outRes);
        src = &half;
      }
    }
    if (ok && j.raw) { // lossless: the sensor's own pixels
      out = allocFrameBuf(src->len);
      ok = out != nullptr;
      if (ok) {
        memcpy(out, src->buf, src->len);
        len = src->len;
      }
    } else if (ok) {
      ok = encodeJpeg(*src, g_yuv, j.quality, out, len);
    }
#endif
    if (!j.snapshot) {
      uint32_t done = millis();
      g_statCapMs += tEnc - tCap;
      g_statEncMs += done - tEnc;
      ++g_statEncN;
    }
    if (fb) esp_camera_fb_return(fb);
    if (!ok && out) {
      free(out);
      out = nullptr;
    }
    g_encBuf = out;
    g_encLen = ok ? len : 0;
    g_encSnapshot = j.snapshot;
    g_encRaw = j.raw;
    g_encRes = outRes;
    g_encReady = true; // the loop takes the buffer
    g_encBusy = false;
  }
}

void requestEncode(bool snapshot) {
  if (!g_cameraOk || g_encBusy || g_encReady) return;
  EncJob j{snapshot ? kSnapshotQuality : g_rate.quality(), snapshot, snapshot && g_snapRaw, snapshot ? g_snapRes : g_res};
  g_encBusy = true;
  if (xQueueSend(g_encReq, &j, 0) != pdTRUE) g_encBusy = false;
}

void dropEncoded() {
  if (!g_encReady) return;
  free(g_encBuf);
  g_encBuf = nullptr;
  g_encReady = false;
}

void finishFrame() {
  free(g_out.jpg);
  OutFrame fresh;
  g_out = fresh;
  portENTER_CRITICAL(&g_txMux);
  g_retryCount = 0;
  portEXIT_CRITICAL(&g_txMux);
}

// ------------------------------------------------------------ streaming
void stopViewer(const char *why) {
  if (g_viewer < 0) return;
  Serial.printf("stream: stopped (%s)\n", why);
  setPeerRate(g_dev[g_viewer].mac, 0); // heartbeats and commands go at the most robust rate
  g_viewer = -1;
  g_streaming = false;
  g_snapPending = false;
  finishFrame();
  dropEncoded();
}

void sendChunk(uint16_t i) {
  size_t off, n;
  if (!chunkSlice(g_out.len, i, off, n)) return;
  ChunkHdr h{g_out.id, i, g_out.count, g_out.flags, (uint8_t)g_out.res, (uint32_t)g_out.len, g_out.crc};
  uint8_t pkt[kEspNowMax];
  if (!send(g_dev[g_viewer].mac, pkt, encodeChunk(h, g_out.jpg + off, n, pkt, sizeof(pkt)), TxKind::Chunk, i)) {
    // the radio queue is full: try this chunk again on the next pass
    portENTER_CRITICAL(&g_txMux);
    if (g_retryCount < kTxFifo) g_retry[g_retryCount++] = i;
    portEXIT_CRITICAL(&g_txMux);
  }
  if (!g_out.firstTx) g_out.firstTx = millis();
}

void streamTick(uint32_t now) {
  if (g_viewer < 0) return;
  // take a finished encode
  if (g_encReady && !g_out.jpg) {
    uint8_t *buf = g_encBuf;
    size_t len = g_encLen;
    bool snap = g_encSnapshot;
    bool raw = g_encRaw;
    Res res = g_encRes;
    g_encBuf = nullptr;
    g_encReady = false;
    if (!buf || !len || len > kMaxFrameBytes) {
      free(buf);
      if (!snap) g_rate.onTimeout(); // too large: lower the quality
    } else if (snap || g_streaming) {
      g_out.jpg = buf;
      g_out.len = len;
      g_out.id = ++g_frameId;
      g_out.count = chunkCount(len);
      g_out.crc = crc32(buf, len);
      g_out.res = res;
      g_out.snapshot = snap;
      g_out.flags = (uint8_t)((snap ? kChunkSnapshot : 0) | (raw ? kChunkRaw : 0) | (raw && g_yuv ? kChunkYuv : 0));
      g_out.sending = true;
      g_out.started = now;
      if (snap) {
        g_snapPending = false;
        Serial.printf("snapshot: %dx%d %s, %u bytes\n", resWidth(res), resHeight(res), raw ? "raw" : "JPEG",
                      (unsigned)len);
      }
    } else {
      free(buf);
    }
  }
  // send chunks (retries first), at most kChunksInFlight queued in the radio
  if (g_out.jpg && g_out.sending) {
    while (g_chunksInFlight < kChunksInFlight) {
      int retry = -1;
      portENTER_CRITICAL(&g_txMux);
      if (g_retryCount > 0 && g_out.retries < g_out.count) retry = g_retry[--g_retryCount];
      else g_retryCount = 0;
      portEXIT_CRITICAL(&g_txMux);
      if (retry >= 0) {
        ++g_out.retries;
        sendChunk((uint16_t)retry);
      } else if (g_out.resendPos < g_out.resendN) {
        sendChunk(g_out.resend[g_out.resendPos++]);
      } else if (g_out.next < g_out.count) {
        sendChunk(g_out.next++);
      } else {
        break;
      }
    }
    if (g_out.next >= g_out.count && g_out.resendPos >= g_out.resendN && g_chunksInFlight == 0 && g_retryCount == 0) {
      g_out.sending = false;
      g_out.waitingAck = true;
      g_out.doneTx = now;
    }
  }
  // waiting for the viewer's ack
  if (g_out.jpg && g_out.waitingAck) {
    if (g_out.snapshot) {
      if (now - g_out.started > kSnapshotGiveUpMs) {
        Serial.println("snapshot: no complete copy reached the device, giving up");
        finishFrame();
        if (!g_streaming) stopViewer("snapshot done");
      }
    } else if (now - g_out.doneTx > g_rate.ackTimeoutMs()) {
      g_rate.onTimeout();
      finishFrame();
    }
  }
  // capture the next frame while the current one is on its way
  if (g_snapPending && !g_out.jpg && !g_encBusy && !g_encReady) {
    requestEncode(true);
  } else if (g_streaming && !g_snapPending && (int32_t)(now - g_nextCaptureAt) >= 0 && !g_encBusy && !g_encReady) {
    requestEncode(false);
    g_nextCaptureAt = now + g_rate.frameIntervalMs();
  }
}

// Auto radio rate: one decision per kRateWindow chunk results.
void radioTick() {
  if (g_viewer < 0 || !g_streaming) return;
  uint16_t results, fails;
  portENTER_CRITICAL(&g_txMux);
  results = g_chunkResults;
  fails = g_chunkFails;
  if (results >= kRateWindow) g_chunkResults = g_chunkFails = 0;
  portEXIT_CRITICAL(&g_txMux);
  if (results < kRateWindow || g_radioMode != RadioMode::Auto) return;
  int idx = g_rateIdx;
  if (fails * 100 > results * kRateFailPct) {
    g_cleanWindows = 0;
    if (idx > 0) --idx;
  } else if (fails == 0 && ++g_cleanWindows >= kRateCleanWindows) {
    g_cleanWindows = 0;
    if (idx < kRateCount - 1) ++idx;
  }
  if (idx != g_rateIdx) {
    g_rateIdx = idx;
    setPeerRate(g_dev[g_viewer].mac, idx);
    Serial.printf("radio: %u Mbit/s (%u of %u chunks failed)\n", (unsigned)kRates[idx].mbps, (unsigned)fails,
                  (unsigned)results);
  }
}

void onFrameAck(int di, const FrameAck &a, uint32_t now) {
  if (di != g_viewer || !g_out.jpg || a.frameId != g_out.id) return;
  if (g_out.snapshot) {
    if (!a.ok) return; // the device asks for missing chunks with Resend
    Serial.printf("snapshot: %u bytes delivered\n", (unsigned)g_out.len);
    finishFrame();
    if (!g_streaming) stopViewer("snapshot done");
    return;
  }
  uint32_t sendMs = now - (g_out.firstTx ? g_out.firstTx : now);
  g_statSendMs += sendMs;
  ++g_statAcks;
  if (a.hint == (uint8_t)AckHint::SlowDown) ++g_statSlow;
  if (!a.ok) ++g_statBad;
  g_rate.onAck(sendMs, a.ok != 0, a.hint == (uint8_t)AckHint::SlowDown);
  finishFrame();
}

void onResend(int di, const Resend &r) {
  if (di != g_viewer || !g_out.jpg || r.frameId != g_out.id || !g_out.snapshot) return;
  int n = 0;
  for (int i = 0; i < r.n; ++i)
    if (r.idx[i] < g_out.count) g_out.resend[n++] = r.idx[i];
  g_out.resendN = n;
  g_out.resendPos = 0;
  g_out.sending = n > 0;
  g_out.waitingAck = n == 0;
}

void startStream(int di, Res res, uint8_t quality) {
  g_viewer = di;
  g_streaming = true;
  g_res = res;
  g_maxQ = quality ? quality : kDefaultQuality;
  g_rate.begin(g_maxQ, maxFps(res));
  g_nextCaptureAt = millis();
  g_rateIdx = rateForMode(g_radioMode);
  g_cleanWindows = 0;
  portENTER_CRITICAL(&g_txMux);
  g_chunkResults = g_chunkFails = 0;
  portEXIT_CRITICAL(&g_txMux);
  setPeerRate(g_dev[di].mac, g_rateIdx);
  char m[18];
  macStr(g_dev[di].mac, m);
  Serial.printf("stream: to %s (%s), %dx%d, quality up to %u, radio %u Mbit/s\n",
                g_dev[di].nick[0] ? g_dev[di].nick : "device", m, resWidth(res), resHeight(res), (unsigned)g_maxQ,
                (unsigned)kRates[g_rateIdx].mbps);
}

void handleCmd(int di, const Cmd &c) {
  bool other = g_viewer >= 0 && g_viewer != di;
  switch ((CmdId)c.id) {
  case CmdId::Start:
    if (!g_cameraOk) return reply(di, c, CmdStatus::Failed);
    if (other) return reply(di, c, CmdStatus::Busy);
    startStream(di, validRes(c.arg0) ? (Res)c.arg0 : Res::Qvga, c.arg1 > 95 ? 95 : c.arg1);
    return reply(di, c, CmdStatus::Ok);
  case CmdId::Stop:
    if (g_viewer == di) stopViewer("device asked");
    return reply(di, c, CmdStatus::Ok);
  case CmdId::SetRes:
    if (other) return reply(di, c, CmdStatus::Busy);
    g_res = validRes(c.arg0) ? (Res)c.arg0 : Res::Qvga;
    g_rate.setLimits(g_maxQ, maxFps(g_res));
    return reply(di, c, CmdStatus::Ok);
  case CmdId::SetQuality:
    if (other) return reply(di, c, CmdStatus::Busy);
    g_maxQ = c.arg0 < RateControl::kMinQuality ? RateControl::kMinQuality : c.arg0 > 95 ? 95 : c.arg0;
    g_rate.setLimits(g_maxQ, maxFps(g_res));
    return reply(di, c, CmdStatus::Ok);
  case CmdId::Snapshot:
    if (!g_cameraOk) return reply(di, c, CmdStatus::Failed);
    if (other || g_snapPending || (g_out.jpg && g_out.snapshot)) return reply(di, c, CmdStatus::Busy);
    g_viewer = di; // a snapshot while not streaming makes this device the viewer until it is delivered
    g_snapRes = validRes(c.arg0) ? (Res)c.arg0 : Res::Vga;
    g_snapRaw = c.arg1 == (uint8_t)SnapFormat::Raw;
    g_snapPending = true;
    if (!g_streaming) setPeerRate(g_dev[di].mac, rateForMode(g_radioMode));
    return reply(di, c, CmdStatus::Ok);
  case CmdId::SetFlip:
    if (other) return reply(di, c, CmdStatus::Busy);
    g_wantVflip = (c.arg0 & 1) != 0;
    g_wantMirror = (c.arg0 & 2) != 0;
    g_prefs.putUChar("flip", c.arg0 & 3);
    return reply(di, c, CmdStatus::Ok);
  case CmdId::SetRadio:
    if (other) return reply(di, c, CmdStatus::Busy);
    g_radioMode = c.arg0 < kRadioModeCount ? (RadioMode)c.arg0 : RadioMode::Auto;
    g_prefs.putUChar("radio", (uint8_t)g_radioMode);
    if (g_viewer == di && (g_streaming || g_snapPending || g_out.jpg)) {
      g_rateIdx = rateForMode(g_radioMode);
      g_cleanWindows = 0;
      setPeerRate(g_dev[di].mac, g_rateIdx);
    }
    return reply(di, c, CmdStatus::Ok);
  }
  reply(di, c, CmdStatus::Unknown);
}

// ------------------------------------------------------------ pairing
void handlePairReq(const PairReq &p, uint32_t now) {
  if (!macEq(p.target, g_mac)) return;
  PairAck ack{};
  memcpy(ack.target, p.mac, 6);
  memcpy(ack.mac, g_mac, 6);
  int ti = findTrusted(p.mac);
  bool open = g_nTrusted == 0 || (int32_t)(g_pairOpenUntil - now) > 0;
  uint8_t pkt[kCtrlMax];
  if (!open) {
    ack.status = (uint8_t)PairStatus::Closed;
    Serial.println("pair: refused - press BOOT on the node to allow pairing for 5 minutes");
    send(kBcast, pkt, encodePairAck(ack, pkt, sizeof(pkt)));
    return;
  }
  if (ti < 0 && g_nTrusted >= kMaxTrusted) {
    ack.status = (uint8_t)PairStatus::Full;
    send(kBcast, pkt, encodePairAck(ack, pkt, sizeof(pkt)));
    return;
  }
  uint8_t priv[32], shared[32], key[kKeyLen];
  bool ok = CamCrypto::keypair(priv, ack.pub) && CamCrypto::shared(priv, p.pub, shared);
  CamCrypto::wipe(priv, sizeof(priv));
  if (!ok) {
    ack.status = (uint8_t)PairStatus::Failed;
    send(kBcast, pkt, encodePairAck(ack, pkt, sizeof(pkt)));
    return;
  }
  deriveLinkKey(shared, p.mac, g_mac, key);
  CamCrypto::wipe(shared, sizeof(shared));
  confirmTag(key, ack.tag);
  if (ti < 0) ti = g_nTrusted++;
  Trusted &t = g_trusted[ti];
  memcpy(t.mac, p.mac, 6);
  memcpy(t.key, key, kKeyLen);
  memcpy(t.nick, p.nick, sizeof(t.nick));
  CamCrypto::wipe(key, sizeof(key));
  saveTrusted();
  setPeer(t.mac, t.key);
  int di = addDevice(p.mac, now);
  if (di >= 0) {
    g_dev[di].trusted = ti;
    memcpy(g_dev[di].nick, p.nick, sizeof(g_dev[di].nick));
  }
  ack.status = (uint8_t)PairStatus::Ok;
  send(kBcast, pkt, encodePairAck(ack, pkt, sizeof(pkt)));
  char m[18];
  macStr(p.mac, m);
  Serial.printf("pair: now trusting %s (%s)\n", p.nick[0] ? p.nick : "device", m);
}

void forgetTrusted(int ti) {
  if (ti < 0 || ti >= g_nTrusted) return;
  esp_now_del_peer(g_trusted[ti].mac);
  for (int i = 0; i < g_nDev; ++i) {
    if (g_dev[i].trusted == ti) {
      if (g_viewer == i) stopViewer("forgotten");
      g_dev[i].trusted = -1;
      g_dev[i].linked = false;
    } else if (g_dev[i].trusted > ti) {
      --g_dev[i].trusted;
    }
  }
  for (int i = ti; i < g_nTrusted - 1; ++i) g_trusted[i] = g_trusted[i + 1];
  --g_nTrusted;
  memset(&g_trusted[g_nTrusted], 0, sizeof(Trusted));
  saveTrusted();
}

// ------------------------------------------------------------ receive
void handle(const Rx &r, uint32_t now) {
  Type t;
  if (peek(r.data, r.len, t) != Decode::Ok) return;
  switch (t) {
  case Type::Here: {
    Here h;
    if (decodeHere(r.data, r.len, h) != Decode::Ok || !macEq(h.target, g_mac) || !macEq(h.mac, r.mac)) return;
    int di = addDevice(h.mac, now);
    if (di < 0) return;
    Device &d = g_dev[di];
    memcpy(d.nick, h.nick, sizeof(d.nick));
    d.lastSeen = now;
    g_scan.onReply(g_scan.channel(), h.trusted && d.trusted >= 0, now);
    return;
  }
  case Type::PairReq: {
    PairReq p;
    if (decodePairReq(r.data, r.len, p) == Decode::Ok && macEq(p.mac, r.mac)) handlePairReq(p, now);
    return;
  }
  default: break;
  }
  // everything else must come unicast from a paired device (an encrypted peer)
  int ti = findTrusted(r.mac);
  if (ti < 0 || !r.unicast) return;
  int di = addDevice(r.mac, now);
  if (di < 0) return;
  Device &d = g_dev[di];
  d.trusted = ti;
  d.lastSeen = now;
  if (!d.linked) {
    d.linked = true;
    char m[18];
    macStr(d.mac, m);
    Serial.printf("link: %s (%s) connected on channel %u\n", g_trusted[ti].nick, m, (unsigned)g_scan.channel());
    if (!d.nick[0]) memcpy(d.nick, g_trusted[ti].nick, sizeof(d.nick));
    sendBeat(di, now, TxKind::Other);
  }
  g_scan.onTraffic(now);
  switch (t) {
  case Type::Beat: {
    Beat b;
    if (decodeBeat(r.data, r.len, b) != Decode::Ok) return;
    g_scan.onChannelReport(b.channel, now);
    d.viewing = b.state != 0;
    if (g_viewer == di && g_streaming && !d.viewing) stopViewer("viewer closed");
    return;
  }
  case Type::Cmd: {
    Cmd c;
    if (decodeCmd(r.data, r.len, c) == Decode::Ok) handleCmd(di, c);
    return;
  }
  case Type::FrameAck: {
    FrameAck a;
    if (decodeFrameAck(r.data, r.len, a) == Decode::Ok) onFrameAck(di, a, now);
    return;
  }
  case Type::Resend: {
    Resend rs;
    if (decodeResend(r.data, r.len, rs) == Decode::Ok) onResend(di, rs);
    return;
  }
  case Type::Forget:
    Serial.printf("pair: %s forgot this node\n", g_trusted[ti].nick);
    forgetTrusted(ti);
    return;
  default: return;
  }
}

// ------------------------------------------------------------ periodic work
void scanTick(uint32_t now) {
  int ok = g_probeOk;
  if (ok >= 0) {
    g_probeOk = -1;
    g_scan.onReply(g_scan.channel(), true, now); // a paired device is on this channel
  }
  ChannelScan::Step s = g_scan.tick(now);
  if (s.setChannel) {
    esp_wifi_set_channel(g_scan.channel(), WIFI_SECOND_CHAN_NONE);
  }
  static ChannelScan::State lastState = ChannelScan::State::Scanning;
  static uint8_t lastCh = 0;
  if (g_scan.state() != lastState || (lastState == ChannelScan::State::Locked && g_scan.channel() != lastCh)) {
    lastState = g_scan.state();
    lastCh = g_scan.channel();
    if (lastState == ChannelScan::State::Locked) Serial.printf("scan: locked on channel %u\n", (unsigned)lastCh);
    else Serial.println("scan: searching all channels");
  }
  if (s.announce) {
    sendHello();
    if (g_scan.state() == ChannelScan::State::Scanning) {
      // probe paired devices: an acknowledged unicast means one is on this channel
      for (int ti = 0; ti < g_nTrusted; ++ti) {
        int di = addDevice(g_trusted[ti].mac, now);
        if (di >= 0) {
          g_dev[di].trusted = ti;
          sendBeat(di, now, TxKind::Probe);
        }
      }
    }
  }
}

void devicesTick(uint32_t now) {
  for (int i = 0; i < g_nDev; ++i) {
    Device &d = g_dev[i];
    if (d.linked && now - d.lastSeen > kLinkTimeoutMs) {
      d.linked = false;
      Serial.printf("link: %s lost\n", d.nick[0] ? d.nick : "device");
      if (g_viewer == i) stopViewer("link lost");
    }
    if (d.trusted >= 0 && g_scan.state() == ChannelScan::State::Locked && now - d.lastBeat >= kHeartbeatMs)
      sendBeat(i, now, d.linked ? TxKind::Other : TxKind::Probe);
  }
#if CAM_PAIR_BUTTON >= 0
  static bool wasDown = false;
  bool down = digitalRead(CAM_PAIR_BUTTON) == LOW;
  if (down && !wasDown) {
    g_pairOpenUntil = now + kPairWindowMs;
    Serial.println("pair: new devices may pair for 5 minutes");
  }
  wasDown = down;
#endif
}
} // namespace

void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 1500) delay(10);
#if CAM_LED_PIN >= 0 && !CAM_LED_RGB
  pinMode(CAM_LED_PIN, OUTPUT);
#endif
#if CAM_PAIR_BUTTON >= 0
  pinMode(CAM_PAIR_BUTTON, INPUT_PULLUP);
#endif
  led(0, 0, 24);
  g_prefs.begin("camnode", false);
  loadTrusted();
  uint8_t flip = g_prefs.getUChar("flip", 0);
  g_wantVflip = (flip & 1) != 0;
  g_wantMirror = (flip & 2) != 0;
  uint8_t radio = g_prefs.getUChar("radio", 0);
  g_radioMode = radio < kRadioModeCount ? (RadioMode)radio : RadioMode::Auto;

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_ps(WIFI_PS_NONE); // radio always listening: lower latency
  esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT20); // the 802.11n stream rates are HT20
  esp_wifi_get_mac(WIFI_IF_STA, g_mac);
  String name = g_prefs.isKey("name") ? g_prefs.getString("name", "") : String();
  if (name.length()) strlcpy(g_name, name.c_str(), sizeof(g_name));
  else snprintf(g_name, sizeof(g_name), "Cam-%02X%02X", g_mac[4], g_mac[5]);

  // the receive queue holds whole ESP-NOW v2 packets: keep it in PSRAM
  static StaticQueue_t rxq;
  auto *rxStore = allocFrameBuf((size_t)kRxDepth * sizeof(Rx));
  g_rx = rxStore ? xQueueCreateStatic(kRxDepth, sizeof(Rx), rxStore, &rxq) : xQueueCreate(8, sizeof(Rx));
  g_encReq = xQueueCreate(1, sizeof(EncJob));
  if (esp_now_init() != ESP_OK) {
    Serial.println("espnow: init failed");
  } else {
    esp_now_set_pmk(CamCrypto::kPmk);
    esp_now_register_recv_cb(&onRecv);
    esp_now_register_send_cb(&onSent);
    setPeer(kBcast, nullptr);
    for (int i = 0; i < g_nTrusted; ++i) setPeer(g_trusted[i].mac, g_trusted[i].key);
  }
  g_cameraOk = cameraInit();
  // core 0: the loop (core 1) keeps sending while a frame is encoded
  if (g_cameraOk) xTaskCreatePinnedToCore(encTask, "enc", 6144, nullptr, 1, nullptr, 0);
  g_pairOpenUntil = millis() + kPairWindowMs;
  g_scan.begin(millis());
  char m[18];
  macStr(g_mac, m);
  Serial.printf("node: %s (%s), %d paired device(s), searching for PocketlumeOS devices\n", g_name, m, g_nTrusted);
}

void statsTick(uint32_t now) {
  if (!g_streaming) {
    g_statAt = now;
    return;
  }
  if ((int32_t)(now - g_statAt) < 5000) return;
  g_statAt = now;
  uint32_t n = g_statEncN.exchange(0), cap = g_statCapMs.exchange(0), enc = g_statEncMs.exchange(0);
  Serial.printf("stats: %lu frames encoded (capture %lu ms, encode %lu ms avg), %lu acked (send %lu ms avg, %lu slow-down, "
                "%lu failed), quality %u, fps limit %u\n",
                (unsigned long)n, (unsigned long)(n ? cap / n : 0), (unsigned long)(n ? enc / n : 0),
                (unsigned long)g_statAcks, (unsigned long)(g_statAcks ? g_statSendMs / g_statAcks : 0),
                (unsigned long)g_statSlow, (unsigned long)g_statBad, (unsigned)g_rate.quality(), (unsigned)g_rate.fps());
  g_statSendMs = g_statAcks = g_statSlow = g_statBad = 0;
}

void loop() {
  // wait for a packet (short when chunks are waiting to go out)
  TickType_t wait = (g_out.jpg && g_out.sending) ? 1 : pdMS_TO_TICKS(5);
  Rx r;
  uint32_t now = millis();
  if (xQueueReceive(g_rx, &r, wait) == pdTRUE) {
    now = millis();
    handle(r, now);
    for (int i = 0; i < 8 && xQueueReceive(g_rx, &r, 0) == pdTRUE; ++i) handle(r, now);
  }
  now = millis();
  scanTick(now);
  devicesTick(now);
  streamTick(now);
  radioTick();
  statsTick(now);
  ledTick(now);
}
