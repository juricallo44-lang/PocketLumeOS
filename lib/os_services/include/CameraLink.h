// CameraLink — wireless camera nodes (ESP32-S3 + OV7670, see camera_node/)
// over ESP-NOW, protocol in os_logic/camproto.h.
//
// The task (Core 0) answers node hellos on the radio's current channel (the
// router's while Wi-Fi is connected: it never changes the channel), pairs
// nodes (X25519, encrypted ESP-NOW peers), keeps links alive with heartbeats
// and reassembles frames in PSRAM. A decoder task (Core 1) turns stream frames
// into RGB565 for the screen and scans them for QR codes, so the next frame
// arrives while one is decoded. Lossless photos are encoded to PNG by a short
// worker task.
// Results reach the UI as EventBus events (EventType::Cam*). Every function
// here may be called from any task; commands are queued to the camera task.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace CameraLink {
enum class State : uint8_t {
  Idle = 0,   // the Camera app is not showing the viewfinder
  Searching,  // looking for nodes (first seconds of viewing)
  NoNodes,    // none heard for a while
  Pairing,    // waiting for a node to answer a pairing request
  Connecting, // a paired node is in range, link or stream not up yet
  Connected,  // frames are arriving
  Busy,       // the node streams to another device
};

constexpr int kMaxTrusted = 6;
constexpr int kMaxNodes = 10;
constexpr int kFrameW = 320, kFrameH = 240;

struct NodeInfo {
  uint8_t mac[6];
  char name[17];  // name the node announces
  char alias[17]; // name given on this device ("" = none)
  int8_t rssi;    // last packet, dBm
  uint8_t channel;
  bool trusted;
  bool nearby;    // heard in the last 10 s
  bool linked;    // encrypted traffic in the last 6 s
  bool busy;      // streaming to another device
  bool pairable;  // accepts new pairings now
  bool preferred; // the node the viewfinder uses
};

struct PairPrompt {
  uint8_t mac[6];
  char name[17];
};

constexpr int kThumbW = 80, kThumbH = 60;
struct Snapshot {
  char path[96];
  uint16_t w, h;               // thumbnail size
  uint16_t px[kThumbW * kThumbH]; // RGB565 in display byte order
};

struct Stats {
  float fps;        // frames shown per second (last 2 s)
  int8_t rssi;      // dBm of the streaming node
  uint8_t quality;  // JPEG quality the node uses
  uint8_t nodeFps;  // frame rate the node aims for
  uint8_t rateMbps; // radio rate of the stream (0 = unknown)
  uint32_t kbps;    // picture data received, kbit/s (last 2 s)
  uint32_t dropped; // frames lost, corrupt or not shown since viewing started
};

// Picture and radio options, kept in NVS. Sizes: 160x120, 320x240, 640x480.
enum class Size : uint8_t { Small = 0, Medium = 1, Large = 2 };
enum class Quality : uint8_t { Low = 0, Medium, High, Max }; // JPEG quality 40 / 60 / 80 / 95
enum class PhotoFormat : uint8_t { Jpeg = 0, Png = 1 };      // Png: lossless, the sensor's own pixels
enum class Radio : uint8_t { Auto = 0, LongRange, MaxSpeed }; // see camproto RadioMode
struct Options {
  Size liveSize = Size::Medium;
  Quality liveQuality = Quality::High; // the most the node uses; it lowers it when the link struggles
  Size photoSize = Size::Large;
  PhotoFormat photoFormat = PhotoFormat::Jpeg;
  Radio radio = Radio::Auto;
  bool vflip = false;
  bool mirror = false;
};

void begin();      // after ChatService::begin (shares ESP-NOW through EspNowHub)
void task(void *); // FreeRTOS entry (Core 0)

// Viewfinder
void setViewing(bool on);        // Camera app viewfinder visible: find, connect, stream
Options options();
void setOptions(const Options &o); // saved, and sent to a streaming node at once
void setQrScan(bool on);         // decode QR codes from the stream (EventType::CamQr)
// A photo in the options' size and format, saved to the photos folder
// (EventType::CamSnapshot). JPEG at quality 95, or a lossless PNG of the
// sensor's pixels (takes a few seconds to arrive and save).
void snapshot();
// Video: every frame as it arrives, MJPEG AVI in /sd/videos (EventType::CamRecord).
// Stops by itself when the viewfinder closes, the link drops for 5 s, the
// resolution changes or the file reaches 1 GB.
void record(bool on);
bool recording();
uint32_t recordingMs();          // length so far
State state();
bool activeName(char out[17]);   // the node the viewfinder uses (alias or name)
Stats stats();

// Frames: CamFrame names a buffer; it stays valid until frameShown() for a later one.
const uint16_t *frameBuffer(int idx);
void frameShown(int idx);

// Nodes
int nodes(NodeInfo *out, int max); // trusted first, then nearby
void connect(const uint8_t mac[6]); // pair (untrusted) or make it the viewfinder's node
void pairReply(const uint8_t mac[6], bool allow); // answer to CamPairPrompt
void forget(const uint8_t mac[6]);
void rename(const uint8_t mac[6], const char *alias); // "" clears
} // namespace CameraLink
