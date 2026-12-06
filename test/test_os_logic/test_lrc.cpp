// LRC lyrics parser tests (os_logic/lrc.h).
#include <stdint.h>
#include <string.h>
#include <unity.h>

#include "os_logic/lrc.h"

using oslogic::LrcLine;
using oslogic::lrcIndexAt;
using oslogic::parseLrc;

namespace {
LrcLine g[32];

int parse(const char *t) { return parseLrc(t, strlen(t), g, 32); }

void assertText(const char *src, const LrcLine &l, const char *want) {
  TEST_ASSERT_EQUAL_UINT32(strlen(want), l.len);
  TEST_ASSERT_EQUAL_INT(0, memcmp(src + l.off, want, l.len));
}
} // namespace

static void test_lrc_basic() {
  const char *t = "[00:01.50]One\n[00:03.00]Two\n";
  TEST_ASSERT_EQUAL_INT(2, parse(t));
  TEST_ASSERT_EQUAL_UINT32(1500, g[0].ms);
  TEST_ASSERT_EQUAL_UINT32(3000, g[1].ms);
  assertText(t, g[0], "One");
  assertText(t, g[1], "Two");
}

static void test_lrc_multi_stamps() {
  const char *t = "[00:05.00][00:01.00]Chorus";
  TEST_ASSERT_EQUAL_INT(2, parse(t));
  TEST_ASSERT_EQUAL_UINT32(1000, g[0].ms);
  TEST_ASSERT_EQUAL_UINT32(5000, g[1].ms);
  assertText(t, g[0], "Chorus");
  assertText(t, g[1], "Chorus");
}

static void test_lrc_offset() {
  TEST_ASSERT_EQUAL_INT(1, parse("[offset:+500]\n[00:02.00]x"));
  TEST_ASSERT_EQUAL_UINT32(1500, g[0].ms);
  TEST_ASSERT_EQUAL_INT(1, parse("[offset:-250]\n[00:02.00]x"));
  TEST_ASSERT_EQUAL_UINT32(2250, g[0].ms);
  TEST_ASSERT_EQUAL_INT(1, parse("[offset:+5000]\n[00:02.00]x"));
  TEST_ASSERT_EQUAL_UINT32(0, g[0].ms);
}

static void test_lrc_formats() {
  TEST_ASSERT_EQUAL_INT(3, parse("[01:02]a\n[01:02.3]b\n[01:02.345]c\n"));
  TEST_ASSERT_EQUAL_UINT32(62000, g[0].ms);
  TEST_ASSERT_EQUAL_UINT32(62300, g[1].ms);
  TEST_ASSERT_EQUAL_UINT32(62345, g[2].ms);
}

static void test_lrc_tags_and_crlf() {
  const char *t = "[ar:Someone]\r\n[ti:Song]\r\n[00:00.10]A\r\n";
  TEST_ASSERT_EQUAL_INT(1, parse(t));
  TEST_ASSERT_EQUAL_UINT32(100, g[0].ms);
  assertText(t, g[0], "A");
}

static void test_lrc_empty_and_index() {
  const char *t = "[00:01.00]A\n[00:02.00]\n[00:03.00]C\n";
  TEST_ASSERT_EQUAL_INT(3, parse(t));
  TEST_ASSERT_EQUAL_UINT32(0, g[1].len);
  TEST_ASSERT_EQUAL_INT(-1, lrcIndexAt(g, 3, 0));
  TEST_ASSERT_EQUAL_INT(0, lrcIndexAt(g, 3, 1000));
  TEST_ASSERT_EQUAL_INT(1, lrcIndexAt(g, 3, 2500));
  TEST_ASSERT_EQUAL_INT(2, lrcIndexAt(g, 3, 3600000));
}

static void test_lrc_plain_text() { TEST_ASSERT_EQUAL_INT(0, parse("just words\nno stamps")); }

void runLrcTests() {
  RUN_TEST(test_lrc_basic);
  RUN_TEST(test_lrc_multi_stamps);
  RUN_TEST(test_lrc_offset);
  RUN_TEST(test_lrc_formats);
  RUN_TEST(test_lrc_tags_and_crlf);
  RUN_TEST(test_lrc_empty_and_index);
  RUN_TEST(test_lrc_plain_text);
}
