// Camera node protocol tests (os_logic/camproto.h).
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unity.h>

#include "os_logic/camproto.h"

using namespace oslogic::cam;

namespace {
const uint8_t kNodeMac[6] = {0xDC, 0xDA, 0x0C, 0x77, 0xDE, 0x9C};
const uint8_t kDevMac[6] = {0xCC, 0x68, 0xC7, 0x8C, 0x83, 0xAC};

uint32_t s_rng = 12345;
uint32_t rnd() {
  s_rng = s_rng * 1103515245u + 12345u;
  return s_rng >> 8;
}

void hex(const uint8_t *d, size_t n, char *out) {
  static const char k[] = "0123456789abcdef";
  for (size_t i = 0; i < n; ++i) {
    out[2 * i] = k[d[i] >> 4];
    out[2 * i + 1] = k[d[i] & 15];
  }
  out[2 * n] = 0;
}
} // namespace

static void test_cam_crc_and_sha() {
  const char *s = "123456789";
  TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, crc32(reinterpret_cast<const uint8_t *>(s), 9));
  // chained in two parts gives the same value
  uint32_t c = crc32(reinterpret_cast<const uint8_t *>(s), 4);
  TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, crc32(reinterpret_cast<const uint8_t *>(s) + 4, 5, c));
  TEST_ASSERT_EQUAL_HEX32(0, crc32(nullptr, 0));

  uint8_t h[32];
  char x[65];
  sha256(reinterpret_cast<const uint8_t *>("abc"), 3, h);
  hex(h, 32, x);
  TEST_ASSERT_EQUAL_STRING("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", x);
  sha256(reinterpret_cast<const uint8_t *>(""), 0, h);
  hex(h, 32, x);
  TEST_ASSERT_EQUAL_STRING("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", x);
  const char *two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"; // 56 bytes: padding needs a 2nd block
  sha256(reinterpret_cast<const uint8_t *>(two), strlen(two), h);
  hex(h, 32, x);
  TEST_ASSERT_EQUAL_STRING("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", x);
  uint8_t big[1000];
  memset(big, 'a', sizeof(big));
  sha256(big, sizeof(big), h);
  hex(h, 32, x);
  TEST_ASSERT_EQUAL_STRING("41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3", x);

  // both sides derive the same key from the same shared secret; anything else changes it
  uint8_t shared[32], k1[kKeyLen], k2[kKeyLen], k3[kKeyLen];
  for (int i = 0; i < 32; ++i) shared[i] = (uint8_t)(i * 7 + 3);
  deriveLinkKey(shared, kDevMac, kNodeMac, k1);
  deriveLinkKey(shared, kDevMac, kNodeMac, k2);
  TEST_ASSERT_EQUAL_MEMORY(k1, k2, kKeyLen);
  deriveLinkKey(shared, kNodeMac, kDevMac, k3); // roles swapped
  TEST_ASSERT_FALSE(memcmp(k1, k3, kKeyLen) == 0);
  shared[5] ^= 1;
  deriveLinkKey(shared, kDevMac, kNodeMac, k3);
  TEST_ASSERT_FALSE(memcmp(k1, k3, kKeyLen) == 0);
  uint8_t t1[kTagLen], t2[kTagLen];
  confirmTag(k1, t1);
  confirmTag(k2, t2);
  TEST_ASSERT_EQUAL_MEMORY(t1, t2, kTagLen);
  confirmTag(k3, t2);
  TEST_ASSERT_FALSE(memcmp(t1, t2, kTagLen) == 0);
}

static void test_cam_packets() {
  uint8_t pkt[kEspNowMax];
  Hello h{};
  strcpy(h.name, "Cam-DE9C");
  memcpy(h.mac, kNodeMac, 6);
  h.caps = kCapQvga | kCapQqvga | kCapJpeg;
  h.busy = 1;
  size_t n = encodeHello(h, pkt, sizeof(pkt));
  TEST_ASSERT_EQUAL(kHeaderLen + 24, n);
  TEST_ASSERT_EQUAL_HEX8('C', pkt[0]);
  TEST_ASSERT_EQUAL_HEX8('M', pkt[1]);
  Type t;
  TEST_ASSERT_EQUAL(Decode::Ok, peek(pkt, n, t));
  TEST_ASSERT_EQUAL(Type::Hello, t);
  Hello h2{};
  TEST_ASSERT_EQUAL(Decode::Ok, decodeHello(pkt, n, h2));
  TEST_ASSERT_EQUAL_STRING("Cam-DE9C", h2.name);
  TEST_ASSERT_EQUAL_MEMORY(kNodeMac, h2.mac, 6);
  TEST_ASSERT_EQUAL(h.caps, h2.caps);
  TEST_ASSERT_EQUAL(1, h2.busy);
  // truncated, wrong type, wrong version, someone else's packet
  TEST_ASSERT_EQUAL(Decode::Short, decodeHello(pkt, n - 1, h2));
  Here here{};
  TEST_ASSERT_EQUAL(Decode::BadValue, decodeHere(pkt, n, here));
  pkt[2] = kVersion + 1;
  TEST_ASSERT_EQUAL(Decode::BadVersion, peek(pkt, n, t));
  TEST_ASSERT_EQUAL(Decode::BadVersion, decodeHello(pkt, n, h2));
  pkt[2] = kVersion;
  const uint8_t chat[] = {0x53, 0x4F, 1, 1, 0, 0, 0, 0}; // ChatService header (magic 0x4F53, little endian)
  TEST_ASSERT_EQUAL(Decode::NotOurs, peek(chat, sizeof(chat), t));
  TEST_ASSERT_EQUAL(Decode::NotOurs, peek(pkt, 1, t));
  TEST_ASSERT_EQUAL(Decode::Short, peek(pkt, 3, t));
  pkt[3] = 0;
  TEST_ASSERT_EQUAL(Decode::BadValue, peek(pkt, n, t));
  // a name with unprintable bytes is cleaned, a 16-character name fits exactly
  strcpy(h.name, "0123456789ABCDEF");
  n = encodeHello(h, pkt, sizeof(pkt));
  pkt[kHeaderLen + 3] = 0x07;
  TEST_ASSERT_EQUAL(Decode::Ok, decodeHello(pkt, n, h2));
  TEST_ASSERT_EQUAL_STRING("012?456789ABCDEF", h2.name);

  Here r{};
  memcpy(r.target, kNodeMac, 6);
  memcpy(r.mac, kDevMac, 6);
  strcpy(r.nick, "Juri");
  r.channel = 6;
  r.trusted = 1;
  n = encodeHere(r, pkt, sizeof(pkt));
  Here r2{};
  TEST_ASSERT_EQUAL(Decode::Ok, decodeHere(pkt, n, r2));
  TEST_ASSERT_EQUAL_MEMORY(kNodeMac, r2.target, 6);
  TEST_ASSERT_EQUAL_MEMORY(kDevMac, r2.mac, 6);
  TEST_ASSERT_EQUAL_STRING("Juri", r2.nick);
  TEST_ASSERT_EQUAL(6, r2.channel);
  TEST_ASSERT_EQUAL(1, r2.trusted);
  r.channel = 0; // not a Wi-Fi channel
  n = encodeHere(r, pkt, sizeof(pkt));
  TEST_ASSERT_EQUAL(Decode::BadValue, decodeHere(pkt, n, r2));

  PairReq pr{};
  memcpy(pr.target, kNodeMac, 6);
  memcpy(pr.mac, kDevMac, 6);
  strcpy(pr.nick, "Juri");
  for (int i = 0; i < 32; ++i) pr.pub[i] = (uint8_t)(200 - i);
  n = encodePairReq(pr, pkt, sizeof(pkt));
  PairReq pr2{};
  TEST_ASSERT_EQUAL(Decode::Ok, decodePairReq(pkt, n, pr2));
  TEST_ASSERT_EQUAL_MEMORY(pr.pub, pr2.pub, 32);

  PairAck pa{};
  memcpy(pa.target, kDevMac, 6);
  memcpy(pa.mac, kNodeMac, 6);
  pa.status = (uint8_t)PairStatus::Full;
  for (int i = 0; i < 8; ++i) pa.tag[i] = (uint8_t)i;
  n = encodePairAck(pa, pkt, sizeof(pkt));
  PairAck pa2{};
  TEST_ASSERT_EQUAL(Decode::Ok, decodePairAck(pkt, n, pa2));
  TEST_ASSERT_EQUAL((uint8_t)PairStatus::Full, pa2.status);
  TEST_ASSERT_EQUAL_MEMORY(pa.tag, pa2.tag, 8);
  pa.status = (uint8_t)PairStatus::Closed + 1;
  n = encodePairAck(pa, pkt, sizeof(pkt));
  TEST_ASSERT_EQUAL(Decode::BadValue, decodePairAck(pkt, n, pa2));

  Beat b{(uint8_t)NodeState::Streaming, 11, 12, 55, (uint8_t)Res::Qqvga, 3, 26};
  n = encodeBeat(b, pkt, sizeof(pkt));
  Beat b2{};
  TEST_ASSERT_EQUAL(Decode::Ok, decodeBeat(pkt, n, b2));
  TEST_ASSERT_EQUAL(11, b2.channel);
  TEST_ASSERT_EQUAL(12, b2.fps);
  TEST_ASSERT_EQUAL(55, b2.quality);
  TEST_ASSERT_EQUAL((uint8_t)Res::Qqvga, b2.res);
  TEST_ASSERT_EQUAL(3, b2.flags);
  TEST_ASSERT_EQUAL(26, b2.rate);
  b.res = (uint8_t)Res::Vga;
  n = encodeBeat(b, pkt, sizeof(pkt));
  TEST_ASSERT_EQUAL(Decode::Ok, decodeBeat(pkt, n, b2));
  TEST_ASSERT_EQUAL((uint8_t)Res::Vga, b2.res);
  b.res = kResCount; // unknown size
  n = encodeBeat(b, pkt, sizeof(pkt));
  TEST_ASSERT_EQUAL(Decode::BadValue, decodeBeat(pkt, n, b2));
  b.res = (uint8_t)Res::Qqvga;

  Cmd cmd{0xBEEF, (uint8_t)CmdId::Start, (uint8_t)Res::Qvga, 60};
  n = encodeCmd(cmd, pkt, sizeof(pkt));
  Cmd c2{};
  TEST_ASSERT_EQUAL(Decode::Ok, decodeCmd(pkt, n, c2));
  TEST_ASSERT_EQUAL_HEX16(0xBEEF, c2.seq);
  TEST_ASSERT_EQUAL((uint8_t)CmdId::Start, c2.id);
  TEST_ASSERT_EQUAL(60, c2.arg1);
  cmd.id = 99;
  n = encodeCmd(cmd, pkt, sizeof(pkt));
  TEST_ASSERT_EQUAL(Decode::BadValue, decodeCmd(pkt, n, c2));
  Cmd radio{3, (uint8_t)CmdId::SetRadio, (uint8_t)RadioMode::MaxSpeed, 0};
  n = encodeCmd(radio, pkt, sizeof(pkt));
  TEST_ASSERT_EQUAL(Decode::Ok, decodeCmd(pkt, n, c2));
  TEST_ASSERT_EQUAL((uint8_t)CmdId::SetRadio, c2.id);
  TEST_ASSERT_EQUAL((uint8_t)RadioMode::MaxSpeed, c2.arg0);
  Cmd snap{4, (uint8_t)CmdId::Snapshot, (uint8_t)Res::Vga, (uint8_t)SnapFormat::Raw};
  n = encodeCmd(snap, pkt, sizeof(pkt));
  TEST_ASSERT_EQUAL(Decode::Ok, decodeCmd(pkt, n, c2));
  TEST_ASSERT_EQUAL((uint8_t)Res::Vga, c2.arg0);
  TEST_ASSERT_EQUAL((uint8_t)SnapFormat::Raw, c2.arg1);

  CmdReply cr{7, (uint8_t)CmdId::Start, (uint8_t)CmdStatus::Busy};
  n = encodeCmdReply(cr, pkt, sizeof(pkt));
  CmdReply cr2{};
  TEST_ASSERT_EQUAL(Decode::Ok, decodeCmdReply(pkt, n, cr2));
  TEST_ASSERT_EQUAL((uint8_t)CmdStatus::Busy, cr2.status);

  FrameAck fa{513, 1, (uint8_t)AckHint::SlowDown, 47};
  n = encodeFrameAck(fa, pkt, sizeof(pkt));
  FrameAck fa2{};
  TEST_ASSERT_EQUAL(Decode::Ok, decodeFrameAck(pkt, n, fa2));
  TEST_ASSERT_EQUAL(513, fa2.frameId);
  TEST_ASSERT_EQUAL((uint8_t)AckHint::SlowDown, fa2.hint);
  TEST_ASSERT_EQUAL(47, fa2.busyMs);

  Resend rs{};
  rs.frameId = 9;
  rs.n = kResendMax;
  for (int i = 0; i < kResendMax; ++i) rs.idx[i] = (uint16_t)(i * 3);
  n = encodeResend(rs, pkt, sizeof(pkt));
  TEST_ASSERT_TRUE(n > 0 && n <= kCtrlMax); // control packets fit in kCtrlMax
  Resend rs2{};
  TEST_ASSERT_EQUAL(Decode::Ok, decodeResend(pkt, n, rs2));
  TEST_ASSERT_EQUAL(kResendMax, rs2.n);
  TEST_ASSERT_EQUAL(177, rs2.idx[59]);
  pkt[kHeaderLen + 2] = kResendMax + 1; // count larger than allowed
  TEST_ASSERT_EQUAL(Decode::BadValue, decodeResend(pkt, n, rs2));

  n = encodeForget(pkt, sizeof(pkt));
  TEST_ASSERT_EQUAL(kHeaderLen, n);
  TEST_ASSERT_EQUAL(Decode::Ok, peek(pkt, n, t));
  TEST_ASSERT_EQUAL(Type::Forget, t);
  TEST_ASSERT_EQUAL(0, encodeBeat(b, pkt, 5)); // buffer too small
}

static void test_cam_chunks() {
  // a frame of 4 x 1450 + 88 = 5888 bytes: 5 chunks
  constexpr size_t len = 4 * kChunkPayload + 88;
  TEST_ASSERT_EQUAL(1470, kHeaderLen + kChunkHeaderLen + kChunkPayload); // one full ESP-NOW v2 packet
  TEST_ASSERT_EQUAL(5, chunkCount(len));
  TEST_ASSERT_EQUAL(1, chunkCount(1));
  TEST_ASSERT_EQUAL(1, chunkCount(kChunkPayload));
  TEST_ASSERT_EQUAL(2, chunkCount(kChunkPayload + 1));
  size_t off, n;
  TEST_ASSERT_TRUE(chunkSlice(len, 4, off, n));
  TEST_ASSERT_EQUAL(4 * kChunkPayload, off);
  TEST_ASSERT_EQUAL(88, n);
  TEST_ASSERT_FALSE(chunkSlice(len, 5, off, n));
  TEST_ASSERT_FALSE(chunkSlice(0, 0, off, n));
  // a raw 640x480 frame (2 bytes per pixel) fits in one frame
  TEST_ASSERT_EQUAL(640, resWidth(Res::Vga));
  TEST_ASSERT_EQUAL(480, resHeight(Res::Vga));
  TEST_ASSERT_EQUAL(614400u, rawFrameLen(Res::Vga));
  TEST_ASSERT_TRUE(rawFrameLen(Res::Vga) <= kMaxFrameBytes);
  TEST_ASSERT_TRUE(chunkCount(rawFrameLen(Res::Vga)) <= kMaxChunks);
  TEST_ASSERT_FALSE(validRes(kResCount));

  uint8_t frame[len];
  for (size_t i = 0; i < len; ++i) frame[i] = (uint8_t)(rnd() & 0xFF);
  uint32_t crc = crc32(frame, len);
  uint8_t pkts[5][kEspNowMax];
  size_t plen[5];
  for (uint16_t i = 0; i < 5; ++i) {
    ChunkHdr h{77, i, 5, 0, (uint8_t)Res::Qvga, (uint32_t)len, crc};
    chunkSlice(len, i, off, n);
    plen[i] = encodeChunk(h, frame + off, n, pkts[i], kEspNowMax);
    TEST_ASSERT_TRUE(plen[i] > 0 && plen[i] <= kEspNowMax);
  }
  static uint8_t buf[kMaxFrameBytes];
  FrameAssembler fa;
  fa.attach(buf, sizeof(buf));
  auto feed = [&](int i) {
    ChunkHdr h;
    const uint8_t *p;
    size_t pn;
    TEST_ASSERT_EQUAL(Decode::Ok, decodeChunk(pkts[i], plen[i], h, p, pn));
    return fa.add(h, p, pn);
  };
  // out of order, with a duplicate
  TEST_ASSERT_EQUAL(FrameAssembler::Add::Accepted, feed(3));
  TEST_ASSERT_EQUAL(FrameAssembler::Add::Accepted, feed(0));
  TEST_ASSERT_EQUAL(FrameAssembler::Add::Duplicate, feed(0));
  TEST_ASSERT_EQUAL(FrameAssembler::Add::Accepted, feed(4));
  uint16_t miss[8];
  TEST_ASSERT_EQUAL(2, fa.missing(miss, 8));
  TEST_ASSERT_EQUAL(1, miss[0]);
  TEST_ASSERT_EQUAL(2, miss[1]);
  TEST_ASSERT_EQUAL(1, fa.missing(miss, 1));
  TEST_ASSERT_EQUAL(FrameAssembler::Add::Accepted, feed(2));
  TEST_ASSERT_EQUAL(FrameAssembler::Add::Complete, feed(1));
  TEST_ASSERT_EQUAL(len, fa.length());
  TEST_ASSERT_EQUAL_MEMORY(frame, fa.data(), len);
  // late duplicates of the finished frame are stale, never a second frame
  TEST_ASSERT_EQUAL(FrameAssembler::Add::Stale, feed(2));
  TEST_ASSERT_EQUAL(0, fa.missing(miss, 8));

  // missing chunk: a newer frame drops the unfinished one
  auto mk = [&](uint16_t id, uint16_t i, const uint8_t *data, uint32_t c, uint8_t *out) {
    ChunkHdr h{id, i, 5, 0, 0, (uint32_t)len, c};
    chunkSlice(len, i, off, n);
    return encodeChunk(h, data + off, n, out, kEspNowMax);
  };
  auto feedPkt = [&](const uint8_t *p, size_t pl) {
    ChunkHdr h;
    const uint8_t *pp;
    size_t pn;
    TEST_ASSERT_EQUAL(Decode::Ok, decodeChunk(p, pl, h, pp, pn));
    return fa.add(h, pp, pn);
  };
  uint8_t pk[kEspNowMax];
  for (uint16_t i = 0; i < 4; ++i) {
    size_t pl = mk(78, i, frame, crc, pk);
    TEST_ASSERT_EQUAL(FrameAssembler::Add::Accepted, feedPkt(pk, pl));
  }
  size_t pl = mk(79, 0, frame, crc, pk);
  TEST_ASSERT_EQUAL(FrameAssembler::Add::Accepted, feedPkt(pk, pl));
  TEST_ASSERT_EQUAL(1u, fa.dropped());
  TEST_ASSERT_EQUAL(79, fa.frameId());
  pl = mk(78, 4, frame, crc, pk); // the last chunk of the dropped frame arrives too late
  TEST_ASSERT_EQUAL(FrameAssembler::Add::Stale, feedPkt(pk, pl));

  // corrupt chunk: the CRC catches it and the frame is not delivered
  fa.reset();
  uint8_t bad[len];
  memcpy(bad, frame, len);
  bad[2 * kChunkPayload + 10] ^= 0x10; // inside chunk 2
  for (uint16_t i = 0; i < 5; ++i) {
    pl = mk(80, i, i == 2 ? bad : frame, crc, pk);
    FrameAssembler::Add a = feedPkt(pk, pl);
    TEST_ASSERT_EQUAL(i < 4 ? FrameAssembler::Add::Accepted : FrameAssembler::Add::Corrupt, a);
  }
  // frame ids wrap around 65535 -> 0
  fa.reset();
  pl = mk(65535, 0, frame, crc, pk);
  TEST_ASSERT_EQUAL(FrameAssembler::Add::Accepted, feedPkt(pk, pl));
  pl = mk(0, 0, frame, crc, pk);
  TEST_ASSERT_EQUAL(FrameAssembler::Add::Accepted, feedPkt(pk, pl));
  TEST_ASSERT_EQUAL(0, fa.frameId());
  TEST_ASSERT_TRUE(newerId(0, 65535));
  TEST_ASSERT_FALSE(newerId(65535, 0));

  // inconsistent headers are refused
  ChunkHdr h{90, 0, 5, 0, 0, (uint32_t)len, crc};
  TEST_ASSERT_EQUAL(FrameAssembler::Add::Invalid, fa.add(h, frame, 100)); // wrong payload size
  h.count = 4;
  TEST_ASSERT_EQUAL(FrameAssembler::Add::Invalid, fa.add(h, frame, kChunkPayload)); // count does not match the length
  ChunkHdr big{91, 0, kMaxChunks, 0, 0, (uint32_t)kMaxFrameBytes, 0};
  FrameAssembler small;
  uint8_t tiny[100];
  small.attach(tiny, sizeof(tiny));
  TEST_ASSERT_EQUAL(FrameAssembler::Add::Invalid, small.add(big, frame, kChunkPayload)); // larger than the buffer
  // decodeChunk refuses a payload that does not match the header
  pl = mk(92, 4, frame, crc, pk);
  ChunkHdr dh;
  const uint8_t *dp;
  size_t dn;
  TEST_ASSERT_EQUAL(Decode::Short, decodeChunk(pk, pl - 1, dh, dp, dn));
  pk[kHeaderLen + 2] = 9; // index 9 of 5
  TEST_ASSERT_EQUAL(Decode::BadValue, decodeChunk(pk, pl, dh, dp, dn));

  // a 60 KB frame with shuffled order and duplicates arrives intact
  const size_t blen = 60000;
  uint8_t *f = static_cast<uint8_t *>(malloc(blen));
  for (size_t i = 0; i < blen; ++i) f[i] = (uint8_t)(rnd() >> 3);
  uint32_t bcrc = crc32(f, blen);
  uint16_t cnt = chunkCount(blen);
  uint16_t order[kMaxChunks];
  for (uint16_t i = 0; i < cnt; ++i) order[i] = i;
  for (int i = cnt - 1; i > 0; --i) {
    int j = (int)(rnd() % (uint32_t)(i + 1));
    uint16_t t = order[i];
    order[i] = order[j];
    order[j] = t;
  }
  fa.reset();
  FrameAssembler::Add last = FrameAssembler::Add::Invalid;
  for (uint16_t k = 0; k < cnt; ++k) {
    uint16_t i = order[k];
    ChunkHdr ch{200, i, cnt, kChunkSnapshot, 0, (uint32_t)blen, bcrc};
    chunkSlice(blen, i, off, n);
    last = fa.add(ch, f + off, n);
    if (k % 7 == 0 && k + 1 < cnt) TEST_ASSERT_EQUAL(FrameAssembler::Add::Duplicate, fa.add(ch, f + off, n));
  }
  TEST_ASSERT_EQUAL(FrameAssembler::Add::Complete, last);
  TEST_ASSERT_TRUE(fa.snapshot());
  TEST_ASSERT_EQUAL_MEMORY(f, fa.data(), blen);
  free(f);
}

static void test_cam_channel_scan() {
  ChannelScan sc;
  uint32_t t = 1000;
  sc.begin(t);
  ChannelScan::Step s = sc.tick(t);
  TEST_ASSERT_TRUE(s.setChannel);
  TEST_ASSERT_TRUE(s.announce);
  TEST_ASSERT_EQUAL(1, sc.channel());
  TEST_ASSERT_EQUAL(ChannelScan::State::Scanning, sc.state());
  // a second Hello halfway through the dwell, then the next channel
  s = sc.tick(t + kDwellMs / 2);
  TEST_ASSERT_FALSE(s.setChannel);
  TEST_ASSERT_TRUE(s.announce);
  s = sc.tick(t + kDwellMs);
  TEST_ASSERT_TRUE(s.setChannel);
  TEST_ASSERT_EQUAL(2, sc.channel());
  // an untrusted reply on channel 2 does not lock at once; a full sweep without a trusted one picks channel 2
  sc.onReply(2, false, t + kDwellMs + 10);
  sc.onReply(5, false, t + kDwellMs + 10); // not the channel we are on: ignored
  for (int i = 2; i <= 13; ++i) s = sc.tick(t + (uint32_t)i * kDwellMs);
  TEST_ASSERT_EQUAL(ChannelScan::State::Locked, sc.state());
  TEST_ASSERT_EQUAL(2, sc.channel());
  TEST_ASSERT_TRUE(s.setChannel);
  TEST_ASSERT_EQUAL(1u, sc.sweeps());
  // locked: keeps announcing every heartbeat; silence for longer than the timeout rescans from the same channel
  t += 13 * kDwellMs;
  s = sc.tick(t + kHeartbeatMs);
  TEST_ASSERT_TRUE(s.announce);
  TEST_ASSERT_FALSE(s.setChannel);
  sc.onTraffic(t + 5000);
  s = sc.tick(t + 5000 + kLinkTimeoutMs);
  TEST_ASSERT_EQUAL(ChannelScan::State::Locked, sc.state());
  s = sc.tick(t + 5001 + kLinkTimeoutMs);
  TEST_ASSERT_EQUAL(ChannelScan::State::Scanning, sc.state());
  TEST_ASSERT_EQUAL(2, sc.channel());
  TEST_ASSERT_TRUE(s.setChannel && s.announce);
  // a trusted reply locks immediately
  t += 5001 + kLinkTimeoutMs;
  s = sc.tick(t + kDwellMs);
  TEST_ASSERT_EQUAL(3, sc.channel());
  sc.onReply(3, true, t + kDwellMs + 5);
  TEST_ASSERT_EQUAL(ChannelScan::State::Locked, sc.state());
  TEST_ASSERT_EQUAL(3, sc.channel());
  s = sc.tick(t + kDwellMs + 6);
  TEST_ASSERT_FALSE(s.setChannel); // already on channel 3
  // one stray report (the device's radio briefly elsewhere) does not move the node
  sc.onChannelReport(1, t + 2000);
  TEST_ASSERT_EQUAL(3, sc.channel());
  sc.onChannelReport(3, t + 2100); // back to normal: the stray report is forgotten
  sc.onChannelReport(1, t + 2200);
  TEST_ASSERT_EQUAL(3, sc.channel());
  sc.onChannelReport(3, t + 2300);
  // the device moved (joined a router on channel 11) and says so twice
  sc.onChannelReport(11, t + 2900);
  TEST_ASSERT_EQUAL(3, sc.channel());
  sc.onChannelReport(11, t + 3000);
  TEST_ASSERT_EQUAL(11, sc.channel());
  s = sc.tick(t + 3001);
  TEST_ASSERT_TRUE(s.setChannel);
  sc.onChannelReport(11, t + 3500); // same channel: just keeps the link alive
  s = sc.tick(t + 3501);
  TEST_ASSERT_FALSE(s.setChannel);
  sc.onChannelReport(0, t + 3600); // invalid: ignored
  TEST_ASSERT_EQUAL(11, sc.channel());
  // wrap-around: scanning from 13 goes to 1
  ChannelScan s2;
  s2.begin(0, 13);
  s2.tick(0);
  s2.tick(kDwellMs);
  TEST_ASSERT_EQUAL(1, s2.channel());
  // nothing heard during a whole sweep: keep scanning
  for (int i = 2; i <= 30; ++i) s2.tick((uint32_t)i * kDwellMs);
  TEST_ASSERT_EQUAL(ChannelScan::State::Scanning, s2.state());
  TEST_ASSERT_EQUAL(2u, s2.sweeps());
  // traffic from a paired device while scanning locks on the current channel
  uint8_t here = s2.channel();
  s2.onTraffic(31 * kDwellMs);
  TEST_ASSERT_EQUAL(ChannelScan::State::Locked, s2.state());
  TEST_ASSERT_EQUAL(here, s2.channel());
}

static void test_cam_rate_control() {
  RateControl rc;
  rc.begin(60, 15);
  TEST_ASSERT_EQUAL(45, rc.quality());
  TEST_ASSERT_EQUAL(8, rc.fps());
  // slow acks lower the quality first (to 25), then the frame rate
  rc.onAck(400, true, false);
  TEST_ASSERT_EQUAL(37, rc.quality());
  // a slow-down hint (the device cannot show frames that fast) lowers only the frame rate
  rc.onAck(50, true, true);
  TEST_ASSERT_EQUAL(37, rc.quality());
  TEST_ASSERT_EQUAL(6, rc.fps());
  rc.onTimeout();
  TEST_ASSERT_EQUAL(29, rc.quality());
  rc.onTimeout();
  TEST_ASSERT_EQUAL(25, rc.quality());
  TEST_ASSERT_EQUAL(6, rc.fps());
  rc.onAck(100, false, false); // dropped frame
  TEST_ASSERT_EQUAL(4, rc.fps());
  for (int i = 0; i < 10; ++i) rc.onTimeout();
  TEST_ASSERT_EQUAL(RateControl::kMinFps, rc.fps());
  TEST_ASSERT_EQUAL(RateControl::kMinQuality, rc.quality());
  // fast acks: every 5th raises the frame rate up to the limit, then the quality
  for (int i = 0; i < 4; ++i) rc.onAck(40, true, false);
  TEST_ASSERT_EQUAL(2, rc.fps());
  rc.onAck(40, true, false);
  TEST_ASSERT_EQUAL(3, rc.fps());
  for (int i = 0; i < 5 * 20; ++i) rc.onAck(40, true, false);
  TEST_ASSERT_EQUAL(15, rc.fps());
  TEST_ASSERT_EQUAL(42, rc.quality()); // 20 raises: 12 for the frame rate, then 8 x 4 for the quality
  // medium acks keep things as they are
  for (int i = 0; i < 20; ++i) rc.onAck(180, true, false);
  TEST_ASSERT_EQUAL(15, rc.fps());
  TEST_ASSERT_EQUAL(42, rc.quality());
  for (int i = 0; i < 200; ++i) rc.onAck(10, true, false);
  TEST_ASSERT_EQUAL(60, rc.quality());
  // new limits clamp at once; out-of-range limits are clamped
  rc.setLimits(40, 5);
  TEST_ASSERT_EQUAL(40, rc.quality());
  TEST_ASSERT_EQUAL(5, rc.fps());
  TEST_ASSERT_EQUAL(200u, rc.frameIntervalMs());
  rc.setLimits(200, 0);
  rc.begin(200, 100);
  TEST_ASSERT_TRUE(rc.quality() <= 95);
  TEST_ASSERT_TRUE(rc.fps() <= 30);
}

void runCamTests() {
  RUN_TEST(test_cam_crc_and_sha);
  RUN_TEST(test_cam_packets);
  RUN_TEST(test_cam_chunks);
  RUN_TEST(test_cam_channel_scan);
  RUN_TEST(test_cam_rate_control);
}
