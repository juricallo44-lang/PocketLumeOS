// camproto — the ESP-NOW protocol between PocketlumeOS devices and wireless
// camera nodes (an ESP32-S3 with an OV7670, firmware in camera_node/).
// Pure code, shared by both sides and tested on the host.
//
// Every packet starts with the magic bytes 'C','M', the protocol version and a
// packet type. ChatService packets start with 0x53 0x4F, so one ESP-NOW receive
// callback can hand each packet to its owner by its first two bytes.
//
// Discovery and pairing packets go to the broadcast address (unencrypted) and
// name their target MAC in the body. Once a pair is trusted, everything else is
// unicast to an encrypted ESP-NOW peer whose LMK both sides derived with X25519
// (deriveLinkKey), so the key itself never goes over the air.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace oslogic {
namespace cam {

constexpr uint8_t kMagic0 = 'C';
constexpr uint8_t kMagic1 = 'M';
// Version 2: ESP-NOW v2 packets (up to 1470 bytes, ESP-IDF 5.4 and later on
// both sides), 640x480 frames and raw (uncompressed) snapshots. Version 1
// devices and nodes ignore version 2 packets and the other way round.
constexpr uint8_t kVersion = 2;
constexpr size_t kHeaderLen = 4;        // magic (2), version, type
constexpr size_t kEspNowMax = 1470;     // ESP-NOW v2 payload limit (ESP_NOW_MAX_DATA_LEN_V2)
constexpr size_t kChunkHeaderLen = 16;  // after the common header
constexpr size_t kChunkPayload = 1450;  // 4 + 16 + 1450 = 1470
constexpr uint16_t kMaxChunks = 512;    // 742 KB per frame at most: a raw 640x480 frame fits
constexpr size_t kMaxFrameBytes = (size_t)kMaxChunks * kChunkPayload;
constexpr size_t kCtrlMax = 512;        // every packet but Chunk fits in this many bytes
constexpr size_t kNameLen = 16;       // node name / device nickname, NUL-padded, not terminated
constexpr size_t kKeyLen = 16;          // ESP-NOW LMK
constexpr size_t kPubLen = 32;          // X25519 public key
constexpr size_t kTagLen = 8;
constexpr uint32_t kHeartbeatMs = 2000;
constexpr uint32_t kLinkTimeoutMs = 6000;
constexpr uint32_t kDwellMs = 200;
constexpr uint8_t kFirstChannel = 1;
constexpr uint8_t kLastChannel = 13;

enum class Type : uint8_t {
  Hello = 1,   // node -> broadcast
  Here,        // device -> broadcast, answers a Hello
  PairReq,     // device -> broadcast, after the user allowed the node
  PairAck,     // node -> broadcast
  Beat,        // either way, encrypted unicast
  Cmd,         // device -> node
  CmdReply,    // node -> device
  Chunk,       // node -> device, one piece of a JPEG frame
  FrameAck,    // device -> node, a frame arrived (or was dropped)
  Resend,      // device -> node, chunk numbers of a snapshot still missing
  Forget,      // either way: drop the trust for the sender
};

// Hello capability bits
constexpr uint8_t kCapQvga = 1;  // 320x240
constexpr uint8_t kCapQqvga = 2; // 160x120
constexpr uint8_t kCapJpeg = 4;
constexpr uint8_t kCapPairing = 8; // the node accepts new pairings now
constexpr uint8_t kCapVga = 16;    // 640x480
constexpr uint8_t kCapRaw = 32;    // raw (lossless) snapshots

enum class Res : uint8_t { Qvga = 0, Qqvga = 1, Vga = 2 };
constexpr uint8_t kResCount = 3;
inline bool validRes(uint8_t r) { return r < kResCount; }
inline int resWidth(Res r) { return r == Res::Qqvga ? 160 : r == Res::Vga ? 640 : 320; }
inline int resHeight(Res r) { return r == Res::Qqvga ? 120 : r == Res::Vga ? 480 : 240; }

// Radio speed of the node's stream (CmdId::SetRadio). Faster rates reach less far.
enum class RadioMode : uint8_t {
  Auto = 0,      // adapts between 1 and 65 Mbit/s to the link
  LongRange = 1, // always 1 Mbit/s (802.11b), the ESP-NOW default
  MaxSpeed = 2,  // always 65 Mbit/s (802.11n MCS7)
};
constexpr uint8_t kRadioModeCount = 3;

// Snapshot format (Cmd arg1)
enum class SnapFormat : uint8_t { Jpeg = 0, Raw = 1 };

enum class CmdId : uint8_t { Start = 1, Stop, SetRes, SetQuality, Snapshot, SetFlip, SetRadio };
enum class CmdStatus : uint8_t { Ok = 0, Busy, Failed, Unknown };

// Beat.state (node side)
enum class NodeState : uint8_t { Idle = 0, Streaming, Snapshot };

struct Hello {
  char name[kNameLen + 1];
  uint8_t mac[6];
  uint8_t caps;
  uint8_t busy; // 1 while streaming to some device
};
struct Here {
  uint8_t target[6]; // the node being answered
  uint8_t mac[6];    // the device answering
  char nick[kNameLen + 1];
  uint8_t channel;
  uint8_t trusted;   // the device trusts this node
};
struct PairReq {
  uint8_t target[6];
  uint8_t mac[6];
  char nick[kNameLen + 1];
  uint8_t pub[kPubLen];
};
// Closed: the node only accepts new pairings for a while after power-on or a
// press of its pairing button (and always while it trusts no device).
enum class PairStatus : uint8_t { Ok = 0, Full, Failed, Closed };
struct PairAck {
  uint8_t target[6]; // the device that asked
  uint8_t mac[6];    // the node
  uint8_t status;    // PairStatus
  uint8_t pub[kPubLen];
  uint8_t tag[kTagLen]; // confirmTag of the derived key, so a wrong key is noticed
};
struct Beat {
  uint8_t state;   // NodeState (node) or 1 = this device is viewing (device)
  uint8_t channel; // sender's Wi-Fi channel
  uint8_t fps;     // node: current frame rate
  uint8_t quality; // node: current JPEG quality
  uint8_t res;     // node: Res
  uint8_t flags;   // node: bit0 vflip, bit1 mirror, bit2 busy with another device
  uint8_t rate;    // node: radio rate of the stream in Mbit/s (0 = not streaming)
};
struct Cmd {
  uint16_t seq;
  uint8_t id;   // CmdId
  uint8_t arg0; // Start, SetRes, Snapshot: Res; SetQuality: 10..95; SetFlip: bit0 vflip, bit1 mirror;
                // SetRadio: RadioMode
  uint8_t arg1; // Start: quality (0 = node default); Snapshot: SnapFormat
};
struct CmdReply {
  uint16_t seq;
  uint8_t id;
  uint8_t status; // CmdStatus
};
struct ChunkHdr {
  uint16_t frameId;
  uint16_t index;
  uint16_t count;
  uint8_t flags;  // kChunk* bits
  uint8_t res;    // Res
  uint32_t frameLen;
  uint32_t crc;   // crc32 of the whole frame
};
constexpr uint8_t kChunkSnapshot = 1;
constexpr uint8_t kChunkRaw = 4; // raw sensor pixels (2 bytes each) instead of JPEG
constexpr uint8_t kChunkYuv = 8; // raw pixels are YUV 4:2:2 (Y0 U Y1 V); otherwise RGB565, high byte first
// Length of a raw frame of this size.
inline uint32_t rawFrameLen(Res r) { return (uint32_t)resWidth(r) * (uint32_t)resHeight(r) * 2u; }

enum class AckHint : uint8_t { None = 0, SlowDown = 1 };
struct FrameAck {
  uint16_t frameId;
  uint8_t ok;       // 1 complete and intact, 0 dropped
  uint8_t hint;     // AckHint
  uint16_t busyMs;  // how long the device needed to decode the last frame
};
constexpr int kResendMax = 200;
struct Resend {
  uint16_t frameId;
  uint8_t n;
  uint16_t idx[kResendMax];
};

enum class Decode : uint8_t { Ok = 0, NotOurs, BadVersion, Short, BadValue };

// Packet builders: write header + body into out (cap >= kEspNowMax), return the length (0 if cap is too small).
size_t encodeHello(const Hello &h, uint8_t *out, size_t cap);
size_t encodeHere(const Here &h, uint8_t *out, size_t cap);
size_t encodePairReq(const PairReq &p, uint8_t *out, size_t cap);
size_t encodePairAck(const PairAck &p, uint8_t *out, size_t cap);
size_t encodeBeat(const Beat &b, uint8_t *out, size_t cap);
size_t encodeCmd(const Cmd &c, uint8_t *out, size_t cap);
size_t encodeCmdReply(const CmdReply &c, uint8_t *out, size_t cap);
size_t encodeChunk(const ChunkHdr &h, const uint8_t *payload, size_t n, uint8_t *out, size_t cap);
size_t encodeFrameAck(const FrameAck &a, uint8_t *out, size_t cap);
size_t encodeResend(const Resend &r, uint8_t *out, size_t cap);
size_t encodeForget(uint8_t *out, size_t cap);

// Checks magic and version and reports the type. NotOurs: not a camera packet.
Decode peek(const uint8_t *data, size_t len, Type &type);
Decode decodeHello(const uint8_t *data, size_t len, Hello &h);
Decode decodeHere(const uint8_t *data, size_t len, Here &h);
Decode decodePairReq(const uint8_t *data, size_t len, PairReq &p);
Decode decodePairAck(const uint8_t *data, size_t len, PairAck &p);
Decode decodeBeat(const uint8_t *data, size_t len, Beat &b);
Decode decodeCmd(const uint8_t *data, size_t len, Cmd &c);
Decode decodeCmdReply(const uint8_t *data, size_t len, CmdReply &c);
// payload points into data
Decode decodeChunk(const uint8_t *data, size_t len, ChunkHdr &h, const uint8_t *&payload, size_t &n);
Decode decodeFrameAck(const uint8_t *data, size_t len, FrameAck &a);
Decode decodeResend(const uint8_t *data, size_t len, Resend &r);

// ------------------------------------------------------------ checksums and keys
uint32_t crc32(const uint8_t *data, size_t len, uint32_t crc = 0); // IEEE 802.3, chainable
void sha256(const uint8_t *data, size_t len, uint8_t out[32]);
// LMK for the pair: SHA-256("ObsidianOS camera link" | shared | device MAC | node MAC), first 16 bytes.
void deriveLinkKey(const uint8_t shared[32], const uint8_t deviceMac[6], const uint8_t nodeMac[6], uint8_t key[kKeyLen]);
// Short proof that both sides derived the same key: SHA-256(key | "confirm"), first 8 bytes.
void confirmTag(const uint8_t key[kKeyLen], uint8_t tag[kTagLen]);

// ------------------------------------------------------------ chunking
inline uint16_t chunkCount(size_t frameLen) {
  return (uint16_t)((frameLen + kChunkPayload - 1) / kChunkPayload);
}
// Byte range of chunk i; false if i is out of range.
bool chunkSlice(size_t frameLen, uint16_t i, size_t &offset, size_t &n);

// Reassembles one frame at a time into a caller-owned buffer. A chunk of a newer
// frame drops an unfinished older one; chunks of older frames are ignored.
class FrameAssembler {
public:
  enum class Add : uint8_t {
    Accepted,  // stored, frame still incomplete
    Duplicate, // already had this chunk
    Complete,  // frame finished and its CRC matches; data() / length() are valid
    Corrupt,   // frame finished but the CRC is wrong; it is dropped
    Stale,     // chunk of an older frame
    Invalid,   // inconsistent header (index >= count, wrong size, too large)
  };
  void attach(uint8_t *buf, size_t cap);
  void reset();
  Add add(const ChunkHdr &h, const uint8_t *payload, size_t n);
  bool active() const { return active_; }
  uint16_t frameId() const { return id_; }
  uint16_t received() const { return got_; }
  uint16_t count() const { return count_; }
  bool snapshot() const { return (flags_ & kChunkSnapshot) != 0; }
  uint8_t flags() const { return flags_; } // kChunk* bits of the current (or last finished) frame
  uint8_t res() const { return res_; }
  const uint8_t *data() const { return buf_; }
  size_t length() const { return len_; }
  // Chunk numbers not received yet (in order), at most max.
  int missing(uint16_t *out, int max) const;
  uint32_t dropped() const { return dropped_; } // unfinished frames abandoned for newer ones

private:
  uint8_t *buf_ = nullptr;
  size_t cap_ = 0;
  bool active_ = false;
  bool haveLast_ = false;
  uint16_t id_ = 0;
  uint16_t lastDone_ = 0;
  uint16_t count_ = 0;
  uint16_t got_ = 0;
  uint8_t flags_ = 0;
  uint8_t res_ = 0;
  size_t len_ = 0;
  uint32_t crc_ = 0;
  uint32_t dropped_ = 0;
  uint8_t bits_[kMaxChunks / 8] = {};
  void start(const ChunkHdr &h);
};

// True if frame id a is newer than b (16-bit wrap-around).
inline bool newerId(uint16_t a, uint16_t b) { return (int16_t)(a - b) > 0; }

// ------------------------------------------------------------ channel scan (node side)
// Searching: hop channels 1..13, kDwellMs each, announcing on every channel.
// A reply from a trusted device locks at once; otherwise, after a full sweep,
// the channel with the most replies wins. Locked: stays until the link is lost
// (no packet for kLinkTimeoutMs) or a device reports another channel.
class ChannelScan {
public:
  enum class State : uint8_t { Scanning, Locked };
  struct Step {
    bool setChannel = false; // switch the radio to channel()
    bool announce = false;   // send a Hello (and probe trusted devices) now
  };
  void begin(uint32_t now, uint8_t startChannel = kFirstChannel);
  Step tick(uint32_t now);
  void onReply(uint8_t channel, bool trusted, uint32_t now); // a device answered on this channel
  void onTraffic(uint32_t now);                              // any packet from a paired device
  // A device says it is on this channel now. A different channel must be reported
  // twice in a row before the node moves: one stray report (a device's radio
  // briefly elsewhere during a Wi-Fi scan) must not break the link.
  void onChannelReport(uint8_t channel, uint32_t now);
  State state() const { return state_; }
  uint8_t channel() const { return ch_; }
  uint32_t sweeps() const { return sweeps_; }

private:
  State state_ = State::Scanning;
  uint8_t ch_ = kFirstChannel;
  uint8_t sweepStart_ = kFirstChannel;
  uint32_t since_ = 0;   // dwell start (scanning) or last traffic (locked)
  bool pendingSet_ = false;
  bool pendingAnnounce_ = false;
  uint8_t replies_[kLastChannel + 1] = {};
  uint32_t sweeps_ = 0;
  uint32_t lastAnnounce_ = 0;
  uint8_t reportCh_ = 0; // a different channel reported once, waiting for a second report
  void lock(uint8_t ch, uint32_t now);
  void rescan(uint32_t now, uint8_t from);
};

// ------------------------------------------------------------ flow control (node side)
// One frame in flight. A link in trouble (lost frames, slow acks) lowers the
// JPEG quality first, then the frame rate. A slow-down hint means the device
// cannot show frames that fast: it lowers only the frame rate, because
// smaller frames would not help it. Quick acks raise both back towards the
// requested limits, frame rate first.
class RateControl {
public:
  void begin(uint8_t maxQuality, uint8_t maxFps);
  void setLimits(uint8_t maxQuality, uint8_t maxFps);
  // A frame finished: latency from the first chunk sent to the ack (ms), ok flag and hint.
  void onAck(uint32_t latencyMs, bool ok, bool slowDown);
  uint8_t maxFps() const { return maxFps_; }
  void onTimeout(); // no ack within ackTimeoutMs()
  uint8_t quality() const { return q_; }
  uint8_t fps() const { return fps_; }
  uint32_t frameIntervalMs() const { return 1000u / fps_; }
  uint32_t ackTimeoutMs() const { return 600; }

  static constexpr uint8_t kMinQuality = 10;
  static constexpr uint8_t kMinFps = 2;
  static constexpr uint32_t kSlowMs = 250; // above this a frame took too long
  static constexpr uint32_t kFastMs = 120; // below this there is room to grow

private:
  uint8_t maxQ_ = 60, maxFps_ = 15, q_ = 40, fps_ = 8;
  uint8_t goodRun_ = 0;
  void degrade();
};

} // namespace cam
} // namespace oslogic
