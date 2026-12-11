// Music player logic: equalizer filters and MP3/ID3 metadata.
#include <math.h>
#include <string.h>
#include <unity.h>

#include <vector>

#include "os_logic/eq.h"
#include "os_logic/flacmeta.h"
#include "os_logic/mp3meta.h"
#include "os_logic/playqueue.h"
#include "os_logic/touchcal.h"

using namespace oslogic;

// ---------------------------------------------------------------- equalizer
static void test_eq_peaking_and_shelves() {
  Biquad b = biquadPeaking(44100, 1000, 6.0f, 1.0f);
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 6.0f, biquadResponseDb(b, 1000, 44100));
  TEST_ASSERT_FLOAT_WITHIN(0.3f, 0.0f, biquadResponseDb(b, 15000, 44100));
  Biquad cut = biquadPeaking(44100, 400, -9.0f, 1.0f);
  TEST_ASSERT_FLOAT_WITHIN(0.05f, -9.0f, biquadResponseDb(cut, 400, 44100));
  Biquad lo = biquadLowShelf(44100, 100, 6.0f);
  TEST_ASSERT_FLOAT_WITHIN(0.2f, 6.0f, biquadResponseDb(lo, 20, 44100));
  TEST_ASSERT_FLOAT_WITHIN(0.2f, 0.0f, biquadResponseDb(lo, 5000, 44100));
  Biquad hi = biquadHighShelf(44100, 8000, 3.0f);
  TEST_ASSERT_FLOAT_WITHIN(0.3f, 3.0f, biquadResponseDb(hi, 18000, 44100));
  TEST_ASSERT_FLOAT_WITHIN(0.2f, 0.0f, biquadResponseDb(hi, 200, 44100));
}

static void test_eq_presets_and_config() {
  TEST_ASSERT_EQUAL_STRING("Flat", eqPresetName(0));
  TEST_ASSERT_EQUAL_STRING("Rock", eqPresetName(2));
  TEST_ASSERT_EQUAL_STRING("Custom", eqPresetName(kEqPresetCount));
  int8_t g[kEqBands];
  for (int p = 0; p < kEqPresetCount; ++p) {
    eqPresetGains(p, g);
    for (int i = 0; i < kEqBands; ++i) TEST_ASSERT_TRUE(g[i] >= -kEqMaxDb && g[i] <= kEqMaxDb);
  }
  EqSettings s = eqDefaults();
  s.on = 1;
  Equalizer eq;
  eq.configure(s, 44100);
  TEST_ASSERT_FALSE(eq.active()); // flat = bypass
  s.gain[6] = 12;
  eq.configure(s, 22050); // 12 kHz is above what a 22 kHz file holds
  TEST_ASSERT_FALSE(eq.active());
  s.gain[6] = 0;
  s.bass = 1;
  eq.configure(s, 44100);
  TEST_ASSERT_TRUE(eq.active());
  // pre-gain keeps the loudest frequency at 0 dB
  s.preset = 2;
  eqPresetGains(2, s.gain);
  s.loudness = 1;
  eq.configure(s, 48000);
  float peak = -100;
  for (float f = 25; f < 20000; f *= 1.05f) {
    float d = eq.responseDb(f);
    if (d > peak) peak = d;
  }
  TEST_ASSERT_TRUE(peak <= 0.1f);
  TEST_ASSERT_TRUE(peak > -1.0f);
  s.gain[0] = 40;
  s.preset = 99;
  eqSanitize(s);
  TEST_ASSERT_EQUAL(kEqMaxDb, s.gain[0]);
  TEST_ASSERT_EQUAL(kEqPresetCount, s.preset);
}

static int peakAfterSettle(Equalizer &eq, float freq) {
  const int n = 8820;
  std::vector<int16_t> buf(n * 2);
  for (int i = 0; i < n; ++i) {
    int16_t v = (int16_t)lrintf(10000.0f * sinf(2.0f * 3.14159265f * freq * i / 44100.0f));
    buf[i * 2] = buf[i * 2 + 1] = v;
  }
  eq.reset();
  eq.process(buf.data(), n);
  int peak = 0;
  for (int i = n / 2; i < n; ++i) {
    int a = buf[i * 2] < 0 ? -buf[i * 2] : buf[i * 2];
    if (a > peak) peak = a;
  }
  return peak;
}

static void test_eq_process() {
  EqSettings s = eqDefaults();
  s.on = 1;
  s.gain[3] = 12; // +12 dB at 1 kHz, pre-gain brings it back to 0 dB
  Equalizer eq;
  eq.configure(s, 44100);
  TEST_ASSERT_FLOAT_WITHIN(0.02f, 0.251f, eq.preGain());
  TEST_ASSERT_INT_WITHIN(400, 10000, peakAfterSettle(eq, 1000));
  TEST_ASSERT_INT_WITHIN(300, 2512, peakAfterSettle(eq, 60)); // everything else is 12 dB quieter
}

// ---------------------------------------------------------------- MP3 / ID3
struct Mem {
  std::vector<uint8_t> d;
};

static size_t memRead(void *ctx, uint32_t off, uint8_t *buf, size_t len) {
  Mem *m = static_cast<Mem *>(ctx);
  if (off >= m->d.size()) return 0;
  size_t n = m->d.size() - off < len ? m->d.size() - off : len;
  memcpy(buf, m->d.data() + off, n);
  return n;
}

static void put32(std::vector<uint8_t> &v, uint32_t x) {
  v.push_back((uint8_t)(x >> 24));
  v.push_back((uint8_t)(x >> 16));
  v.push_back((uint8_t)(x >> 8));
  v.push_back((uint8_t)x);
}

static void frame23(std::vector<uint8_t> &tag, const char *id, const std::vector<uint8_t> &body) {
  tag.insert(tag.end(), id, id + 4);
  put32(tag, (uint32_t)body.size());
  tag.push_back(0);
  tag.push_back(0);
  tag.insert(tag.end(), body.begin(), body.end());
}

static std::vector<uint8_t> text0(const char *s) {
  std::vector<uint8_t> b{0};
  b.insert(b.end(), s, s + strlen(s));
  return b;
}

static void test_mp3_header() {
  const uint8_t h1[4] = {0xFF, 0xFB, 0x90, 0x64};
  Mp3Frame f;
  TEST_ASSERT_TRUE(parseMp3Header(h1, f));
  TEST_ASSERT_EQUAL(1, f.version);
  TEST_ASSERT_EQUAL(3, f.layer);
  TEST_ASSERT_EQUAL_UINT32(128000, f.bitrate);
  TEST_ASSERT_EQUAL_UINT32(44100, f.rate);
  TEST_ASSERT_EQUAL(2, f.channels);
  TEST_ASSERT_EQUAL(1152, f.samples);
  TEST_ASSERT_EQUAL_UINT32(417, f.length);
  const uint8_t h2[4] = {0xFF, 0xF3, 0x50, 0xC4}; // MPEG-2 layer III, 40 kbps, 22.05 kHz, mono
  TEST_ASSERT_TRUE(parseMp3Header(h2, f));
  TEST_ASSERT_EQUAL(2, f.version);
  TEST_ASSERT_EQUAL_UINT32(40000, f.bitrate);
  TEST_ASSERT_EQUAL_UINT32(22050, f.rate);
  TEST_ASSERT_EQUAL(1, f.channels);
  TEST_ASSERT_EQUAL(576, f.samples);
  TEST_ASSERT_EQUAL_UINT32(130, f.length);
  const uint8_t bad[4] = {0xFF, 0xFB, 0xF0, 0x64}; // bitrate index 15
  TEST_ASSERT_FALSE(parseMp3Header(bad, f));
}

static void test_id3_and_xing() {
  Mem m;
  std::vector<uint8_t> tag;
  frame23(tag, "TIT2", text0("Hello"));
  std::vector<uint8_t> artist{1, 0xFF, 0xFE, 'W', 0, 0xF6, 0, 'r', 0, 'l', 0, 'd', 0}; // UTF-16LE "Wörld"
  frame23(tag, "TPE1", artist);
  frame23(tag, "TALB", text0("Night Drive"));
  frame23(tag, "TCON", text0("(17)"));
  frame23(tag, "TRCK", text0("3/12"));
  std::vector<uint8_t> apic = text0("image/jpeg");
  apic.push_back(0);    // mime terminator
  apic.push_back(3);    // front cover
  apic.push_back('c');  // description "c"
  apic.push_back(0);
  const uint8_t jpg[] = {0xFF, 0xD8, 0xFF, 0xE0, 1, 2, 3, 4, 5, 6};
  apic.insert(apic.end(), jpg, jpg + sizeof(jpg));
  frame23(tag, "APIC", apic);
  tag.insert(tag.end(), 10, 0); // padding
  uint32_t sz = (uint32_t)tag.size();
  const uint8_t hdr[10] = {'I', 'D', '3', 3, 0, 0, (uint8_t)((sz >> 21) & 0x7F), (uint8_t)((sz >> 14) & 0x7F),
                           (uint8_t)((sz >> 7) & 0x7F), (uint8_t)(sz & 0x7F)};
  m.d.assign(hdr, hdr + 10);
  m.d.insert(m.d.end(), tag.begin(), tag.end());
  m.d.insert(m.d.end(), 7, 0x00); // junk before the first frame
  uint32_t audio = (uint32_t)m.d.size();
  // Xing frame, then 3 audio frames
  for (int fr = 0; fr < 4; ++fr) {
    std::vector<uint8_t> f(417, 0);
    f[0] = 0xFF, f[1] = 0xFB, f[2] = 0x90, f[3] = 0x64;
    if (fr == 0) {
      memcpy(&f[36], "Xing", 4);
      std::vector<uint8_t> x;
      put32(x, 0x7);
      put32(x, 1000);
      put32(x, 417000);
      for (int i = 0; i < 100; ++i) x.push_back((uint8_t)(i * 2));
      memcpy(&f[40], x.data(), x.size());
    }
    m.d.insert(m.d.end(), f.begin(), f.end());
  }
  Id3Info id;
  TEST_ASSERT_TRUE(readId3(memRead, &m, (uint32_t)m.d.size(), id));
  TEST_ASSERT_EQUAL_STRING("Hello", id.title);
  TEST_ASSERT_EQUAL_STRING("W\xC3\xB6rld", id.artist);
  TEST_ASSERT_EQUAL_STRING("Night Drive", id.album);
  TEST_ASSERT_EQUAL_STRING("Rock", id.genre);
  TEST_ASSERT_EQUAL(3, id.track);
  TEST_ASSERT_EQUAL_UINT32(10 + sz, id.tagSize);
  TEST_ASSERT_FALSE(id.artPng);
  TEST_ASSERT_EQUAL_UINT32(sizeof(jpg), id.artLen);
  TEST_ASSERT_EQUAL_HEX8(0xFF, m.d[id.artOffset]);
  TEST_ASSERT_EQUAL_HEX8(0xD8, m.d[id.artOffset + 1]);

  Mp3Info mi;
  TEST_ASSERT_TRUE(probeMp3(memRead, &m, (uint32_t)m.d.size(), id.tagSize, mi));
  TEST_ASSERT_EQUAL_UINT32(audio, mi.audioStart);
  TEST_ASSERT_TRUE(mi.vbr);
  TEST_ASSERT_TRUE(mi.hasToc);
  TEST_ASSERT_EQUAL_UINT32(1000, mi.frames);
  TEST_ASSERT_EQUAL_UINT32(26122, mi.durationMs); // 1000 * 1152 / 44100 s
  TEST_ASSERT_EQUAL_UINT32(417 * 4, mi.audioBytes); // Xing byte count larger than the file: ignored
  uint32_t mid = mp3SeekOffset(mi, mi.durationMs / 2);
  TEST_ASSERT_UINT32_WITHIN(3, audio + (uint32_t)(100.0 / 256.0 * mi.audioBytes), mid);
  TEST_ASSERT_EQUAL_UINT32(audio, mp3SeekOffset(mi, 0));
}

static void test_id3v1_only() {
  Mem m;
  m.d.assign(2000, 0);
  for (int fr = 0; fr < 4; ++fr) { // CBR frames at 100
    uint8_t *p = &m.d[100 + fr * 417];
    p[0] = 0xFF, p[1] = 0xFB, p[2] = 0x90, p[3] = 0x64;
  }
  uint8_t t[128] = {0};
  memcpy(t, "TAG", 3);
  memcpy(t + 3, "Old Song", 8);
  memcpy(t + 33, "Someone   ", 10);
  memcpy(t + 93, "1999", 4);
  t[126] = 5;
  t[127] = 13; // Pop
  m.d.insert(m.d.end(), t, t + 128);
  Id3Info id;
  TEST_ASSERT_TRUE(readId3(memRead, &m, (uint32_t)m.d.size(), id));
  TEST_ASSERT_EQUAL_STRING("Old Song", id.title);
  TEST_ASSERT_EQUAL_STRING("Someone", id.artist);
  TEST_ASSERT_EQUAL_STRING("Pop", id.genre);
  TEST_ASSERT_EQUAL(1999, id.year);
  TEST_ASSERT_EQUAL(5, id.track);
  TEST_ASSERT_EQUAL_UINT32(0, id.tagSize);
  Mp3Info mi;
  TEST_ASSERT_TRUE(probeMp3(memRead, &m, (uint32_t)m.d.size(), 0, mi));
  TEST_ASSERT_EQUAL_UINT32(100, mi.audioStart);
  TEST_ASSERT_FALSE(mi.vbr);
  TEST_ASSERT_EQUAL_UINT32(2000 - 100, mi.audioBytes); // the ID3v1 tag is not audio
  TEST_ASSERT_EQUAL_UINT32((2000 - 100) * 8000u / 128000u, mi.durationMs);
  Mem empty;
  empty.d.assign(500, 0x11);
  TEST_ASSERT_FALSE(readId3(memRead, &empty, 500, id));
  TEST_ASSERT_FALSE(probeMp3(memRead, &empty, 500, 0, mi));
}

static uint32_t s_rngState = 1;
static uint32_t testRand(uint32_t n) {
  s_rngState = s_rngState * 1103515245u + 12345u;
  return (s_rngState >> 8) % n;
}

static void expectQueue(const PlayQueue &q, std::vector<int> ids, int pos) {
  TEST_ASSERT_EQUAL_INT((int)ids.size(), q.count());
  for (size_t i = 0; i < ids.size(); ++i) TEST_ASSERT_EQUAL_INT(ids[i], q.at((int)i));
  TEST_ASSERT_EQUAL_INT(pos, q.pos());
}

void test_queue_basic_and_repeat() {
  PlayQueue q;
  TEST_ASSERT_EQUAL_INT(-1, q.current());
  TEST_ASSERT_EQUAL_INT(-1, q.step(1, Repeat::Off, true));
  const uint16_t ids[] = {10, 11, 12, 13};
  q.set(ids, 4, 2);
  expectQueue(q, {10, 11, 12, 13}, 2);
  TEST_ASSERT_EQUAL_INT(12, q.current());
  TEST_ASSERT_EQUAL_INT(3, q.step(1, Repeat::Off, true));
  TEST_ASSERT_EQUAL_INT(-1, q.step(1, Repeat::Off, true)); // end of the list
  TEST_ASSERT_EQUAL_INT(3, q.pos());
  TEST_ASSERT_EQUAL_INT(0, q.step(1, Repeat::Off, false));  // manual skip wraps
  TEST_ASSERT_EQUAL_INT(0, q.step(1, Repeat::One, true));   // repeat one stays
  TEST_ASSERT_EQUAL_INT(1, q.step(1, Repeat::One, false));  // ... but a skip moves on
  q.setPos(3);
  TEST_ASSERT_EQUAL_INT(0, q.step(1, Repeat::All, true));
  TEST_ASSERT_EQUAL_INT(3, q.step(-1, Repeat::All, false));
  q.setPos(0);
  TEST_ASSERT_EQUAL_INT(0, q.step(-1, Repeat::Off, false)); // previous at the start stays first
  q.set(ids, 4, 99);
  TEST_ASSERT_EQUAL_INT(0, q.pos());
}

void test_queue_edit() {
  PlayQueue q;
  const uint16_t ids[] = {1, 2, 3, 4, 5};
  q.set(ids, 5, 1);
  TEST_ASSERT_TRUE(q.insertNext(9));
  expectQueue(q, {1, 2, 9, 3, 4, 5}, 1);
  TEST_ASSERT_TRUE(q.append(7));
  expectQueue(q, {1, 2, 9, 3, 4, 5, 7}, 1);
  bool changed = true;
  TEST_ASSERT_TRUE(q.remove(0, &changed)); // before the current one
  TEST_ASSERT_FALSE(changed);
  expectQueue(q, {2, 9, 3, 4, 5, 7}, 0);
  TEST_ASSERT_TRUE(q.remove(0, &changed)); // the current one: the next becomes current
  TEST_ASSERT_TRUE(changed);
  expectQueue(q, {9, 3, 4, 5, 7}, 0);
  TEST_ASSERT_TRUE(q.move(0, 3)); // current moves along
  expectQueue(q, {3, 4, 5, 9, 7}, 3);
  TEST_ASSERT_TRUE(q.move(4, 0)); // from after to before the current one
  expectQueue(q, {7, 3, 4, 5, 9}, 4);
  TEST_ASSERT_TRUE(q.move(0, 4)); // from before to after
  expectQueue(q, {3, 4, 5, 9, 7}, 3);
  TEST_ASSERT_FALSE(q.move(0, 5));
  TEST_ASSERT_TRUE(q.remove(4, &changed));
  TEST_ASSERT_TRUE(q.remove(3, &changed)); // current and last: previous becomes current
  TEST_ASSERT_TRUE(changed);
  expectQueue(q, {3, 4, 5}, 2);
  q.setPos(0);
  q.clearUpcoming();
  expectQueue(q, {3}, 0);
  TEST_ASSERT_TRUE(q.remove(0, &changed));
  TEST_ASSERT_FALSE(changed);
  TEST_ASSERT_EQUAL_INT(-1, q.current());
  TEST_ASSERT_TRUE(q.insertNext(8));
  expectQueue(q, {8}, 0);
  PlayQueue full;
  for (int i = 0; i < PlayQueue::kCap; ++i) TEST_ASSERT_TRUE(full.append((uint16_t)i));
  TEST_ASSERT_FALSE(full.append(1));
  TEST_ASSERT_FALSE(full.insertNext(1));
}

void test_queue_shuffle_and_remap() {
  uint16_t ids[40];
  for (int i = 0; i < 40; ++i) ids[i] = (uint16_t)(100 + i);
  PlayQueue q;
  s_rngState = 7;
  q.set(ids, 40, 17, testRand);
  TEST_ASSERT_EQUAL_INT(0, q.pos());
  TEST_ASSERT_EQUAL_INT(117, q.current());
  bool seen[40] = {};
  int moved = 0;
  for (int i = 0; i < 40; ++i) {
    int v = q.at(i) - 100;
    TEST_ASSERT_TRUE(v >= 0 && v < 40);
    TEST_ASSERT_FALSE(seen[v]);
    seen[v] = true;
    if (i > 0 && v != i) ++moved;
  }
  TEST_ASSERT_TRUE(moved > 20); // actually shuffled
  q.setPos(10);
  uint16_t before[11];
  for (int i = 0; i <= 10; ++i) before[i] = q.at(i);
  q.shuffleUpcoming(testRand);
  for (int i = 0; i <= 10; ++i) TEST_ASSERT_EQUAL_INT(before[i], q.at(i)); // played part untouched

  // rescan: tracks 0..3 become 3..0, track 2 disappears
  const uint16_t small[] = {0, 1, 2, 3};
  q.set(small, 4, 2);
  int32_t map[4] = {3, 2, -1, 0};
  TEST_ASSERT_FALSE(q.remap(map, 4)); // the current track (2) is gone
  expectQueue(q, {3, 2, 0}, 2);
  q.set(small, 4, 1);
  TEST_ASSERT_TRUE(q.remap(map, 4));
  expectQueue(q, {3, 2, 0}, 1);
  int32_t none[4] = {-1, -1, -1, -1};
  q.remap(none, 4);
  TEST_ASSERT_EQUAL_INT(0, q.count());
  TEST_ASSERT_EQUAL_INT(-1, q.pos());
}

void test_touchcal_fit() {
  // targets used by the calibration screen on a 320 x 480 panel
  const float tx[5] = {32, 288, 288, 32, 160}, ty[5] = {32, 32, 448, 448, 240};
  // panel that reads 12 px right, 8 px low, 5% too wide and slightly rotated
  float rx[5], ry[5];
  for (int i = 0; i < 5; ++i) {
    rx[i] = tx[i] * 1.05f + ty[i] * 0.02f + 12.0f;
    ry[i] = tx[i] * -0.015f + ty[i] * 0.97f + 8.0f;
  }
  TouchCal c;
  TEST_ASSERT_TRUE(touchCalFit(rx, ry, tx, ty, 5, c));
  float mx, me;
  touchCalError(c, rx, ry, tx, ty, 5, mx, me);
  TEST_ASSERT_TRUE(mx < 0.05f);
  for (int i = 0; i < 5; ++i) {
    float x, y;
    touchCalApply(c, rx[i], ry[i], x, y);
    TEST_ASSERT_FLOAT_WITHIN(0.05f, tx[i], x);
    TEST_ASSERT_FLOAT_WITHIN(0.05f, ty[i], y);
  }
  TEST_ASSERT_TRUE(touchCalPlausible(c, 320, 480));
  TEST_ASSERT_FALSE(touchCalIsIdentity(c));

  // noisy taps: still a close fit, error reported
  const float nx[5] = {1.5f, -2.0f, 0.5f, 2.0f, -1.0f}, ny[5] = {-1.0f, 2.5f, -2.0f, 1.0f, 0.5f};
  for (int i = 0; i < 5; ++i) {
    rx[i] = tx[i] + nx[i];
    ry[i] = ty[i] + ny[i];
  }
  TEST_ASSERT_TRUE(touchCalFit(rx, ry, tx, ty, 5, c));
  touchCalError(c, rx, ry, tx, ty, 5, mx, me);
  TEST_ASSERT_TRUE(mx > 0.1f && mx < 4.0f);
  TEST_ASSERT_TRUE(me <= mx);
  TEST_ASSERT_FLOAT_WITHIN(0.03f, 1.0f, c.a);
  TEST_ASSERT_FLOAT_WITHIN(0.03f, 1.0f, c.e);

  TouchCal id = touchCalIdentity();
  TEST_ASSERT_TRUE(touchCalIsIdentity(id));
  TEST_ASSERT_TRUE(touchCalPlausible(id, 320, 480));
}

void test_touchcal_rejects() {
  // all taps on one line: no unique fit
  const float rx[4] = {10, 20, 30, 40}, ry[4] = {10, 20, 30, 40};
  const float tx[4] = {32, 100, 200, 288}, ty[4] = {32, 100, 300, 448};
  TouchCal c;
  TEST_ASSERT_FALSE(touchCalFit(rx, ry, tx, ty, 4, c));
  TEST_ASSERT_FALSE(touchCalFit(rx, ry, tx, ty, 2, c));
  // every tap in the same spot -> degenerate
  const float sx[5] = {100, 100, 100, 100, 100}, sy[5] = {50, 50, 50, 50, 50};
  const float t5x[5] = {32, 288, 288, 32, 160}, t5y[5] = {32, 32, 448, 448, 240};
  TEST_ASSERT_FALSE(touchCalFit(sx, sy, t5x, t5y, 5, c));
  // implausible results
  TouchCal big{3.0f, 0, 0, 0, 1, 0};
  TEST_ASSERT_FALSE(touchCalPlausible(big, 320, 480));
  TouchCal skew{1.0f, 0.5f, 0, 0, 1, 0};
  TEST_ASSERT_FALSE(touchCalPlausible(skew, 320, 480));
  TouchCal off{1.0f, 0, 200, 0, 1, 0};
  TEST_ASSERT_FALSE(touchCalPlausible(off, 320, 480));
  TouchCal mirrored{-1.0f, 0, 319, 0, 1, 0};
  TEST_ASSERT_FALSE(touchCalPlausible(mirrored, 320, 480));
  TouchCal nan{NAN, 0, 0, 0, 1, 0};
  TEST_ASSERT_FALSE(touchCalPlausible(nan, 320, 480));
}

static void test_flac_probe() {
  std::vector<uint8_t> f;
  auto pushBe32 = [&](uint32_t v) {
    f.push_back((v >> 24) & 0xFF);
    f.push_back((v >> 16) & 0xFF);
    f.push_back((v >> 8) & 0xFF);
    f.push_back(v & 0xFF);
  };
  auto pushStr = [&](const char *s) {
    while (*s) f.push_back((uint8_t)*s++);
  };
  auto pushBlkHdr = [&](bool last, uint8_t type, uint32_t len) {
    f.push_back((last ? 0x80 : 0x00) | (type & 0x7F));
    f.push_back((len >> 16) & 0xFF);
    f.push_back((len >> 8) & 0xFF);
    f.push_back(len & 0xFF);
  };

  pushStr("fLaC");
  // Block 0: STREAMINFO (44100 Hz, 2 ch, 16-bit, 441000 samples = 10.0 s)
  pushBlkHdr(false, 0, 34);
  for (int i = 0; i < 10; ++i) f.push_back(0);
  uint32_t rate = 44100;
  uint8_t ch = 2 - 1;
  uint8_t bps = 16 - 1;
  uint64_t total = 441000;
  f.push_back((rate >> 12) & 0xFF);
  f.push_back((rate >> 4) & 0xFF);
  f.push_back(((rate & 0x0F) << 4) | (ch << 1) | ((bps >> 4) & 1));
  f.push_back(((bps & 0x0F) << 4) | ((total >> 32) & 0x0F));
  f.push_back((total >> 24) & 0xFF);
  f.push_back((total >> 16) & 0xFF);
  f.push_back((total >> 8) & 0xFF);
  f.push_back(total & 0xFF);
  for (int i = 0; i < 16; ++i) f.push_back(0); // MD5

  // Block 4: VORBIS_COMMENT
  std::vector<uint8_t> vc;
  auto vcLe32 = [&](uint32_t v) {
    vc.push_back(v & 0xFF);
    vc.push_back((v >> 8) & 0xFF);
    vc.push_back((v >> 16) & 0xFF);
    vc.push_back((v >> 24) & 0xFF);
  };
  auto vcTag = [&](const char *s) {
    uint32_t l = (uint32_t)strlen(s);
    vcLe32(l);
    for (uint32_t i = 0; i < l; ++i) vc.push_back((uint8_t)s[i]);
  };
  vcTag("libFLAC");
  vcLe32(5);
  vcTag("TITLE=Midnight Groove");
  vcTag("ARTIST=Pocket Band");
  vcTag("ALBUM=Jellyfin Hits");
  vcTag("TRACKNUMBER=7/12");
  vcTag("DATE=2025-05-01");
  pushBlkHdr(false, 4, (uint32_t)vc.size());
  f.insert(f.end(), vc.begin(), vc.end());

  // Block 6: PICTURE (Front cover JPEG, 16 dummy bytes)
  const char *mime = "image/jpeg";
  uint32_t picLen = 4 + 4 + (uint32_t)strlen(mime) + 4 + 16 + 4 + 16;
  pushBlkHdr(true, 6, picLen);
  pushBe32(3); // front cover
  pushBe32((uint32_t)strlen(mime));
  pushStr(mime);
  pushBe32(0); // empty desc
  pushBe32(100);
  pushBe32(100);
  pushBe32(24);
  pushBe32(0);
  pushBe32(16);
  uint32_t expectedArtOff = (uint32_t)f.size();
  for (int i = 0; i < 16; ++i) f.push_back(0xAA);

  auto rd = [](void *ctx, uint32_t off, uint8_t *buf, size_t len) -> size_t {
    const auto *v = static_cast<const std::vector<uint8_t> *>(ctx);
    if (off >= v->size()) return 0;
    size_t n = v->size() - off;
    if (n > len) n = len;
    memcpy(buf, v->data() + off, n);
    return n;
  };

  FlacInfo fi{};
  TEST_ASSERT_TRUE(probeFlac(rd, &f, (uint32_t)f.size(), fi));
  TEST_ASSERT_EQUAL_UINT32(44100, fi.rate);
  TEST_ASSERT_EQUAL_UINT8(2, fi.channels);
  TEST_ASSERT_EQUAL_UINT8(16, fi.bits);
  TEST_ASSERT_EQUAL_UINT32(10000, fi.durationMs);
  TEST_ASSERT_EQUAL_STRING("Midnight Groove", fi.title);
  TEST_ASSERT_EQUAL_STRING("Pocket Band", fi.artist);
  TEST_ASSERT_EQUAL_STRING("Jellyfin Hits", fi.album);
  TEST_ASSERT_EQUAL_UINT16(7, fi.track);
  TEST_ASSERT_EQUAL_UINT16(2025, fi.year);
  TEST_ASSERT_EQUAL_UINT32(expectedArtOff, fi.artOffset);
  TEST_ASSERT_EQUAL_UINT32(16, fi.artLen);
  TEST_ASSERT_FALSE(fi.artPng);

  // Invalid data rejected
  uint8_t junk[64] = {0};
  std::vector<uint8_t> bad(junk, junk + sizeof(junk));
  TEST_ASSERT_FALSE(probeFlac(rd, &bad, (uint32_t)bad.size(), fi));
}

void runMediaTests() {
  RUN_TEST(test_eq_peaking_and_shelves);
  RUN_TEST(test_eq_presets_and_config);
  RUN_TEST(test_eq_process);
  RUN_TEST(test_mp3_header);
  RUN_TEST(test_id3_and_xing);
  RUN_TEST(test_id3v1_only);
  RUN_TEST(test_flac_probe);
  RUN_TEST(test_queue_basic_and_repeat);
  RUN_TEST(test_queue_edit);
  RUN_TEST(test_queue_shuffle_and_remap);
  RUN_TEST(test_touchcal_fit);
  RUN_TEST(test_touchcal_rejects);
}
