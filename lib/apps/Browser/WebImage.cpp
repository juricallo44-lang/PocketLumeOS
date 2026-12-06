#include "WebImage.h"

#include <atomic>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <new>
#include <string.h>

#include "os_logic/pjpeg.h"
#include "src/extra/libs/sjpg/tjpgd.h"

// LVGL compiles lodepng as C; its header adds C++ wrappers, so declare only
// the one C function used here. The result is allocated with lv_mem_alloc.
extern "C" unsigned lodepng_decode32(unsigned char **out, unsigned *w, unsigned *h, const unsigned char *in,
                                     size_t insize);

namespace WebImage {

struct Job {
  uint8_t *data = nullptr; // downloaded file, freed by the task as soon as it is decoded
  size_t len = 0;
  int maxW = 0;
  int maxH = 0;
  uint8_t bgR = 0, bgG = 0, bgB = 0;
  lv_color_t *px = nullptr;
  int w = 0;
  int h = 0;
  const char *err = nullptr;
  std::atomic<int> refs{2}; // task + app
  std::atomic<bool> cancel{false};
  std::atomic<uint8_t> st{static_cast<uint8_t>(State::Running)};
};

namespace {
constexpr size_t kJpegPool = 6144;       // TJpgDec work area (JD_FASTDECODE 1 needs up to about 4.4 KB)
constexpr uint32_t kMaxJpegPixels = 40u * 1000u * 1000u;
constexpr uint32_t kTaskStack = 16384;
constexpr size_t kProgressiveMemory = 3u * 1024u * 1024u; // working memory for a progressive JPEG

void *psCalloc(size_t n) { return heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

void destroy(Job *j) {
  if (j->data) heap_caps_free(j->data);
  if (j->px) heap_caps_free(j->px);
  delete j;
}

void drop(Job *j) {
  if (j->refs.fetch_sub(1, std::memory_order_acq_rel) == 1) destroy(j);
}

bool cancelled(const Job *j) { return j->cancel.load(std::memory_order_relaxed); }

// Fit inside maxW x maxH keeping the aspect ratio, never enlarged.
void fitSize(int w, int h, int maxW, int maxH, int &ow, int &oh) {
  float s = 1.0f;
  if (w > maxW) s = (float)maxW / (float)w;
  if ((float)h * s > (float)maxH) s = (float)maxH / (float)h;
  ow = (int)((float)w * s + 0.5f);
  oh = (int)((float)h * s + 0.5f);
  if (ow < 1) ow = 1;
  if (oh < 1) oh = 1;
}

// Box filter from src (sw x sh, RGB or RGBA bytes) into dst (dw x dh, dw <= sw, dh <= sh).
bool boxScale(const uint8_t *src, int sw, int sh, int bpp, const Job *j, lv_color_t *dst, int dw, int dh) {
  for (int oy = 0; oy < dh; ++oy) {
    if (cancelled(j)) return false;
    int y0 = (int)((int64_t)oy * sh / dh), y1 = (int)((int64_t)(oy + 1) * sh / dh);
    if (y1 <= y0) y1 = y0 + 1;
    for (int ox = 0; ox < dw; ++ox) {
      int x0 = (int)((int64_t)ox * sw / dw), x1 = (int)((int64_t)(ox + 1) * sw / dw);
      if (x1 <= x0) x1 = x0 + 1;
      uint32_t r = 0, g = 0, b = 0, n = 0;
      for (int y = y0; y < y1; ++y) {
        const uint8_t *p = src + ((size_t)y * (size_t)sw + (size_t)x0) * (size_t)bpp;
        for (int x = x0; x < x1; ++x, p += bpp) {
          if (bpp == 4) {
            uint32_t a = p[3], ia = 255 - a;
            r += (p[0] * a + j->bgR * ia) / 255;
            g += (p[1] * a + j->bgG * ia) / 255;
            b += (p[2] * a + j->bgB * ia) / 255;
          } else {
            r += p[0];
            g += p[1];
            b += p[2];
          }
          ++n;
        }
      }
      dst[(size_t)oy * (size_t)dw + (size_t)ox] = lv_color_make((uint8_t)(r / n), (uint8_t)(g / n), (uint8_t)(b / n));
    }
  }
  return true;
}

bool finish(Job *j, const uint8_t *src, int sw, int sh, int bpp) {
  int dw, dh;
  fitSize(sw, sh, j->maxW, j->maxH, dw, dh);
  if (dw > sw) dw = sw;
  if (dh > sh) dh = sh;
  j->px = static_cast<lv_color_t *>(heap_caps_malloc((size_t)dw * (size_t)dh * sizeof(lv_color_t),
                                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!j->px) {
    j->err = "Not enough memory for this picture";
    return false;
  }
  if (!boxScale(src, sw, sh, bpp, j, j->px, dw, dh)) return false;
  j->w = dw;
  j->h = dh;
  return true;
}

// Largest reduction (1/2, 1/4, 1/8) that still leaves at least the final size.
uint8_t jpegScale(int w, int h, int dw, int dh) {
  uint8_t scale = 0;
  while (scale < 3 && (w >> (scale + 1)) >= dw && (h >> (scale + 1)) >= dh) ++scale;
  return scale;
}

// ------------------------------------------------------------ progressive JPEG (os_logic)
void *psAlloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
void psFree(void *p) { heap_caps_free(p); }
bool jobRunning(void *ctx) { return !cancelled(static_cast<const Job *>(ctx)); }

// TJpgDec reads baseline files only; progressive ones (most photos on modern
// sites) go through oslogic::pjpegDecode, which decodes straight to the reduced
// size and keeps only the coefficients that size needs.
bool decodeProgressive(Job *j) {
  oslogic::PjpegInfo info{};
  if (!oslogic::pjpegInfo(j->data, j->len, info)) {
    j->err = "This picture is damaged";
    return false;
  }
  int dw, dh;
  fitSize(info.width, info.height, j->maxW, j->maxH, dw, dh);
  oslogic::PjpegOptions opt;
  opt.scale = jpegScale(info.width, info.height, dw, dh);
  opt.maxMemory = kProgressiveMemory;
  opt.alloc = psAlloc;
  opt.release = psFree;
  opt.keepGoing = jobRunning;
  opt.ctx = j;
  oslogic::PjpegResult r = oslogic::pjpegDecode(j->data, j->len, opt);
  heap_caps_free(j->data); // the file is no longer needed
  j->data = nullptr;
  switch (r.status) {
  case oslogic::PjpegStatus::Ok: {
    bool ok = finish(j, r.rgb, r.width, r.height, 3);
    heap_caps_free(r.rgb);
    return ok;
  }
  case oslogic::PjpegStatus::NoMemory:
    j->err = "Not enough memory for this picture";
    return false;
  case oslogic::PjpegStatus::Unsupported:
    j->err = "This kind of JPEG can't be shown";
    return false;
  case oslogic::PjpegStatus::Stopped:
    return false;
  default:
    j->err = "This picture is damaged";
    return false;
  }
}

// ------------------------------------------------------------ JPEG (TJpgDec)
struct JpegIo {
  const uint8_t *data;
  size_t len;
  size_t pos;
  uint8_t *rgb; // scaled frame, RGB888
  int sw;
  int sh;
  const Job *job;
};

size_t jpegIn(JDEC *jd, uint8_t *buf, size_t n) {
  auto *io = static_cast<JpegIo *>(jd->device);
  size_t left = io->len - io->pos;
  if (n > left) n = left;
  if (buf) memcpy(buf, io->data + io->pos, n);
  io->pos += n;
  return n;
}

int jpegOut(JDEC *jd, void *bitmap, JRECT *r) {
  auto *io = static_cast<JpegIo *>(jd->device);
  if (cancelled(io->job)) return 0;
  const uint8_t *s = static_cast<const uint8_t *>(bitmap);
  int bw = r->right - r->left + 1;
  int n = bw;
  if (r->left + n > io->sw) n = io->sw - r->left;
  for (int y = r->top; y <= r->bottom && y < io->sh; ++y) {
    if (n > 0) memcpy(io->rgb + ((size_t)y * (size_t)io->sw + r->left) * 3, s, (size_t)n * 3);
    s += (size_t)bw * 3;
  }
  return 1;
}

bool decodeJpeg(Job *j) {
  void *pool = heap_caps_malloc(kJpegPool, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!pool) pool = heap_caps_malloc(kJpegPool, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!pool) {
    j->err = "Not enough memory for this picture";
    return false;
  }
  JDEC jd;
  JpegIo io{j->data, j->len, 0, nullptr, 0, 0, j};
  JRESULT rc = jd_prepare(&jd, jpegIn, pool, kJpegPool, &io);
  if (rc != JDR_OK) {
    heap_caps_free(pool);
    if (rc == JDR_FMT3) return decodeProgressive(j); // progressive (or another format TJpgDec lacks)
    j->err = "This picture is damaged";
    return false;
  }
  if ((uint32_t)jd.width * jd.height > kMaxJpegPixels) {
    heap_caps_free(pool);
    j->err = "This picture is too large to show";
    return false;
  }
  int dw, dh;
  fitSize(jd.width, jd.height, j->maxW, j->maxH, dw, dh);
  uint8_t scale = jpegScale(jd.width, jd.height, dw, dh);
  io.sw = (jd.width + (1 << scale) - 1) >> scale;
  io.sh = (jd.height + (1 << scale) - 1) >> scale;
  io.rgb = static_cast<uint8_t *>(psCalloc((size_t)io.sw * (size_t)io.sh * 3));
  if (!io.rgb) {
    heap_caps_free(pool);
    j->err = "Not enough memory for this picture";
    return false;
  }
  rc = jd_decomp(&jd, jpegOut, scale);
  heap_caps_free(pool);
  heap_caps_free(j->data); // the file is no longer needed
  j->data = nullptr;
  bool ok = false;
  if (rc == JDR_OK) ok = finish(j, io.rgb, io.sw, io.sh, 3);
  else if (rc != JDR_INTR) j->err = "This picture is damaged";
  heap_caps_free(io.rgb);
  return ok;
}

// ------------------------------------------------------------ PNG (lodepng)
uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

bool decodePng(Job *j) {
  if (j->len < 33) {
    j->err = "This picture is damaged";
    return false;
  }
  uint32_t w = be32(j->data + 16), h = be32(j->data + 20); // IHDR
  if (w == 0 || h == 0 || w > 16384 || h > 16384 || (uint64_t)w * h > kMaxPngPixels) {
    j->err = "This picture is too large to show";
    return false;
  }
  // lodepng holds the inflated rows and the RGBA result at the same time
  size_t need = (size_t)w * h * 4 * 2 + 128 * 1024;
  if (heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < need) {
    j->err = "Not enough memory for this picture";
    return false;
  }
  unsigned char *rgba = nullptr;
  unsigned ow = 0, oh = 0;
  unsigned e = lodepng_decode32(&rgba, &ow, &oh, j->data, j->len);
  heap_caps_free(j->data);
  j->data = nullptr;
  if (e || !rgba) {
    if (rgba) lv_mem_free(rgba);
    j->err = "This picture is damaged";
    return false;
  }
  bool ok = !cancelled(j) && finish(j, rgba, (int)ow, (int)oh, 4);
  lv_mem_free(rgba);
  return ok;
}

bool isJpeg(const uint8_t *d, size_t n) { return n >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF; }

bool isPng(const uint8_t *d, size_t n) {
  static const uint8_t kMagic[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  return n >= 8 && !memcmp(d, kMagic, 8);
}

void task(void *arg) {
  Job *j = static_cast<Job *>(arg);
  bool ok = false;
  if (!cancelled(j)) ok = isJpeg(j->data, j->len) ? decodeJpeg(j) : decodePng(j);
  if (!ok && !j->err) j->err = "Picture stopped";
  j->st.store(static_cast<uint8_t>(ok ? State::Done : State::Failed), std::memory_order_release);
  drop(j);
  vTaskDeleteWithCaps(nullptr);
}
} // namespace

const char *unsupportedKind(const uint8_t *d, size_t n) {
  if (isJpeg(d, n) || isPng(d, n)) return nullptr;
  if (n >= 4 && !memcmp(d, "GIF8", 4)) return "GIF";
  if (n >= 12 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBP", 4)) return "WebP";
  if (n >= 12 && !memcmp(d + 4, "ftyp", 4)) return (!memcmp(d + 8, "avif", 4) || !memcmp(d + 8, "avis", 4)) ? "AVIF" : "HEIF";
  if (n >= 2 && d[0] == 'B' && d[1] == 'M') return "BMP";
  if (n >= 4 && d[0] == 0 && d[1] == 0 && d[2] == 1 && d[3] == 0) return "ICO";
  size_t look = n < 1024 ? n : 1024;
  for (size_t i = 0; i + 4 <= look; ++i)
    if (d[i] == '<' && (d[i + 1] == 's' || d[i + 1] == 'S') && (d[i + 2] == 'v' || d[i + 2] == 'V') &&
        (d[i + 3] == 'g' || d[i + 3] == 'G'))
      return "SVG";
  return "unknown";
}

Job *start(uint8_t *data, size_t len, int maxW, int maxH, lv_color_t background, const char **why) {
  static const char *const kNoMem = "Not enough memory for this picture";
  Job *j = new (std::nothrow) Job();
  if (!j) {
    heap_caps_free(data);
    if (why) *why = kNoMem;
    return nullptr;
  }
  j->data = data;
  j->len = len;
  j->maxW = maxW > 0 ? maxW : 1;
  j->maxH = maxH > 0 ? maxH : 1;
  uint32_t c = lv_color_to32(background);
  j->bgR = (uint8_t)(c >> 16);
  j->bgG = (uint8_t)(c >> 8);
  j->bgB = (uint8_t)c;
  // low priority on core 0 (Wi-Fi and the net task outrank it); stack in PSRAM so
  // internal RAM stays free for Wi-Fi and TLS (WebImage never writes internal flash)
  if (xTaskCreatePinnedToCoreWithCaps(task, "webimg", kTaskStack, j, 1, nullptr, 0,
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
    destroy(j);
    if (why) *why = kNoMem;
    return nullptr;
  }
  return j;
}

State state(const Job *job) { return static_cast<State>(job->st.load(std::memory_order_acquire)); }

lv_color_t *takePixels(Job *job, int &w, int &h) {
  lv_color_t *p = job->px;
  job->px = nullptr;
  w = job->w;
  h = job->h;
  return p;
}

const char *error(const Job *job) { return job->err ? job->err : "Picture stopped"; }

void release(Job *job) {
  if (!job) return;
  job->cancel.store(true, std::memory_order_relaxed);
  drop(job);
}

} // namespace WebImage
