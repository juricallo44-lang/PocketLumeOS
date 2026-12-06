// Music cover cache rules (os_logic/thumbcache.h): where a new thumbnail goes
// and which rows keep their covers.
#include <stdint.h>
#include <unity.h>

#include "os_logic/thumbcache.h"

using namespace oslogic;

static void test_thumb_free_slot_under_cap() {
  ThumbSlot s[4] = {};
  s[0] = {true, 48, 0, 5};
  TEST_ASSERT_EQUAL(1, pickThumbSlot(s, 4, 48, 2));
}

static void test_thumb_evicts_lru_at_cap() {
  ThumbSlot s[4] = {};
  s[0] = {true, 48, 0, 9};
  s[1] = {true, 48, 0, 3};
  s[2] = {true, 144, 0, 1}; // another size: never counted or evicted
  TEST_ASSERT_EQUAL(1, pickThumbSlot(s, 4, 48, 2));
}

static void test_thumb_all_pinned_at_cap_refuses() {
  ThumbSlot s[4] = {};
  s[0] = {true, 144, 1, 1};
  s[1] = {true, 144, 2, 2};
  // a free slot is there, but the size is at its cap and every thumbnail is on screen
  TEST_ASSERT_EQUAL(-1, pickThumbSlot(s, 4, 144, 2));
}

static void test_thumb_lru_skips_pinned_and_wraps() {
  ThumbSlot s[3] = {};
  s[0] = {true, 96, 1, 0xFFFFFFF0u}; // oldest but on screen
  s[1] = {true, 96, 0, 0xFFFFFFF8u}; // older than s[2] across the clock wrap
  s[2] = {true, 96, 0, 4};
  TEST_ASSERT_EQUAL(1, pickThumbSlot(s, 3, 96, 3));
}

static void test_thumb_no_free_slot() {
  ThumbSlot s[2] = {};
  s[0] = {true, 144, 1, 1};
  s[1] = {true, 144, 1, 2};
  TEST_ASSERT_EQUAL(-1, pickThumbSlot(s, 2, 48, 8)); // under the cap, but nowhere to put it
}

static void test_thumb_near_view() {
  // view 100..299 (200 px): rows within one view height above or below keep covers
  TEST_ASSERT_TRUE(nearView(150, 205, 100, 299));
  TEST_ASSERT_TRUE(nearView(450, 505, 100, 299));
  TEST_ASSERT_TRUE(nearView(-150, -95, 100, 299));
  TEST_ASSERT_FALSE(nearView(520, 575, 100, 299));
  TEST_ASSERT_FALSE(nearView(-200, -110, 100, 299));
}

void runThumbCacheTests() {
  RUN_TEST(test_thumb_free_slot_under_cap);
  RUN_TEST(test_thumb_evicts_lru_at_cap);
  RUN_TEST(test_thumb_all_pinned_at_cap_refuses);
  RUN_TEST(test_thumb_lru_skips_pinned_and_wraps);
  RUN_TEST(test_thumb_no_free_slot);
  RUN_TEST(test_thumb_near_view);
}
