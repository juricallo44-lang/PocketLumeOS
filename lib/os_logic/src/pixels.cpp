#include "os_logic/pixels.h"

namespace oslogic {
namespace {
inline uint8_t clamp8(int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }

// JFIF: R = Y + 1.402 V', G = Y - 0.344136 U' - 0.714136 V', B = Y + 1.772 U'
// (U' = U - 128, V' = V - 128), in 16.16 fixed point with rounding.
inline void yuvPixel(int y, int u, int v, uint8_t *d) {
  constexpr int kRv = 91881, kGu = 22554, kGv = 46802, kBu = 116130, kHalf = 1 << 15;
  int yy = y << 16;
  d[0] = clamp8((yy + kRv * v + kHalf) >> 16);
  d[1] = clamp8((yy - kGu * u - kGv * v + kHalf) >> 16);
  d[2] = clamp8((yy + kBu * u + kHalf) >> 16);
}
} // namespace

void yuyvToRgb888(const uint8_t *src, int w, int h, uint8_t *dst) {
  if (!src || !dst || w <= 0 || h <= 0) return;
  size_t pairs = (size_t)(w / 2) * (size_t)h;
  for (size_t i = 0; i < pairs; ++i, src += 4, dst += 6) {
    int u = (int)src[1] - 128, v = (int)src[3] - 128;
    yuvPixel(src[0], u, v, dst);
    yuvPixel(src[2], u, v, dst + 3);
  }
}

void rgb565beToRgb888(const uint8_t *src, int w, int h, uint8_t *dst) {
  if (!src || !dst || w <= 0 || h <= 0) return;
  size_t n = (size_t)w * (size_t)h;
  for (size_t i = 0; i < n; ++i, src += 2, dst += 3) {
    unsigned c = (unsigned)src[0] << 8 | src[1];
    unsigned r = c >> 11, g = (c >> 5) & 63, b = c & 31;
    dst[0] = (uint8_t)(r << 3 | r >> 2);
    dst[1] = (uint8_t)(g << 2 | g >> 4);
    dst[2] = (uint8_t)(b << 3 | b >> 2);
  }
}

void rgb888Thumb(const uint8_t *src, int w, int h, int f, uint8_t *dst) {
  if (!src || !dst || f <= 0 || w < f || h < f) return;
  int tw = w / f, th = h / f;
  unsigned area = (unsigned)(f * f);
  for (int ty = 0; ty < th; ++ty) {
    for (int tx = 0; tx < tw; ++tx) {
      unsigned sum[3] = {0, 0, 0};
      for (int y = 0; y < f; ++y) {
        const uint8_t *p = src + ((size_t)(ty * f + y) * (size_t)w + (size_t)(tx * f)) * 3;
        for (int x = 0; x < f; ++x, p += 3) {
          sum[0] += p[0];
          sum[1] += p[1];
          sum[2] += p[2];
        }
      }
      unsigned r = (sum[0] + area / 2) / area, g = (sum[1] + area / 2) / area, b = (sum[2] + area / 2) / area;
      unsigned c = (r >> 3) << 11 | (g >> 2) << 5 | b >> 3;
      uint8_t *d = dst + ((size_t)ty * (size_t)tw + (size_t)tx) * 2;
      d[0] = (uint8_t)(c >> 8);
      d[1] = (uint8_t)c;
    }
  }
}

void halveYuyv(const uint8_t *src, int w, int h, uint8_t *dst) {
  const size_t stride = (size_t)w * 2;
  for (int y = 0; y + 1 < h; y += 2) {
    for (int x = 0; x + 3 < w; x += 4) { // 4 pixels (Y0 U Y1 V Y2 U Y3 V) of two rows become 2
      const uint8_t *a = src + (size_t)y * stride + (size_t)x * 2;
      const uint8_t *b = a + stride;
      *dst++ = (uint8_t)((a[0] + a[2] + b[0] + b[2] + 2) >> 2);
      *dst++ = (uint8_t)((a[1] + a[5] + b[1] + b[5] + 2) >> 2);
      *dst++ = (uint8_t)((a[4] + a[6] + b[4] + b[6] + 2) >> 2);
      *dst++ = (uint8_t)((a[3] + a[7] + b[3] + b[7] + 2) >> 2);
    }
  }
}

void halveRgb565be(const uint8_t *src, int w, int h, uint8_t *dst) {
  const size_t stride = (size_t)w * 2;
  for (int y = 0; y + 1 < h; y += 2) {
    for (int x = 0; x + 1 < w; x += 2) {
      const uint8_t *a = src + (size_t)y * stride + (size_t)x * 2;
      const uint8_t *px[4] = {a, a + 2, a + stride, a + stride + 2};
      unsigned r = 0, g = 0, b = 0;
      for (const uint8_t *q : px) {
        unsigned v = ((unsigned)q[0] << 8) | q[1];
        r += v >> 11;
        g += (v >> 5) & 63u;
        b += v & 31u;
      }
      unsigned v = (((r + 2) >> 2) << 11) | (((g + 2) >> 2) << 5) | ((b + 2) >> 2);
      *dst++ = (uint8_t)(v >> 8);
      *dst++ = (uint8_t)v;
    }
  }
}

} // namespace oslogic
