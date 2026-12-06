// Raw camera pixel conversions (os_logic/pixels.h): YUV 4:2:2 and RGB565 to
// RGB888 for lossless photos, and the box-filtered thumbnail.
#include <stdint.h>
#include <string.h>
#include <unity.h>

#include "os_logic/pixels.h"

using namespace oslogic;

namespace {
void expectRgb(const uint8_t *p, int r, int g, int b) {
  TEST_ASSERT_INT_WITHIN(1, r, p[0]);
  TEST_ASSERT_INT_WITHIN(1, g, p[1]);
  TEST_ASSERT_INT_WITHIN(1, b, p[2]);
}
} // namespace

static void test_pixels_yuyv() {
  // two pixel pairs: black and white sharing neutral chroma, then pure red (JFIF: Y 76, U 85, V 255)
  const uint8_t yuyv[8] = {0, 128, 255, 128, 76, 85, 76, 255};
  uint8_t rgb[12];
  yuyvToRgb888(yuyv, 4, 1, rgb);
  expectRgb(rgb, 0, 0, 0);
  expectRgb(rgb + 3, 255, 255, 255);
  expectRgb(rgb + 6, 254, 0, 0);
  expectRgb(rgb + 9, 254, 0, 0);
  // mid grey stays grey; values outside the RGB cube are clamped, not wrapped
  const uint8_t grey[4] = {128, 128, 128, 128};
  yuyvToRgb888(grey, 2, 1, rgb);
  expectRgb(rgb, 128, 128, 128);
  const uint8_t over[4] = {250, 255, 250, 255};
  yuyvToRgb888(over, 2, 1, rgb);
  TEST_ASSERT_EQUAL(255, rgb[0]);
  TEST_ASSERT_TRUE(rgb[1] < 200);
  // nothing happens with bad arguments
  memset(rgb, 7, sizeof(rgb));
  yuyvToRgb888(nullptr, 2, 1, rgb);
  yuyvToRgb888(yuyv, 0, 1, rgb);
  TEST_ASSERT_EQUAL(7, rgb[0]);
}

static void test_pixels_rgb565() {
  // white, black, pure red, pure green, pure blue, high byte first
  const uint8_t px[10] = {0xFF, 0xFF, 0x00, 0x00, 0xF8, 0x00, 0x07, 0xE0, 0x00, 0x1F};
  uint8_t rgb[15];
  rgb565beToRgb888(px, 5, 1, rgb);
  expectRgb(rgb, 255, 255, 255);
  expectRgb(rgb + 3, 0, 0, 0);
  expectRgb(rgb + 6, 255, 0, 0);
  expectRgb(rgb + 9, 0, 255, 0);
  expectRgb(rgb + 12, 0, 0, 255);
  // a middle value: r 16 of 31 -> 132, g 32 of 63 -> 130, b 8 of 31 -> 66
  const uint8_t mid[2] = {(uint8_t)(16 << 3 | 32 >> 3), (uint8_t)((32 & 7) << 5 | 8)};
  rgb565beToRgb888(mid, 1, 1, rgb);
  TEST_ASSERT_EQUAL(132, rgb[0]);
  TEST_ASSERT_EQUAL(130, rgb[1]);
  TEST_ASSERT_EQUAL(66, rgb[2]);
}

static void test_pixels_thumb() {
  // 4x2 picture, 2x2 blocks: left block white/black checker (average grey), right block red
  uint8_t src[4 * 2 * 3];
  const uint8_t row0[12] = {255, 255, 255, 0, 0, 0, 255, 0, 0, 255, 0, 0};
  const uint8_t row1[12] = {0, 0, 0, 255, 255, 255, 255, 0, 0, 255, 0, 0};
  memcpy(src, row0, 12);
  memcpy(src + 12, row1, 12);
  uint8_t out[4] = {0};
  rgb888Thumb(src, 4, 2, 2, out);
  unsigned grey = (unsigned)out[0] << 8 | out[1];
  TEST_ASSERT_EQUAL_HEX16((128 >> 3) << 11 | (128 >> 2) << 5 | 128 >> 3, grey);
  unsigned red = (unsigned)out[2] << 8 | out[3];
  TEST_ASSERT_EQUAL_HEX16(0xF800, red);
  // a remainder row or column is cut off; a factor larger than the picture does nothing
  uint8_t one[2] = {1, 2};
  rgb888Thumb(src, 4, 2, 3, one);
  TEST_ASSERT_EQUAL(1, one[0]);
}

void test_pixels_halve_yuyv() {
  // 8 x 2 pixels: two output pairs. Each output Y averages a 2 x 2 block, each
  // U and V the four input pairs' U and V.
  const uint8_t src[2 * 16] = {
      10, 100, 20, 200, 30, 110, 40, 210, 0, 128, 0, 128, 255, 128, 255, 128,
      50, 102, 60, 202, 70, 112, 80, 212, 0, 128, 1, 128, 255, 128, 254, 128,
  };
  uint8_t dst[8] = {};
  oslogic::halveYuyv(src, 8, 2, dst);
  const uint8_t want[8] = {35, 106, 55, 206, 0, 128, 255, 128};
  TEST_ASSERT_EQUAL_UINT8_ARRAY(want, dst, 8);
}

void test_pixels_halve_rgb565() {
  // 4 x 2: white, black, two reds / mixed greens and blues
  auto px = [](unsigned r, unsigned g, unsigned b) { return (uint16_t)((r << 11) | (g << 5) | b); };
  const uint16_t in[8] = {px(31, 63, 31), px(31, 63, 31), px(31, 0, 0), px(0, 63, 0),
                          px(31, 63, 31), px(31, 63, 31), px(0, 0, 31), px(0, 0, 0)};
  uint8_t src[16];
  for (int i = 0; i < 8; ++i) {
    src[2 * i] = (uint8_t)(in[i] >> 8);
    src[2 * i + 1] = (uint8_t)in[i];
  }
  uint8_t dst[4] = {};
  oslogic::halveRgb565be(src, 4, 2, dst);
  TEST_ASSERT_EQUAL_HEX16(px(31, 63, 31), (uint16_t)((dst[0] << 8) | dst[1])); // white stays white
  TEST_ASSERT_EQUAL_HEX16(px(8, 16, 8), (uint16_t)((dst[2] << 8) | dst[3]));   // (31+2)/4, (63+2)/4, (31+2)/4
}

void runPixelTests() {
  RUN_TEST(test_pixels_yuyv);
  RUN_TEST(test_pixels_rgb565);
  RUN_TEST(test_pixels_thumb);
  RUN_TEST(test_pixels_halve_yuyv);
  RUN_TEST(test_pixels_halve_rgb565);
}
