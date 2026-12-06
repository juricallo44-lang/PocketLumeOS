// Internet radio logic tests: ICY metadata (os_logic/icy.h), playlist files,
// station list, ADTS headers.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unity.h>

#include "os_logic/adts.h"
#include "os_logic/icy.h"
#include "os_logic/playlistfile.h"
#include "os_logic/stations.h"

using oslogic::IcyReader;
using oslogic::parseStreamTitle;
using namespace oslogic;

namespace {
// "AAAA" + meta block ("StreamTitle='Hi';" padded to 32) + "BBBB", metaint 4
size_t buildIcy(uint8_t *out) {
  size_t n = 0;
  memcpy(out + n, "AAAA", 4);
  n += 4;
  out[n++] = 2; // 2 x 16 bytes
  uint8_t meta[32] = {0};
  memcpy(meta, "StreamTitle='Hi';", 17);
  memcpy(out + n, meta, 32);
  n += 32;
  memcpy(out + n, "BBBB", 4);
  n += 4;
  return n;
}
} // namespace

static void test_icy_no_meta() {
  IcyReader r;
  r.begin(0);
  uint8_t out[16];
  size_t n = r.feed((const uint8_t *)"abcdef", 6, out);
  TEST_ASSERT_EQUAL_UINT32(6, n);
  TEST_ASSERT_EQUAL_INT(0, memcmp(out, "abcdef", 6));
  char t[16];
  TEST_ASSERT_FALSE(r.takeTitle(t, sizeof(t)));
}

static void test_icy_block() {
  uint8_t in[64], out[64];
  size_t len = buildIcy(in);
  IcyReader r;
  r.begin(4);
  size_t n = r.feed(in, len, out);
  TEST_ASSERT_EQUAL_UINT32(8, n);
  TEST_ASSERT_EQUAL_INT(0, memcmp(out, "AAAABBBB", 8));
  char t[16];
  TEST_ASSERT_TRUE(r.takeTitle(t, sizeof(t)));
  TEST_ASSERT_EQUAL_STRING("Hi", t);
}

static void test_icy_split_reads() {
  uint8_t in[64], out[64];
  size_t len = buildIcy(in);
  IcyReader r;
  r.begin(4);
  size_t n = 0;
  for (size_t i = 0; i < len; ++i) n += r.feed(in + i, 1, out + n);
  TEST_ASSERT_EQUAL_UINT32(8, n);
  TEST_ASSERT_EQUAL_INT(0, memcmp(out, "AAAABBBB", 8));
  char t[16];
  TEST_ASSERT_TRUE(r.takeTitle(t, sizeof(t)));
  TEST_ASSERT_EQUAL_STRING("Hi", t);
}

static void test_icy_zero_block() {
  const uint8_t in[] = {'A', 'A', 'A', 'A', 0, 'B', 'B', 'B', 'B', 0, 'C'};
  uint8_t out[16];
  IcyReader r;
  r.begin(4);
  size_t n = r.feed(in, sizeof(in), out);
  TEST_ASSERT_EQUAL_UINT32(9, n);
  TEST_ASSERT_EQUAL_INT(0, memcmp(out, "AAAABBBBC", 9));
  char t[8];
  TEST_ASSERT_FALSE(r.takeTitle(t, sizeof(t)));
}

static void test_icy_title_quotes() {
  const char *m = "StreamTitle='It's Me - Band';StreamUrl='';";
  char t[64];
  TEST_ASSERT_TRUE(parseStreamTitle(m, strlen(m), t, sizeof(t)));
  TEST_ASSERT_EQUAL_STRING("It's Me - Band", t);
}

static void test_icy_same_title_once() {
  uint8_t in[128], out[128];
  size_t a = buildIcy(in);
  size_t b = buildIcy(in + a);
  IcyReader r;
  r.begin(4);
  r.feed(in, a + b, out);
  char t[16];
  TEST_ASSERT_TRUE(r.takeTitle(t, sizeof(t)));
  TEST_ASSERT_FALSE(r.takeTitle(t, sizeof(t)));
}

static void test_playlistfile_m3u() {
  const char *t = "#EXTM3U\n#EXTINF:-1,X\nhttp://a/b\n";
  char u[64];
  TEST_ASSERT_TRUE(firstStreamUrl(t, strlen(t), u, sizeof(u)));
  TEST_ASSERT_EQUAL_STRING("http://a/b", u);
  TEST_ASSERT_TRUE(looksLikePlaylist("http://x/radio.m3u", nullptr));
  TEST_ASSERT_TRUE(looksLikePlaylist("http://x/s", "audio/x-scpls"));
  TEST_ASSERT_FALSE(looksLikePlaylist("http://x/s.mp3", "audio/mpeg"));
}

static void test_playlistfile_pls() {
  const char *t = "[playlist]\r\nFile1=https://s/x.mp3\r\nTitle1=Y\r\n";
  char u[64];
  TEST_ASSERT_TRUE(firstStreamUrl(t, strlen(t), u, sizeof(u)));
  TEST_ASSERT_EQUAL_STRING("https://s/x.mp3", u);
}

static void test_playlistfile_nested() {
  const char *t = "[playlist]\nNumberOfEntries=1\nFile1=http://h/inner.pls\n";
  char u[64];
  TEST_ASSERT_TRUE(firstStreamUrl(t, strlen(t), u, sizeof(u)));
  TEST_ASSERT_EQUAL_STRING("http://h/inner.pls", u);
  TEST_ASSERT_TRUE(looksLikePlaylist(u, nullptr));
}

static void test_playlistfile_none() {
  const char *t = "<html><body>Not found</body></html>";
  char u[64];
  TEST_ASSERT_FALSE(firstStreamUrl(t, strlen(t), u, sizeof(u)));
}

static void test_stations_rules() {
  StationList l;
  TEST_ASSERT_EQUAL(0, l.add("Built", "http://b/1", true));
  TEST_ASSERT_EQUAL(1, l.add("Mine", "https://m/2", false));
  TEST_ASSERT_EQUAL(-1, l.add("Ftp", "ftp://x", false));
  TEST_ASSERT_EQUAL(-1, l.add("Space", "http://a b/", false));
  TEST_ASSERT_EQUAL(-1, l.add("NoHost", "http://", false));
  TEST_ASSERT_EQUAL(-1, l.add("Dup", "https://m/2", false));
  TEST_ASSERT_EQUAL(2, l.count());
  TEST_ASSERT_TRUE(l.setFav(1, true));
  TEST_ASSERT_EQUAL_STRING("Mine", l.at(0).name);
  TEST_ASSERT_TRUE(l.at(0).fav);
  TEST_ASSERT_EQUAL_STRING("Built", l.at(1).name);
  TEST_ASSERT_FALSE(l.edit(1, "X", "http://x/"));
  TEST_ASSERT_FALSE(l.remove(1));
  TEST_ASSERT_TRUE(l.edit(0, "Mine2", "https://m/3"));
  TEST_ASSERT_EQUAL_STRING("https://m/3", l.at(0).url);
  char name[16], url[32];
  for (int i = l.count(); i < kMaxStations; ++i) {
    snprintf(name, sizeof(name), "S%d", i);
    snprintf(url, sizeof(url), "http://h/%d", i);
    TEST_ASSERT_TRUE(l.add(name, url, false) >= 0);
  }
  TEST_ASSERT_EQUAL(kMaxStations, l.count());
  TEST_ASSERT_EQUAL(-1, l.add("Full", "http://h/full", false));
  TEST_ASSERT_TRUE(l.remove(0));
  TEST_ASSERT_EQUAL(kMaxStations - 1, l.count());
}

static void test_stations_move() {
  StationList l;
  l.add("A", "http://h/a", false);
  l.add("B", "http://h/b", false);
  l.add("C", "http://h/c", false);
  l.setFav(2, true); // C first
  TEST_ASSERT_EQUAL_STRING("C", l.at(0).name);
  TEST_ASSERT_FALSE(l.move(1, 0)); // across groups
  TEST_ASSERT_TRUE(l.move(2, 1));  // B before A
  TEST_ASSERT_EQUAL_STRING("B", l.at(1).name);
  TEST_ASSERT_EQUAL_STRING("A", l.at(2).name);
}

static const uint8_t kAdts[7] = {0xFF, 0xF1, 0x50, 0x80, 0x2E, 0x7F, 0xFC};

static void test_adts_header() {
  AdtsHeader h;
  TEST_ASSERT_TRUE(parseAdtsHeader(kAdts, 7, h));
  TEST_ASSERT_EQUAL_UINT32(44100, h.rate);
  TEST_ASSERT_EQUAL_UINT8(2, h.channels);
  TEST_ASSERT_EQUAL_UINT16(371, h.frameLen);
  TEST_ASSERT_EQUAL_UINT8(2, h.profile); // AAC LC object type
  TEST_ASSERT_FALSE(parseAdtsHeader(kAdts, 6, h));
  uint8_t bad[7] = {0xFF, 0xE1, 0x50, 0x80, 0x2E, 0x7F, 0xFC};
  TEST_ASSERT_FALSE(parseAdtsHeader(bad, 7, h));
}

struct MemFile { const uint8_t *d; uint32_t n; };
static size_t memRead(void *ctx, uint32_t off, uint8_t *buf, size_t len) {
  MemFile *m = (MemFile *)ctx;
  if (off >= m->n) return 0;
  if (len > m->n - off) len = m->n - off;
  memcpy(buf, m->d + off, len);
  return len;
}

static void test_adts_probe() {
  static uint8_t f[371 * 10];
  memset(f, 0, sizeof(f));
  for (int i = 0; i < 10; ++i) memcpy(f + i * 371, kAdts, 7);
  MemFile m{f, sizeof(f)};
  uint32_t ms = 0, br = 0;
  AdtsHeader h;
  TEST_ASSERT_TRUE(probeAdts(memRead, &m, sizeof(f), ms, br, h));
  TEST_ASSERT_UINT32_WITHIN(1, 232, ms); // 10 x 1024 samples at 44.1 kHz
  TEST_ASSERT_UINT32_WITHIN(100, 127826, br);
  TEST_ASSERT_EQUAL_UINT32(44100, h.rate);
  const uint8_t junk[16] = {1, 2, 3};
  MemFile j{junk, sizeof(junk)};
  TEST_ASSERT_FALSE(probeAdts(memRead, &j, sizeof(junk), ms, br, h));
}

static void test_radio_lines() {
  RadioLines l = radioLines(RadioPhase::Playing, "Song - Band", "Groove Salad", "");
  TEST_ASSERT_EQUAL_STRING("Song - Band", l.title);
  TEST_ASSERT_EQUAL_STRING("Groove Salad", l.sub);
  l = radioLines(RadioPhase::Playing, "", "Groove Salad", "");
  TEST_ASSERT_EQUAL_STRING("Groove Salad", l.title);
  TEST_ASSERT_EQUAL_STRING("Live radio", l.sub);
  // the old song title never stays up once the stream is gone
  l = radioLines(RadioPhase::Reconnecting, "Song - Band", "Groove Salad", "");
  TEST_ASSERT_EQUAL_STRING("Groove Salad", l.title);
  TEST_ASSERT_EQUAL_STRING("Reconnecting...", l.sub);
  l = radioLines(RadioPhase::Buffering, "Song - Band", "Groove Salad", "");
  TEST_ASSERT_EQUAL_STRING("Buffering...", l.sub);
  l = radioLines(RadioPhase::Connecting, nullptr, "Groove Salad", "");
  TEST_ASSERT_EQUAL_STRING("Connecting...", l.sub);
  l = radioLines(RadioPhase::Error, "Song - Band", "Groove Salad", "Wi-Fi is off");
  TEST_ASSERT_EQUAL_STRING("Groove Salad", l.title);
  TEST_ASSERT_EQUAL_STRING("Wi-Fi is off", l.sub);
  l = radioLines(RadioPhase::Idle, "Song - Band", "Groove Salad", "");
  TEST_ASSERT_EQUAL_STRING("Stopped", l.sub);
}

static void test_radio_http_verdict() {
  TEST_ASSERT_EQUAL((int)HttpVerdict::Stream, (int)httpVerdict(200));
  TEST_ASSERT_EQUAL((int)HttpVerdict::Retry, (int)httpVerdict(0)); // headers never arrived
  TEST_ASSERT_EQUAL((int)HttpVerdict::Retry, (int)httpVerdict(-1));
  TEST_ASSERT_EQUAL((int)HttpVerdict::Retry, (int)httpVerdict(408));
  TEST_ASSERT_EQUAL((int)HttpVerdict::Retry, (int)httpVerdict(429));
  TEST_ASSERT_EQUAL((int)HttpVerdict::Retry, (int)httpVerdict(503));
  TEST_ASSERT_EQUAL((int)HttpVerdict::Fail, (int)httpVerdict(404));
  TEST_ASSERT_EQUAL((int)HttpVerdict::Fail, (int)httpVerdict(403));
  TEST_ASSERT_EQUAL((int)HttpVerdict::Fail, (int)httpVerdict(204));
}

void runRadioTests() {
  RUN_TEST(test_icy_no_meta);
  RUN_TEST(test_icy_block);
  RUN_TEST(test_icy_split_reads);
  RUN_TEST(test_icy_zero_block);
  RUN_TEST(test_icy_title_quotes);
  RUN_TEST(test_icy_same_title_once);
  RUN_TEST(test_playlistfile_m3u);
  RUN_TEST(test_playlistfile_pls);
  RUN_TEST(test_playlistfile_nested);
  RUN_TEST(test_playlistfile_none);
  RUN_TEST(test_stations_rules);
  RUN_TEST(test_stations_move);
  RUN_TEST(test_adts_header);
  RUN_TEST(test_adts_probe);
  RUN_TEST(test_radio_lines);
  RUN_TEST(test_radio_http_verdict);
}
