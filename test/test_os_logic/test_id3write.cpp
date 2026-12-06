// ID3v2.3 writer tests (os_logic/id3write.h): every tag is read back with readId3.
#include <stdint.h>
#include <string.h>
#include <unity.h>

#include "os_logic/id3write.h"
#include "os_logic/mp3meta.h"

using namespace oslogic;

namespace {

uint8_t gFile[16384];
uint32_t gFileLen = 0;

size_t fileRead(void *, uint32_t off, uint8_t *buf, size_t len) {
  if (off >= gFileLen) return 0;
  if (len > gFileLen - off) len = gFileLen - off;
  memcpy(buf, gFile + off, len);
  return len;
}

// File = tag + one 128 kbit/s 44.1 kHz MPEG-1 Layer III frame.
void makeFile(const uint8_t *tag, size_t tagLen) {
  memcpy(gFile, tag, tagLen);
  uint8_t *f = gFile + tagLen;
  memset(f, 0, 417);
  f[0] = 0xFF; f[1] = 0xFB; f[2] = 0x90; f[3] = 0x64;
  gFileLen = (uint32_t)tagLen + 417;
}

bool readBack(Id3Info &info) { return readId3(fileRead, nullptr, gFileLen, info); }

TagEdit blank() {
  TagEdit e;
  e.title = e.artist = e.album = e.albumArtist = e.genre = nullptr;
  e.year = e.track = 0;
  e.art = TagEdit::Art::Keep;
  e.artData = nullptr;
  e.artLen = 0;
  e.artPng = false;
  return e;
}

// Builds a whole tag of exactly id3TagSize (+ extra padding) into out.
size_t build(const uint8_t *old, size_t oldLen, const TagEdit &e, uint8_t *out, size_t extra = 0) {
  size_t n = id3TagSize(old, oldLen, e);
  TEST_ASSERT_TRUE(n >= 10);
  TEST_ASSERT_TRUE(buildId3(old, oldLen, e, out, n + extra));
  return n + extra;
}

const uint8_t *findBytes(const uint8_t *hay, size_t n, const uint8_t *pat, size_t k) {
  for (size_t i = 0; i + k <= n; ++i)
    if (!memcmp(hay + i, pat, k)) return hay + i;
  return nullptr;
}

// Hand-made old tags.
struct TagBuf {
  uint8_t d[4096];
  size_t n = 0;
  int ver = 3;
  void begin(int v) {
    ver = v;
    n = 10;
    memcpy(d, "ID3", 3);
    d[3] = (uint8_t)v;
    d[4] = 0;
    d[5] = 0;
  }
  // Appends a frame; returns its offset.
  size_t frame(const char *id, const uint8_t *body, uint32_t len) {
    size_t at = n;
    memcpy(d + n, id, 4);
    if (ver == 4) {
      d[n + 4] = (uint8_t)((len >> 21) & 0x7F); d[n + 5] = (uint8_t)((len >> 14) & 0x7F);
      d[n + 6] = (uint8_t)((len >> 7) & 0x7F); d[n + 7] = (uint8_t)(len & 0x7F);
    } else {
      d[n + 4] = (uint8_t)(len >> 24); d[n + 5] = (uint8_t)(len >> 16);
      d[n + 6] = (uint8_t)(len >> 8); d[n + 7] = (uint8_t)len;
    }
    d[n + 8] = 0;
    d[n + 9] = 0;
    memcpy(d + n + 10, body, len);
    n += 10 + len;
    return at;
  }
  void text(const char *id, const char *s) {
    uint8_t b[128];
    b[0] = 0;
    memcpy(b + 1, s, strlen(s));
    frame(id, b, (uint32_t)strlen(s) + 1);
  }
  void end(size_t padding) {
    memset(d + n, 0, padding);
    n += padding;
    uint32_t sz = (uint32_t)(n - 10);
    d[6] = (uint8_t)((sz >> 21) & 0x7F); d[7] = (uint8_t)((sz >> 14) & 0x7F);
    d[8] = (uint8_t)((sz >> 7) & 0x7F); d[9] = (uint8_t)(sz & 0x7F);
  }
};

} // namespace

static void test_id3w_roundtrip() {
  static uint8_t tag[4096];
  TagEdit e = blank();
  e.title = "My Song";
  e.artist = "Artist";
  e.album = "Album";
  e.albumArtist = "Various";
  e.genre = "Rock";
  e.year = 2020;
  e.track = 7;
  size_t n = build(nullptr, 0, e, tag);
  TEST_ASSERT_EQUAL_MEMORY("ID3\x03\x00", tag, 5);
  makeFile(tag, n);
  Id3Info i;
  TEST_ASSERT_TRUE(readBack(i));
  TEST_ASSERT_EQUAL_STRING("My Song", i.title);
  TEST_ASSERT_EQUAL_STRING("Artist", i.artist);
  TEST_ASSERT_EQUAL_STRING("Album", i.album);
  TEST_ASSERT_EQUAL_STRING("Various", i.albumArtist);
  TEST_ASSERT_EQUAL_STRING("Rock", i.genre);
  TEST_ASSERT_EQUAL_UINT16(2020, i.year);
  TEST_ASSERT_EQUAL_UINT16(7, i.track);
  TEST_ASSERT_EQUAL_UINT32(n, i.tagSize);
}

static void test_id3w_unicode() {
  static uint8_t tag[4096];
  const char *t = "Beyonc\xC3\xA9 \xE2\x98\x85 \xF0\x9F\x8E\xB5";
  TagEdit e = blank();
  e.title = t;
  e.artist = "Plain";
  size_t n = build(nullptr, 0, e, tag);
  const uint8_t *f = findBytes(tag, n, (const uint8_t *)"TIT2", 4);
  TEST_ASSERT_NOT_NULL(f);
  TEST_ASSERT_EQUAL_HEX8(1, f[10]); // UTF-16 with BOM
  f = findBytes(tag, n, (const uint8_t *)"TPE1", 4);
  TEST_ASSERT_NOT_NULL(f);
  TEST_ASSERT_EQUAL_HEX8(0, f[10]); // ASCII: ISO-8859-1
  makeFile(tag, n);
  Id3Info i;
  TEST_ASSERT_TRUE(readBack(i));
  TEST_ASSERT_EQUAL_STRING(t, i.title);
}

static void test_id3w_keeps_frames() {
  static TagBuf old;
  static uint8_t tag[4096];
  old.begin(3);
  const uint8_t comm[] = {0, 'e', 'n', 'g', 0, 'h', 'e', 'l', 'l', 'o'};
  size_t c = old.frame("COMM", comm, sizeof(comm));
  const uint8_t txxx[] = {0, 'K', 'E', 'Y', 0, 'V', 'A', 'L'};
  size_t x = old.frame("TXXX", txxx, sizeof(txxx));
  old.text("TIT2", "Old Title");
  old.end(64);
  TagEdit e = blank();
  e.title = "New Title";
  size_t n = build(old.d, old.n, e, tag);
  TEST_ASSERT_NOT_NULL(findBytes(tag, n, old.d + c, 10 + sizeof(comm)));
  TEST_ASSERT_NOT_NULL(findBytes(tag, n, old.d + x, 10 + sizeof(txxx)));
  TEST_ASSERT_NULL(findBytes(tag, n, (const uint8_t *)"Old Title", 9));
  makeFile(tag, n);
  Id3Info i;
  TEST_ASSERT_TRUE(readBack(i));
  TEST_ASSERT_EQUAL_STRING("New Title", i.title);
}

static void test_id3w_from_v24() {
  static TagBuf old;
  static uint8_t tag[4096];
  old.begin(4);
  uint8_t txxx[200];
  txxx[0] = 0;
  memcpy(txxx + 1, "NOTE", 5);
  for (size_t k = 6; k < sizeof(txxx); ++k) txxx[k] = (uint8_t)('a' + k % 26);
  old.frame("TXXX", txxx, sizeof(txxx)); // 200: syncsafe 00 00 01 48
  old.text("TDRC", "1999");
  old.text("TPE1", "Old Artist");
  old.end(32);
  TagEdit e = blank();
  e.artist = "New Artist";
  e.year = 2020;
  size_t n = build(old.d, old.n, e, tag);
  TEST_ASSERT_EQUAL_HEX8(3, tag[3]);
  const uint8_t hdr[] = {'T', 'X', 'X', 'X', 0, 0, 0, 200, 0, 0};
  const uint8_t *f = findBytes(tag, n, hdr, sizeof(hdr));
  TEST_ASSERT_NOT_NULL(f);
  TEST_ASSERT_EQUAL_MEMORY(txxx, f + 10, sizeof(txxx));
  TEST_ASSERT_NULL(findBytes(tag, n, (const uint8_t *)"TDRC", 4));
  makeFile(tag, n);
  Id3Info i;
  TEST_ASSERT_TRUE(readBack(i));
  TEST_ASSERT_EQUAL_STRING("New Artist", i.artist);
  TEST_ASSERT_EQUAL_UINT16(2020, i.year);
}

static void test_id3w_no_old_tag() {
  static uint8_t tag[1024];
  TagEdit e = blank();
  e.title = "Only";
  size_t n = build(nullptr, 0, e, tag);
  TEST_ASSERT_EQUAL_MEMORY("ID3\x03\x00\x00", tag, 6);
  makeFile(tag, n);
  Id3Info i;
  TEST_ASSERT_TRUE(readBack(i));
  TEST_ASSERT_EQUAL_STRING("Only", i.title);
  TEST_ASSERT_EQUAL_STRING("", i.artist);
  TEST_ASSERT_EQUAL_UINT32(0, i.artOffset);
}

static void test_id3w_art() {
  static uint8_t jpg[600], withArt[4096], tag[4096];
  for (size_t k = 0; k < sizeof(jpg); ++k) jpg[k] = (uint8_t)(k * 7 + 3);
  jpg[0] = 0xFF; jpg[1] = 0xD8; jpg[2] = 0xFF; jpg[3] = 0xE0;
  TagEdit e = blank();
  e.title = "Art";
  e.art = TagEdit::Art::Replace;
  e.artData = jpg;
  e.artLen = sizeof(jpg);
  size_t a = build(nullptr, 0, e, withArt);
  makeFile(withArt, a);
  Id3Info i;
  TEST_ASSERT_TRUE(readBack(i));
  TEST_ASSERT_EQUAL_UINT32(600, i.artLen);
  TEST_ASSERT_FALSE(i.artPng);
  TEST_ASSERT_EQUAL_MEMORY(jpg, gFile + i.artOffset, sizeof(jpg));

  e.art = TagEdit::Art::Keep;
  size_t k = build(withArt, a, e, tag);
  makeFile(tag, k);
  TEST_ASSERT_TRUE(readBack(i));
  TEST_ASSERT_EQUAL_UINT32(600, i.artLen);
  TEST_ASSERT_EQUAL_MEMORY(jpg, gFile + i.artOffset, sizeof(jpg));

  e.art = TagEdit::Art::Remove;
  size_t r = build(withArt, a, e, tag);
  makeFile(tag, r);
  TEST_ASSERT_TRUE(readBack(i));
  TEST_ASSERT_EQUAL_UINT32(0, i.artOffset);
  TEST_ASSERT_EQUAL_STRING("Art", i.title);

  e.art = TagEdit::Art::Replace;
  e.artPng = true;
  build(nullptr, 0, e, tag);
  TEST_ASSERT_NOT_NULL(findBytes(tag, sizeof(tag), (const uint8_t *)"image/png", 9));
}

static void test_id3w_padding() {
  static uint8_t tag[4096];
  TagEdit e = blank();
  e.title = "Pad";
  e.track = 12;
  size_t frames = id3TagSize(nullptr, 0, e);
  size_t n = build(nullptr, 0, e, tag, 2048);
  TEST_ASSERT_EQUAL(frames + 2048, n);
  for (size_t k = frames; k < n; ++k) TEST_ASSERT_EQUAL_HEX8(0, tag[k]);
  makeFile(tag, n);
  Id3Info i;
  TEST_ASSERT_TRUE(readBack(i));
  TEST_ASSERT_EQUAL_UINT32(n, i.tagSize);
  TEST_ASSERT_EQUAL_STRING("Pad", i.title);
  TEST_ASSERT_EQUAL_UINT16(12, i.track);
  TEST_ASSERT_FALSE(buildId3(nullptr, 0, e, tag, frames - 1));
}

static void test_id3_album_artist() {
  static TagBuf old;
  old.begin(3);
  old.text("TPE2", "Compilation Crew");
  old.end(16);
  makeFile(old.d, old.n);
  Id3Info i;
  TEST_ASSERT_TRUE(readBack(i));
  TEST_ASSERT_EQUAL_STRING("Compilation Crew", i.albumArtist);
}

void runId3WriteTests() {
  RUN_TEST(test_id3w_roundtrip);
  RUN_TEST(test_id3w_unicode);
  RUN_TEST(test_id3w_keeps_frames);
  RUN_TEST(test_id3w_from_v24);
  RUN_TEST(test_id3w_no_old_tag);
  RUN_TEST(test_id3w_art);
  RUN_TEST(test_id3w_padding);
  RUN_TEST(test_id3_album_artist);
}
