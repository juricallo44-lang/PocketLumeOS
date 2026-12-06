// M4A reader tests (os_logic/mp4meta.h): atoms, sample table, iTunes tags, cover.
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unity.h>

#include "os_logic/mp4meta.h"

using namespace oslogic;

namespace {

// Small big-endian MP4 writer with nested boxes.
struct Buf {
  uint8_t d[8192];
  uint32_t n = 0;
  uint32_t st[16];
  int sp = 0;
  void u8(uint32_t v) { d[n++] = (uint8_t)v; }
  void u16(uint32_t v) { u8(v >> 8); u8(v); }
  void u32(uint32_t v) { u16(v >> 16); u16(v); }
  void u64(uint64_t v) { u32((uint32_t)(v >> 32)); u32((uint32_t)v); }
  void raw(const void *p, size_t k) { memcpy(d + n, p, k); n += (uint32_t)k; }
  void str(const char *s) { raw(s, strlen(s)); }
  void zeros(size_t k) { memset(d + n, 0, k); n += (uint32_t)k; }
  void open(const char *t) { st[sp++] = n; u32(0); raw(t, 4); }
  void full(const char *t, uint32_t vf = 0) { open(t); u32(vf); }
  void close() {
    uint32_t s = st[--sp], len = n - s;
    d[s] = (uint8_t)(len >> 24); d[s + 1] = (uint8_t)(len >> 16);
    d[s + 2] = (uint8_t)(len >> 8); d[s + 3] = (uint8_t)len;
  }
  void text(const char *type, const char *v) {
    open(type); full("data", 1); u32(0); str(v); close(); close();
  }
};

struct Opt {
  bool co64 = false;
  bool tags = false;
  int coverType = 0; // 13 JPEG, 14 PNG
};

const uint8_t kJpeg[8] = {0xFF, 0xD8, 0xFF, 0xE0, 'J', 'P', 'G', 'X'};
const uint8_t kPng[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};

void ftyp(Buf &b) {
  b.open("ftyp"); b.str("M4A "); b.u32(0); b.str("M4A isom"); b.close();
}

void moov(Buf &b, const Opt &o) {
  b.open("moov");
  b.full("mvhd"); b.u32(0); b.u32(0); b.u32(1000); b.u32(10000); b.zeros(80); b.close();
  b.open("trak");
  b.open("mdia");
  b.full("mdhd"); b.u32(0); b.u32(0); b.u32(44100); b.u32(441000); b.u16(0x55C4); b.u16(0); b.close();
  b.full("hdlr"); b.u32(0); b.str("soun"); b.zeros(12); b.u8(0); b.close();
  b.open("minf");
  b.open("stbl");
  b.full("stsd"); b.u32(1);
  b.open("mp4a"); b.zeros(6); b.u16(1); b.u16(0); b.u16(0); b.u32(0);
  b.u16(2); b.u16(16); b.u16(0); b.u16(0); b.u32(44100u << 16);
  b.full("esds");
  b.u8(3); b.u8(25); b.u16(1); b.u8(0);
  b.u8(4); b.u8(17); b.u8(0x40); b.u8(0x15); b.u8(0); b.u16(0); b.u32(128000); b.u32(128000);
  b.u8(5); b.u8(2); b.u8(0x12); b.u8(0x10);
  b.u8(6); b.u8(1); b.u8(2);
  b.close(); // esds
  b.close(); // mp4a
  b.close(); // stsd
  b.full("stts"); b.u32(1); b.u32(3); b.u32(1024); b.close();
  b.full("stsz"); b.u32(0); b.u32(3); b.u32(100); b.u32(200); b.u32(300); b.close();
  b.full("stsc"); b.u32(2); b.u32(1); b.u32(2); b.u32(1); b.u32(2); b.u32(1); b.u32(1); b.close();
  if (o.co64) { b.full("co64"); b.u32(2); b.u64(1000); b.u64(5000); b.close(); }
  else { b.full("stco"); b.u32(2); b.u32(1000); b.u32(5000); b.close(); }
  b.close(); // stbl
  b.close(); // minf
  b.close(); // mdia
  b.close(); // trak
  if (o.tags || o.coverType) {
    b.open("udta");
    b.full("meta");
    b.full("hdlr"); b.u32(0); b.str("mdirappl"); b.zeros(9); b.close();
    b.open("ilst");
    if (o.tags) {
      b.text("\xA9" "nam", "Song Title");
      b.text("\xA9" "ART", "The Artist");
      b.text("\xA9" "alb", "The Album");
      b.text("aART", "Album Artist");
      b.text("\xA9" "day", "2019-05-01");
      b.open("trkn"); b.full("data", 0); b.u32(0); b.u16(0); b.u16(3); b.u16(10); b.u16(0); b.close(); b.close();
      b.open("gnre"); b.full("data", 0); b.u32(0); b.u16(13); b.close(); b.close();
    }
    if (o.coverType) {
      b.open("covr"); b.full("data", (uint32_t)o.coverType); b.u32(0);
      b.raw(o.coverType == 14 ? kPng : kJpeg, 8);
      b.close(); b.close();
    }
    b.close(); // ilst
    b.close(); // meta
    b.close(); // udta
  }
  b.close(); // moov
}

void buildFile(Buf &b, const Opt &o) {
  ftyp(b);
  moov(b, o);
  b.open("mdat"); b.zeros(16); b.close();
}

struct Mem { const uint8_t *d; uint32_t n; };
size_t memRead(void *ctx, uint32_t off, uint8_t *buf, size_t len) {
  Mem *m = (Mem *)ctx;
  if (off >= m->n) return 0;
  if (len > m->n - off) len = m->n - off;
  memcpy(buf, m->d + off, len);
  return len;
}

// A file whose middle is a large mdat of zeros that is never stored.
struct Sparse {
  const uint8_t *head; uint32_t headLen;
  const uint8_t *tail; uint32_t tailOff, tailLen;
};
size_t sparseRead(void *ctx, uint32_t off, uint8_t *buf, size_t len) {
  Sparse *s = (Sparse *)ctx;
  uint32_t total = s->tailOff + s->tailLen;
  if (off >= total) return 0;
  if (len > total - off) len = total - off;
  for (size_t i = 0; i < len; ++i) {
    uint32_t p = off + (uint32_t)i;
    if (p < s->headLen) buf[i] = s->head[p];
    else if (p >= s->tailOff) buf[i] = s->tail[p - s->tailOff];
    else buf[i] = 0;
  }
  return len;
}

void *allocFn(size_t n) { return malloc(n); }
void freeFn(void *p) { free(p); }

uint32_t findBytes(const Buf &b, const uint8_t *pat, size_t k) {
  for (uint32_t i = 0; i + k <= b.n; ++i)
    if (!memcmp(b.d + i, pat, k)) return i;
  return 0;
}

void checkBasic(const Mp4Info &mi) {
  TEST_ASSERT_TRUE(mi.aac);
  TEST_ASSERT_EQUAL_UINT32(44100, mi.rate);
  TEST_ASSERT_EQUAL_UINT32(44100, mi.timescale);
  TEST_ASSERT_EQUAL_UINT8(2, mi.channels);
  TEST_ASSERT_EQUAL_UINT32(10000, mi.durationMs);
  TEST_ASSERT_EQUAL_UINT8(2, mi.ascLen);
  TEST_ASSERT_EQUAL_HEX8(0x12, mi.asc[0]);
  TEST_ASSERT_EQUAL_HEX8(0x10, mi.asc[1]);
  TEST_ASSERT_EQUAL_UINT32(3, mi.sampleCount);
  TEST_ASSERT_EQUAL_UINT32(128000, mi.avgBitrate);
}

} // namespace

static void test_mp4_basic() {
  static Buf b;
  b = Buf();
  buildFile(b, Opt());
  Mem m{b.d, b.n};
  Mp4Info mi;
  TEST_ASSERT_TRUE(probeMp4(memRead, &m, b.n, mi));
  checkBasic(mi);
  TEST_ASSERT_EQUAL_STRING("", mi.title);
  TEST_ASSERT_EQUAL_UINT32(0, mi.artLen);
}

static void test_mp4_moov_after_mdat() {
  static Buf head, tail;
  head = Buf();
  tail = Buf();
  ftyp(head);
  const uint32_t mdatLen = 1u << 20;
  head.u32(mdatLen); head.str("mdat");
  moov(tail, Opt());
  Sparse s{head.d, head.n, tail.d, head.n - 8 + mdatLen, tail.n};
  uint32_t size = s.tailOff + s.tailLen;
  Mp4Info mi;
  TEST_ASSERT_TRUE(probeMp4(sparseRead, &s, size, mi));
  checkBasic(mi);
  Mp4Samples smp;
  TEST_ASSERT_TRUE(smp.load(sparseRead, &s, size, allocFn, freeFn));
  TEST_ASSERT_EQUAL_UINT32(3, smp.count());
  smp.release();
}

static void checkSamples(const Opt &o) {
  static Buf b;
  b = Buf();
  buildFile(b, o);
  Mem m{b.d, b.n};
  Mp4Samples s;
  TEST_ASSERT_TRUE(s.load(memRead, &m, b.n, allocFn, freeFn));
  TEST_ASSERT_EQUAL_UINT32(3, s.count());
  uint32_t off = 0, sz = 0;
  TEST_ASSERT_TRUE(s.sample(0, off, sz));
  TEST_ASSERT_EQUAL_UINT32(1000, off);
  TEST_ASSERT_EQUAL_UINT32(100, sz);
  TEST_ASSERT_TRUE(s.sample(1, off, sz));
  TEST_ASSERT_EQUAL_UINT32(1100, off);
  TEST_ASSERT_EQUAL_UINT32(200, sz);
  TEST_ASSERT_TRUE(s.sample(2, off, sz));
  TEST_ASSERT_EQUAL_UINT32(5000, off);
  TEST_ASSERT_EQUAL_UINT32(300, sz);
  TEST_ASSERT_FALSE(s.sample(3, off, sz));
  TEST_ASSERT_EQUAL_UINT32(0, s.sampleForMs(0));
  TEST_ASSERT_EQUAL_UINT32(1, s.sampleForMs(30));  // 1323 ticks / 1024
  TEST_ASSERT_EQUAL_UINT32(2, s.sampleForMs(50));  // 2205 ticks / 1024
  TEST_ASSERT_EQUAL_UINT32(2, s.sampleForMs(60000)); // past the end: last sample
  s.release();
  TEST_ASSERT_EQUAL_UINT32(0, s.count());
}

static void test_mp4_samples() {
  Opt o;
  checkSamples(o);
  o.co64 = true;
  checkSamples(o);
}

static void test_mp4_tags() {
  static Buf b;
  b = Buf();
  Opt o;
  o.tags = true;
  buildFile(b, o);
  Mem m{b.d, b.n};
  Mp4Info mi;
  TEST_ASSERT_TRUE(probeMp4(memRead, &m, b.n, mi));
  TEST_ASSERT_EQUAL_STRING("Song Title", mi.title);
  TEST_ASSERT_EQUAL_STRING("The Artist", mi.artist);
  TEST_ASSERT_EQUAL_STRING("The Album", mi.album);
  TEST_ASSERT_EQUAL_STRING("Album Artist", mi.albumArtist);
  TEST_ASSERT_EQUAL_UINT16(3, mi.track);
  TEST_ASSERT_EQUAL_UINT16(2019, mi.year);
  // gnre is the ID3v1 genre number + 1: 13 -> ID3 12 "Other".
  TEST_ASSERT_EQUAL_STRING("Other", mi.genre);
  checkBasic(mi);
}

static void test_mp4_cover() {
  static Buf b;
  for (int type = 13; type <= 14; ++type) {
    b = Buf();
    Opt o;
    o.coverType = type;
    buildFile(b, o);
    Mem m{b.d, b.n};
    Mp4Info mi;
    TEST_ASSERT_TRUE(probeMp4(memRead, &m, b.n, mi));
    uint32_t at = findBytes(b, type == 14 ? kPng : kJpeg, 8);
    TEST_ASSERT_TRUE(at > 0);
    TEST_ASSERT_EQUAL_UINT32(at, mi.artOffset);
    TEST_ASSERT_EQUAL_UINT32(8, mi.artLen);
    TEST_ASSERT_EQUAL(type == 14, mi.artPng);
  }
}

static void test_mp4_not_mp4() {
  uint8_t mp3[64] = {'I', 'D', '3', 4, 0, 0, 0, 0, 0, 0, 0xFF, 0xFB, 0x90, 0x64};
  Mem m{mp3, sizeof(mp3)};
  Mp4Info mi;
  TEST_ASSERT_FALSE(probeMp4(memRead, &m, sizeof(mp3), mi));
  uint8_t frames[64] = {0xFF, 0xFB, 0x90, 0x64};
  Mem f{frames, sizeof(frames)};
  TEST_ASSERT_FALSE(probeMp4(memRead, &f, sizeof(frames), mi));
  Mp4Samples s;
  TEST_ASSERT_FALSE(s.load(memRead, &m, sizeof(mp3), allocFn, freeFn));
}

void runMp4Tests() {
  RUN_TEST(test_mp4_basic);
  RUN_TEST(test_mp4_moov_after_mdat);
  RUN_TEST(test_mp4_samples);
  RUN_TEST(test_mp4_tags);
  RUN_TEST(test_mp4_cover);
  RUN_TEST(test_mp4_not_mp4);
}
