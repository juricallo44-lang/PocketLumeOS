// Internet radio logic tests: ICY metadata (os_logic/icy.h), playlist files,
// station list, ADTS headers.
#include <stdint.h>
#include <string.h>
#include <unity.h>

#include "os_logic/icy.h"

using oslogic::IcyReader;
using oslogic::parseStreamTitle;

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

void runRadioTests() {
  RUN_TEST(test_icy_no_meta);
  RUN_TEST(test_icy_block);
  RUN_TEST(test_icy_split_reads);
  RUN_TEST(test_icy_zero_block);
  RUN_TEST(test_icy_title_quotes);
  RUN_TEST(test_icy_same_title_once);
}
