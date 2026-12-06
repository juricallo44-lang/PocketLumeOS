#include "os_logic/camproto.h"

#include <string.h>

namespace oslogic {
namespace cam {
namespace {

// ------------------------------------------------------------ byte writer / reader
struct W {
  uint8_t *p;
  size_t cap;
  size_t n;
  bool ok;
  void put(const void *d, size_t k) {
    if (!ok || n + k > cap) {
      ok = false;
      return;
    }
    memcpy(p + n, d, k);
    n += k;
  }
  void u8(uint8_t v) { put(&v, 1); }
  void u16(uint16_t v) {
    uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
    put(b, 2);
  }
  void u32(uint32_t v) {
    uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    put(b, 4);
  }
  void name(const char *s) {
    uint8_t b[kNameLen] = {0};
    size_t l = s ? strnlen(s, kNameLen) : 0;
    memcpy(b, s, l);
    put(b, kNameLen);
  }
};

W begin(uint8_t *out, size_t cap, Type t) {
  W w{out, cap < kEspNowMax ? cap : kEspNowMax, 0, out != nullptr};
  w.u8(kMagic0);
  w.u8(kMagic1);
  w.u8(kVersion);
  w.u8((uint8_t)t);
  return w;
}

size_t end(const W &w) { return w.ok ? w.n : 0; }

struct R {
  const uint8_t *p;
  size_t len;
  size_t n;
  bool ok;
  void get(void *d, size_t k) {
    if (!ok || n + k > len) {
      ok = false;
      memset(d, 0, k);
      return;
    }
    memcpy(d, p + n, k);
    n += k;
  }
  uint8_t u8() {
    uint8_t v = 0;
    get(&v, 1);
    return v;
  }
  uint16_t u16() {
    uint8_t b[2];
    get(b, 2);
    return (uint16_t)(b[0] | b[1] << 8);
  }
  uint32_t u32() {
    uint8_t b[4];
    get(b, 4);
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
  }
  void name(char out[kNameLen + 1]) {
    get(out, kNameLen);
    out[kNameLen] = 0;
    for (size_t i = 0; i < kNameLen; ++i) // printable ASCII only: names are shown on screen
      if (out[i] && ((uint8_t)out[i] < 0x20 || (uint8_t)out[i] > 0x7E)) out[i] = '?';
  }
};

Decode open(const uint8_t *data, size_t len, Type want, R &r) {
  Type t;
  Decode d = peek(data, len, t);
  if (d != Decode::Ok) return d;
  if (t != want) return Decode::BadValue;
  r = R{data, len, kHeaderLen, true};
  return Decode::Ok;
}

bool validChannel(uint8_t c) { return c >= 1 && c <= 14; }

// ------------------------------------------------------------ SHA-256 (FIPS 180-4)
const uint32_t kK[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98,
    0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
    0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8,
    0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819,
    0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
    0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
    0xc67178f2};

inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

void shaBlock(uint32_t h[8], const uint8_t *b) {
  uint32_t w[64];
  for (int i = 0; i < 16; ++i)
    w[i] = (uint32_t)b[i * 4] << 24 | (uint32_t)b[i * 4 + 1] << 16 | (uint32_t)b[i * 4 + 2] << 8 | b[i * 4 + 3];
  for (int i = 16; i < 64; ++i) {
    uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
    uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint32_t a = h[0], bb = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
  for (int i = 0; i < 64; ++i) {
    uint32_t t1 = hh + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + kK[i] + w[i];
    uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & bb) ^ (a & c) ^ (bb & c));
    hh = g;
    g = f;
    f = e;
    e = d + t1;
    d = c;
    c = bb;
    bb = a;
    a = t1 + t2;
  }
  h[0] += a;
  h[1] += bb;
  h[2] += c;
  h[3] += d;
  h[4] += e;
  h[5] += f;
  h[6] += g;
  h[7] += hh;
}

// built at compile time: no lazy init that two tasks could race on
struct CrcTable {
  uint32_t t[256];
  constexpr CrcTable() : t() {
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      t[i] = c;
    }
  }
};
constexpr CrcTable kCrc;

} // namespace

// ------------------------------------------------------------ encoders
size_t encodeHello(const Hello &h, uint8_t *out, size_t cap) {
  W w = begin(out, cap, Type::Hello);
  w.name(h.name);
  w.put(h.mac, 6);
  w.u8(h.caps);
  w.u8(h.busy);
  return end(w);
}

size_t encodeHere(const Here &h, uint8_t *out, size_t cap) {
  W w = begin(out, cap, Type::Here);
  w.put(h.target, 6);
  w.put(h.mac, 6);
  w.name(h.nick);
  w.u8(h.channel);
  w.u8(h.trusted);
  return end(w);
}

size_t encodePairReq(const PairReq &p, uint8_t *out, size_t cap) {
  W w = begin(out, cap, Type::PairReq);
  w.put(p.target, 6);
  w.put(p.mac, 6);
  w.name(p.nick);
  w.put(p.pub, kPubLen);
  return end(w);
}

size_t encodePairAck(const PairAck &p, uint8_t *out, size_t cap) {
  W w = begin(out, cap, Type::PairAck);
  w.put(p.target, 6);
  w.put(p.mac, 6);
  w.u8(p.status);
  w.put(p.pub, kPubLen);
  w.put(p.tag, kTagLen);
  return end(w);
}

size_t encodeBeat(const Beat &b, uint8_t *out, size_t cap) {
  W w = begin(out, cap, Type::Beat);
  w.u8(b.state);
  w.u8(b.channel);
  w.u8(b.fps);
  w.u8(b.quality);
  w.u8(b.res);
  w.u8(b.flags);
  w.u8(b.rate);
  return end(w);
}

size_t encodeCmd(const Cmd &c, uint8_t *out, size_t cap) {
  W w = begin(out, cap, Type::Cmd);
  w.u16(c.seq);
  w.u8(c.id);
  w.u8(c.arg0);
  w.u8(c.arg1);
  return end(w);
}

size_t encodeCmdReply(const CmdReply &c, uint8_t *out, size_t cap) {
  W w = begin(out, cap, Type::CmdReply);
  w.u16(c.seq);
  w.u8(c.id);
  w.u8(c.status);
  return end(w);
}

size_t encodeChunk(const ChunkHdr &h, const uint8_t *payload, size_t n, uint8_t *out, size_t cap) {
  if (n > kChunkPayload) return 0;
  W w = begin(out, cap, Type::Chunk);
  w.u16(h.frameId);
  w.u16(h.index);
  w.u16(h.count);
  w.u8(h.flags);
  w.u8(h.res);
  w.u32(h.frameLen);
  w.u32(h.crc);
  w.put(payload, n);
  return end(w);
}

size_t encodeFrameAck(const FrameAck &a, uint8_t *out, size_t cap) {
  W w = begin(out, cap, Type::FrameAck);
  w.u16(a.frameId);
  w.u8(a.ok);
  w.u8(a.hint);
  w.u16(a.busyMs);
  return end(w);
}

size_t encodeResend(const Resend &r, uint8_t *out, size_t cap) {
  if (r.n > kResendMax) return 0;
  W w = begin(out, cap, Type::Resend);
  w.u16(r.frameId);
  w.u8(r.n);
  for (int i = 0; i < r.n; ++i) w.u16(r.idx[i]);
  return end(w);
}

size_t encodeForget(uint8_t *out, size_t cap) {
  W w = begin(out, cap, Type::Forget);
  return end(w);
}

// ------------------------------------------------------------ decoders
Decode peek(const uint8_t *data, size_t len, Type &type) {
  if (!data || len < 2 || data[0] != kMagic0 || data[1] != kMagic1) return Decode::NotOurs;
  if (len < kHeaderLen) return Decode::Short;
  if (data[2] != kVersion) return Decode::BadVersion;
  if (data[3] < (uint8_t)Type::Hello || data[3] > (uint8_t)Type::Forget) return Decode::BadValue;
  type = (Type)data[3];
  return Decode::Ok;
}

Decode decodeHello(const uint8_t *data, size_t len, Hello &h) {
  R r;
  Decode d = open(data, len, Type::Hello, r);
  if (d != Decode::Ok) return d;
  r.name(h.name);
  r.get(h.mac, 6);
  h.caps = r.u8();
  h.busy = r.u8();
  return r.ok ? Decode::Ok : Decode::Short;
}

Decode decodeHere(const uint8_t *data, size_t len, Here &h) {
  R r;
  Decode d = open(data, len, Type::Here, r);
  if (d != Decode::Ok) return d;
  r.get(h.target, 6);
  r.get(h.mac, 6);
  r.name(h.nick);
  h.channel = r.u8();
  h.trusted = r.u8();
  if (!r.ok) return Decode::Short;
  return validChannel(h.channel) ? Decode::Ok : Decode::BadValue;
}

Decode decodePairReq(const uint8_t *data, size_t len, PairReq &p) {
  R r;
  Decode d = open(data, len, Type::PairReq, r);
  if (d != Decode::Ok) return d;
  r.get(p.target, 6);
  r.get(p.mac, 6);
  r.name(p.nick);
  r.get(p.pub, kPubLen);
  return r.ok ? Decode::Ok : Decode::Short;
}

Decode decodePairAck(const uint8_t *data, size_t len, PairAck &p) {
  R r;
  Decode d = open(data, len, Type::PairAck, r);
  if (d != Decode::Ok) return d;
  r.get(p.target, 6);
  r.get(p.mac, 6);
  p.status = r.u8();
  r.get(p.pub, kPubLen);
  r.get(p.tag, kTagLen);
  if (!r.ok) return Decode::Short;
  return p.status <= (uint8_t)PairStatus::Closed ? Decode::Ok : Decode::BadValue;
}

Decode decodeBeat(const uint8_t *data, size_t len, Beat &b) {
  R r;
  Decode d = open(data, len, Type::Beat, r);
  if (d != Decode::Ok) return d;
  b.state = r.u8();
  b.channel = r.u8();
  b.fps = r.u8();
  b.quality = r.u8();
  b.res = r.u8();
  b.flags = r.u8();
  b.rate = r.u8();
  if (!r.ok) return Decode::Short;
  return validChannel(b.channel) && validRes(b.res) ? Decode::Ok : Decode::BadValue;
}

Decode decodeCmd(const uint8_t *data, size_t len, Cmd &c) {
  R r;
  Decode d = open(data, len, Type::Cmd, r);
  if (d != Decode::Ok) return d;
  c.seq = r.u16();
  c.id = r.u8();
  c.arg0 = r.u8();
  c.arg1 = r.u8();
  if (!r.ok) return Decode::Short;
  return c.id >= (uint8_t)CmdId::Start && c.id <= (uint8_t)CmdId::SetRadio ? Decode::Ok : Decode::BadValue;
}

Decode decodeCmdReply(const uint8_t *data, size_t len, CmdReply &c) {
  R r;
  Decode d = open(data, len, Type::CmdReply, r);
  if (d != Decode::Ok) return d;
  c.seq = r.u16();
  c.id = r.u8();
  c.status = r.u8();
  if (!r.ok) return Decode::Short;
  return c.status <= (uint8_t)CmdStatus::Unknown ? Decode::Ok : Decode::BadValue;
}

Decode decodeChunk(const uint8_t *data, size_t len, ChunkHdr &h, const uint8_t *&payload, size_t &n) {
  R r;
  Decode d = open(data, len, Type::Chunk, r);
  if (d != Decode::Ok) return d;
  h.frameId = r.u16();
  h.index = r.u16();
  h.count = r.u16();
  h.flags = r.u8();
  h.res = r.u8();
  h.frameLen = r.u32();
  h.crc = r.u32();
  if (!r.ok) return Decode::Short;
  payload = data + r.n;
  n = len - r.n;
  size_t off, want;
  if (h.count == 0 || h.count > kMaxChunks || h.index >= h.count || chunkCount(h.frameLen) != h.count ||
      !validRes(h.res) || !chunkSlice(h.frameLen, h.index, off, want))
    return Decode::BadValue;
  if (n < want) return Decode::Short;
  if (n > want) return Decode::BadValue;
  return Decode::Ok;
}

Decode decodeFrameAck(const uint8_t *data, size_t len, FrameAck &a) {
  R r;
  Decode d = open(data, len, Type::FrameAck, r);
  if (d != Decode::Ok) return d;
  a.frameId = r.u16();
  a.ok = r.u8();
  a.hint = r.u8();
  a.busyMs = r.u16();
  return r.ok ? Decode::Ok : Decode::Short;
}

Decode decodeResend(const uint8_t *data, size_t len, Resend &rs) {
  R r;
  Decode d = open(data, len, Type::Resend, r);
  if (d != Decode::Ok) return d;
  rs.frameId = r.u16();
  rs.n = r.u8();
  if (!r.ok) return Decode::Short;
  if (rs.n > kResendMax) return Decode::BadValue;
  for (int i = 0; i < rs.n; ++i) rs.idx[i] = r.u16();
  return r.ok ? Decode::Ok : Decode::Short;
}

// ------------------------------------------------------------ checksums and keys
uint32_t crc32(const uint8_t *data, size_t len, uint32_t crc) {
  crc = ~crc;
  for (size_t i = 0; i < len; ++i) crc = kCrc.t[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
  return ~crc;
}

void sha256(const uint8_t *data, size_t len, uint8_t out[32]) {
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  size_t i = 0;
  for (; i + 64 <= len; i += 64) shaBlock(h, data + i);
  uint8_t tail[128] = {0};
  size_t rest = len - i;
  memcpy(tail, data + i, rest);
  tail[rest] = 0x80;
  size_t tl = rest + 1 + 8 <= 64 ? 64 : 128;
  uint64_t bits = (uint64_t)len * 8;
  for (int k = 0; k < 8; ++k) tail[tl - 1 - k] = (uint8_t)(bits >> (8 * k));
  shaBlock(h, tail);
  if (tl == 128) shaBlock(h, tail + 64);
  for (int k = 0; k < 8; ++k) {
    out[k * 4] = (uint8_t)(h[k] >> 24);
    out[k * 4 + 1] = (uint8_t)(h[k] >> 16);
    out[k * 4 + 2] = (uint8_t)(h[k] >> 8);
    out[k * 4 + 3] = (uint8_t)h[k];
  }
}

void deriveLinkKey(const uint8_t shared[32], const uint8_t deviceMac[6], const uint8_t nodeMac[6], uint8_t key[kKeyLen]) {
  // Fixed wire constant from before the rename: both sides must derive the same key.
  static const char kLabel[] = "ObsidianOS camera link";
  uint8_t buf[sizeof(kLabel) - 1 + 32 + 12];
  size_t n = 0;
  memcpy(buf + n, kLabel, sizeof(kLabel) - 1);
  n += sizeof(kLabel) - 1;
  memcpy(buf + n, shared, 32);
  n += 32;
  memcpy(buf + n, deviceMac, 6);
  n += 6;
  memcpy(buf + n, nodeMac, 6);
  n += 6;
  uint8_t h[32];
  sha256(buf, n, h);
  memcpy(key, h, kKeyLen);
}

void confirmTag(const uint8_t key[kKeyLen], uint8_t tag[kTagLen]) {
  uint8_t buf[kKeyLen + 7];
  memcpy(buf, key, kKeyLen);
  memcpy(buf + kKeyLen, "confirm", 7);
  uint8_t h[32];
  sha256(buf, sizeof(buf), h);
  memcpy(tag, h, kTagLen);
}

// ------------------------------------------------------------ chunking
bool chunkSlice(size_t frameLen, uint16_t i, size_t &offset, size_t &n) {
  uint16_t c = chunkCount(frameLen);
  if (frameLen == 0 || i >= c) return false;
  offset = (size_t)i * kChunkPayload;
  n = frameLen - offset < kChunkPayload ? frameLen - offset : kChunkPayload;
  return true;
}

void FrameAssembler::attach(uint8_t *buf, size_t cap) {
  buf_ = buf;
  cap_ = cap;
  reset();
}

void FrameAssembler::reset() {
  active_ = false;
  haveLast_ = false;
  got_ = count_ = 0;
  len_ = 0;
  memset(bits_, 0, sizeof(bits_));
}

void FrameAssembler::start(const ChunkHdr &h) {
  active_ = true;
  id_ = h.frameId;
  count_ = h.count;
  len_ = h.frameLen;
  crc_ = h.crc;
  flags_ = h.flags;
  res_ = h.res;
  got_ = 0;
  memset(bits_, 0, sizeof(bits_));
}

FrameAssembler::Add FrameAssembler::add(const ChunkHdr &h, const uint8_t *payload, size_t n) {
  size_t off, want;
  if (!buf_ || h.count == 0 || h.count > kMaxChunks || h.index >= h.count || chunkCount(h.frameLen) != h.count ||
      h.frameLen > cap_ || !chunkSlice(h.frameLen, h.index, off, want) || n != want || !payload)
    return Add::Invalid;
  if (active_ && h.frameId == id_) {
    if (h.count != count_ || h.frameLen != len_ || h.crc != crc_) return Add::Invalid;
  } else if (active_ && newerId(h.frameId, id_)) {
    ++dropped_;
    start(h);
  } else if (active_) {
    return Add::Stale;
  } else {
    if (haveLast_ && !newerId(h.frameId, lastDone_)) return Add::Stale;
    start(h);
  }
  uint8_t bit = (uint8_t)(1u << (h.index & 7));
  if (bits_[h.index >> 3] & bit) return Add::Duplicate;
  bits_[h.index >> 3] |= bit;
  memcpy(buf_ + off, payload, n);
  if (++got_ < count_) return Add::Accepted;
  active_ = false;
  haveLast_ = true;
  lastDone_ = id_;
  return crc32(buf_, len_) == crc_ ? Add::Complete : Add::Corrupt;
}

int FrameAssembler::missing(uint16_t *out, int max) const {
  if (!active_) return 0;
  int k = 0;
  for (uint16_t i = 0; i < count_ && k < max; ++i)
    if (!(bits_[i >> 3] & (1u << (i & 7)))) out[k++] = i;
  return k;
}

// ------------------------------------------------------------ channel scan
void ChannelScan::begin(uint32_t now, uint8_t startChannel) {
  if (startChannel < kFirstChannel || startChannel > kLastChannel) startChannel = kFirstChannel;
  sweeps_ = 0;
  rescan(now, startChannel);
}

void ChannelScan::rescan(uint32_t now, uint8_t from) {
  state_ = State::Scanning;
  ch_ = from;
  sweepStart_ = from;
  since_ = now;
  lastAnnounce_ = now;
  pendingSet_ = true;
  pendingAnnounce_ = true;
  memset(replies_, 0, sizeof(replies_));
}

void ChannelScan::lock(uint8_t ch, uint32_t now) {
  if (ch != ch_) pendingSet_ = true; // the radio is already on ch_
  state_ = State::Locked;
  ch_ = ch;
  since_ = now;
  lastAnnounce_ = now;
}

ChannelScan::Step ChannelScan::tick(uint32_t now) {
  if (state_ == State::Scanning) {
    if (now - since_ >= kDwellMs) {
      uint8_t next = ch_ >= kLastChannel ? kFirstChannel : (uint8_t)(ch_ + 1);
      if (next == sweepStart_) {
        ++sweeps_;
        uint8_t best = 0;
        for (uint8_t c = kFirstChannel; c <= kLastChannel; ++c)
          if (replies_[c] > (best ? replies_[best] : 0)) best = c;
        if (best) {
          lock(best, now);
        } else {
          memset(replies_, 0, sizeof(replies_));
        }
      }
      if (state_ == State::Scanning) {
        ch_ = next;
        since_ = lastAnnounce_ = now;
        pendingSet_ = pendingAnnounce_ = true;
      }
    } else if (now - lastAnnounce_ >= kDwellMs / 2) {
      lastAnnounce_ = now; // a second Hello per channel in case the first was lost
      pendingAnnounce_ = true;
    }
  } else {
    if (now - since_ > kLinkTimeoutMs) {
      rescan(now, ch_);
    } else if (now - lastAnnounce_ >= kHeartbeatMs) {
      lastAnnounce_ = now; // keep announcing so devices that arrive later find the node
      pendingAnnounce_ = true;
    }
  }
  Step s;
  s.setChannel = pendingSet_;
  s.announce = pendingAnnounce_;
  pendingSet_ = pendingAnnounce_ = false;
  return s;
}

void ChannelScan::onReply(uint8_t channel, bool trusted, uint32_t now) {
  if (channel < kFirstChannel || channel > kLastChannel || channel != ch_) return;
  if (state_ == State::Scanning) {
    if (replies_[channel] < 255) ++replies_[channel];
    if (trusted) lock(channel, now);
  } else {
    since_ = now;
  }
}

void ChannelScan::onTraffic(uint32_t now) {
  if (state_ == State::Locked) since_ = now;
  else lock(ch_, now); // a paired device reached us on the channel we are on
}

void ChannelScan::onChannelReport(uint8_t channel, uint32_t now) {
  if (channel < kFirstChannel || channel > kLastChannel) return;
  if (state_ == State::Locked && channel == ch_) {
    reportCh_ = 0;
    since_ = now;
    return;
  }
  if (channel != reportCh_) { // first report of this channel: wait for another
    reportCh_ = channel;
    return;
  }
  reportCh_ = 0;
  lock(channel, now);
}

// ------------------------------------------------------------ flow control
void RateControl::begin(uint8_t maxQuality, uint8_t maxFps) {
  setLimits(maxQuality, maxFps);
  q_ = (uint8_t)(maxQ_ * 3 / 4 < kMinQuality ? kMinQuality : maxQ_ * 3 / 4);
  fps_ = maxFps_ < 8 ? maxFps_ : 8;
  goodRun_ = 0;
}

void RateControl::setLimits(uint8_t maxQuality, uint8_t maxFps) {
  maxQ_ = maxQuality < kMinQuality ? kMinQuality : maxQuality > 95 ? 95 : maxQuality;
  maxFps_ = maxFps < kMinFps ? kMinFps : maxFps > 30 ? 30 : maxFps;
  if (q_ > maxQ_) q_ = maxQ_;
  if (fps_ > maxFps_) fps_ = maxFps_;
  if (q_ < kMinQuality) q_ = kMinQuality;
  if (fps_ < kMinFps) fps_ = kMinFps;
}

void RateControl::degrade() {
  goodRun_ = 0;
  constexpr uint8_t kQualityFloor = 25; // below this, dropping frames looks better than more blocks
  if (q_ > kQualityFloor) q_ = (uint8_t)(q_ - 8 < kQualityFloor ? kQualityFloor : q_ - 8);
  else if (fps_ > kMinFps) fps_ = (uint8_t)(fps_ - 2 < kMinFps ? kMinFps : fps_ - 2);
  else if (q_ > kMinQuality) q_ = (uint8_t)(q_ - 5 < kMinQuality ? kMinQuality : q_ - 5);
}

void RateControl::onAck(uint32_t latencyMs, bool ok, bool slowDown) {
  if (!ok || latencyMs > kSlowMs) {
    degrade();
    return;
  }
  if (slowDown) { // the device is the bottleneck, not the link: fewer frames, same quality
    goodRun_ = 0;
    if (fps_ > kMinFps) fps_ = (uint8_t)(fps_ - 2 < kMinFps ? kMinFps : fps_ - 2);
    return;
  }
  if (latencyMs >= kFastMs) {
    goodRun_ = 0;
    return;
  }
  if (++goodRun_ < 5) return;
  goodRun_ = 0;
  if (fps_ < maxFps_) ++fps_;
  else if (q_ < maxQ_) q_ = (uint8_t)(q_ + 4 > maxQ_ ? maxQ_ : q_ + 4);
}

void RateControl::onTimeout() { degrade(); }

} // namespace cam
} // namespace oslogic
