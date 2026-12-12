#include "Display.h"

#include "board_pins.h"

#include <Arduino.h>
#include <Arduino_GFX_Library.h>
#if BOARD_LCD_DRIVER == LCD_DRV_ST77922
#include <Arduino_ST77922.h>
#endif
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <string.h>
#ifdef DEVTOOLS
#include <mbedtls/base64.h>
#include "AudioHal.h"
#endif

#include "I2CBus.h"
#include "TouchDriver.h"
#include "lv_mem_psram.h"

extern "C" {
void *lv_psram_malloc(size_t size) { return heap_caps_malloc(size ? size : 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
void lv_psram_free(void *p) { heap_caps_free(p); }
void *lv_psram_realloc(void *p, size_t size) {
  return heap_caps_realloc(p, size ? size : 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
}

namespace {
constexpr int kBufLines = 120;
Arduino_DataBus *s_bus = nullptr;
#if BOARD_LCD_DRIVER == LCD_DRV_ST77922
Arduino_ST77922 *s_gfx = nullptr;
#else
Arduino_TFT *s_gfx = nullptr;
bool s_invert = (LCD_INVERT != 0);
bool s_bgr = (LCD_BGR != 0);
#endif
bool s_swap = true;
uint8_t s_variant = 0;

lv_disp_draw_buf_t s_drawBuf;
lv_disp_drv_t s_dispDrv;
lv_indev_drv_t s_indevDrv;
lv_indev_t *s_indev = nullptr;

// stats
volatile uint32_t s_lastFlushUs = 0;
volatile uint32_t s_maxFlushUs = 0;
volatile int64_t s_frameDoneUs = 0;
volatile uint32_t s_frames = 0;
uint32_t s_fps = 0;
uint32_t s_fpsWindowStart = 0;
uint32_t s_fpsFramesAtStart = 0;
bool s_firstFrame = false;

// backlight
uint8_t s_bl = 0;
uint8_t s_blFrom = 0, s_blTo = 0;
uint32_t s_blStart = 0, s_blDur = 0;
bool s_blFading = false;

// touch
volatile int64_t s_pressUs = 0;
volatile uint32_t s_touchMs = 0;
bool s_wasPressed = false;
volatile bool s_screenOff = false;
bool s_swallow = false;
volatile bool s_wakeReq = false;
lv_coord_t s_lastX = 0, s_lastY = 0;

#ifdef DEVTOOLS
// Developer tools (debug builds only): a PSRAM mirror of everything flushed to
// the panel, dumped over serial on "SHOT", and touch injection ("TAP x y",
// "LONG x y", "SWIPE x1 y1 x2 y2 ms") so a host script can see and drive the UI.
uint16_t *s_mirror = nullptr;
struct Inject {
  bool active = false;
  int16_t x1 = 0, y1 = 0, x2 = 0, y2 = 0;
  uint32_t t0 = 0, dur = 0;
} s_inj;
char s_cmd[64];
size_t s_cmdLen = 0;

void mirrorArea(const lv_area_t *a, const lv_color_t *src) {
  if (!s_mirror) return;
  int w = a->x2 - a->x1 + 1;
  for (int y = a->y1; y <= a->y2; ++y) {
    if (y < 0 || y >= LCD_HEIGHT) continue;
    memcpy(&s_mirror[y * LCD_WIDTH + a->x1], &src[(y - a->y1) * w], (size_t)w * 2);
  }
}

void dumpMirror() {
  if (!s_mirror) return;
  char head[48];
  int n = snprintf(head, sizeof(head), "SSBEGIN %d %d %d\n", LCD_WIDTH, LCD_HEIGHT, s_swap ? 1 : 0);
  Serial.write(reinterpret_cast<const uint8_t *>(head), n);
  static char line[16 + 4 * ((LCD_WIDTH * 2 + 2) / 3) + 2];
  for (int y = 0; y < LCD_HEIGHT; ++y) {
    int k = snprintf(line, sizeof(line), "SS:%d:", y);
    size_t out = 0;
    mbedtls_base64_encode(reinterpret_cast<unsigned char *>(line + k), sizeof(line) - k - 2, &out,
                          reinterpret_cast<const unsigned char *>(&s_mirror[y * LCD_WIDTH]), LCD_WIDTH * 2);
    line[k + out] = '\n';
    Serial.write(reinterpret_cast<const uint8_t *>(line), k + out + 1);
  }
  Serial.write(reinterpret_cast<const uint8_t *>("SSEND\n"), 6);
}

// Fast RLE-compressed binary frame dump for smooth USB video recording (DEVTOOLS only).
// Format: "RSH1" (4B) + uint16 w + uint16 h + uint8 swap + uint8 pad + uint32 payloadBytes
// Payload: sequence of packets:
//   flag 0x80|count (count 1..128): repeat next 2-byte pixel `count` times
//   flag count-1    (count 1..128): `count` literal 2-byte pixels follow
void dumpMirrorRle() {
  if (!s_mirror) return;
  constexpr size_t kTotalPx = (size_t)LCD_WIDTH * LCD_HEIGHT;
  // Worst case RLE is <= 2.02x raw; allocate in PSRAM once
  static uint8_t *s_rle = nullptr;
  if (!s_rle) {
    s_rle = static_cast<uint8_t *>(heap_caps_malloc(kTotalPx * 2 + 4096, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  }
  if (!s_rle) return;
  size_t out = 0;
  size_t i = 0;
  while (i < kTotalPx) {
    uint16_t px = s_mirror[i];
    size_t run = 1;
    while (run < 128 && i + run < kTotalPx && s_mirror[i + run] == px) ++run;
    if (run >= 3) {
      s_rle[out++] = (uint8_t)(0x80u | (run - 1));
      s_rle[out++] = (uint8_t)(px & 0xFF);
      s_rle[out++] = (uint8_t)(px >> 8);
      i += run;
    } else {
      size_t start = i;
      size_t lit = 0;
      while (lit < 128 && i < kTotalPx) {
        if (i + 2 < kTotalPx && s_mirror[i] == s_mirror[i + 1] && s_mirror[i] == s_mirror[i + 2]) break;
        ++i;
        ++lit;
      }
      s_rle[out++] = (uint8_t)(lit - 1);
      memcpy(s_rle + out, &s_mirror[start], lit * 2);
      out += lit * 2;
    }
  }
  uint8_t hdr[14];
  memcpy(hdr, "RSH1", 4);
  hdr[4] = (uint8_t)(LCD_WIDTH & 0xFF);
  hdr[5] = (uint8_t)(LCD_WIDTH >> 8);
  hdr[6] = (uint8_t)(LCD_HEIGHT & 0xFF);
  hdr[7] = (uint8_t)(LCD_HEIGHT >> 8);
  hdr[8] = s_swap ? 1 : 0;
  hdr[9] = 0;
  uint32_t sz = (uint32_t)out;
  memcpy(hdr + 10, &sz, 4);
  Serial.write(hdr, sizeof(hdr));
  // Write in 1024-byte chunks so USB CDC TX buffer never drops bytes
  size_t sent = 0;
  while (sent < out) {
    size_t chunk = out - sent > 1024 ? 1024 : out - sent;
    size_t w = Serial.write(s_rle + sent, chunk);
    if (w == 0) {
      delay(1);
    } else {
      sent += w;
    }
  }
  Serial.flush();
}

// Drain tapped audio PCM over USB CDC (simultaneous speaker + USB capture, DEVTOOLS only).
// Format: "AUD1" (4B) + uint32 rate + uint8 channels + uint8 bits(16) + uint32 payloadBytes + PCM16LE
void dumpAudioPull() {
  constexpr size_t kMaxSamples = 32768; // 64 KB max per pull
  static int16_t *s_audTmp = nullptr;
  if (!s_audTmp) {
    s_audTmp = static_cast<int16_t *>(heap_caps_malloc(kMaxSamples * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  }
  uint32_t rate = AudioHal::rate();
  uint8_t ch = AudioHal::usbTapChannels();
  size_t n = s_audTmp ? AudioHal::usbTapPop(s_audTmp, kMaxSamples, rate, ch) : 0;
  uint32_t bytes = (uint32_t)(n * sizeof(int16_t));
  uint8_t hdr[14];
  memcpy(hdr, "AUD1", 4);
  memcpy(hdr + 4, &rate, 4);
  hdr[8] = ch;
  hdr[9] = 16;
  memcpy(hdr + 10, &bytes, 4);
  Serial.write(hdr, sizeof(hdr));
  if (bytes > 0) {
    const auto *src = reinterpret_cast<const uint8_t *>(s_audTmp);
    size_t sent = 0;
    while (sent < bytes) {
      size_t chunk = bytes - sent > 1024 ? 1024 : bytes - sent;
      size_t w = Serial.write(src + sent, chunk);
      if (w == 0) delay(1);
      else sent += w;
    }
  }
  Serial.flush();
}

void startInject(int x1, int y1, int x2, int y2, uint32_t dur) {
  s_inj.x1 = (int16_t)x1;
  s_inj.y1 = (int16_t)y1;
  s_inj.x2 = (int16_t)x2;
  s_inj.y2 = (int16_t)y2;
  s_inj.dur = dur;
  s_inj.t0 = millis();
  s_inj.active = true;
}

// print the object that would receive a press at (x, y) and its parents
void hitTest(int x, int y) {
  lv_point_t p = {(lv_coord_t)x, (lv_coord_t)y};
  lv_obj_t *o = lv_indev_search_obj(lv_layer_sys(), &p);
  if (!o) o = lv_indev_search_obj(lv_layer_top(), &p);
  if (!o) o = lv_indev_search_obj(lv_scr_act(), &p);
  Serial.printf("HIT %d %d:", x, y);
  for (int depth = 0; o && depth < 8; ++depth, o = lv_obj_get_parent(o)) {
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    Serial.printf(" <%p %d,%d %dx%d f=%lx>", (void *)o, a.x1, a.y1, a.x2 - a.x1 + 1, a.y2 - a.y1 + 1,
                  (unsigned long)o->flags);
  }
  Serial.println();
}

void runCommand(const char *c) {
  int a = 0, b = 0, x = 0, y = 0, ms = 0;
  if (strcmp(c, "SHOT") == 0) dumpMirror();
  else if (strcmp(c, "RSHOT") == 0) dumpMirrorRle();
  else if (strcmp(c, "AUDPULL") == 0) dumpAudioPull();
  else if (strcmp(c, "AUDOFF") == 0) {
    AudioHal::usbTapEnable(false);
    Serial.println("AUDOFF");
  } else if (strcmp(c, "AUDON") == 0) {
    AudioHal::usbTapEnable(true, 1);
    Serial.printf("AUDOK %u 1\n", (unsigned)AudioHal::rate());
  } else if (sscanf(c, "AUDON %d", &a) == 1) {
    uint8_t ch = (a == 2) ? 2 : 1;
    AudioHal::usbTapEnable(true, ch);
    Serial.printf("AUDOK %u %u\n", (unsigned)AudioHal::rate(), (unsigned)ch);
  } else if (sscanf(c, "HIT %d %d", &a, &b) == 2) hitTest(a, b);
  else if (sscanf(c, "TAP %d %d", &a, &b) == 2) startInject(a, b, a, b, 80);
  else if (sscanf(c, "LONG %d %d", &a, &b) == 2) startInject(a, b, a, b, 900);
  else if (sscanf(c, "SWIPE %d %d %d %d %d", &a, &b, &x, &y, &ms) == 5) startInject(a, b, x, y, (uint32_t)ms);
}

void serviceSerial() {
  while (Serial.available() > 0) {
    int ch = Serial.read();
    if (ch < 0) break;
    if (ch == '\n' || ch == '\r') {
      if (s_cmdLen) {
        s_cmd[s_cmdLen] = 0;
        runCommand(s_cmd);
        s_cmdLen = 0;
      }
    } else if (s_cmdLen < sizeof(s_cmd) - 1) {
      s_cmd[s_cmdLen++] = (char)ch;
    }
  }
}

// true while an injected gesture owns the pointer
bool injectedPoint(lv_indev_data_t *data) {
  if (!s_inj.active) return false;
  uint32_t t = millis() - s_inj.t0;
  if (t > s_inj.dur + 30) {
    s_inj.active = false;
    data->state = LV_INDEV_STATE_REL;
    return true;
  }
  uint32_t k = t > s_inj.dur ? s_inj.dur : t;
  int32_t span = s_inj.dur ? (int32_t)s_inj.dur : 1;
  data->point.x = (lv_coord_t)(s_inj.x1 + (s_inj.x2 - s_inj.x1) * (int32_t)k / span);
  data->point.y = (lv_coord_t)(s_inj.y1 + (s_inj.y2 - s_inj.y1) * (int32_t)k / span);
  data->state = LV_INDEV_STATE_PR;
  return true;
}
#endif

void writeBacklight(uint8_t pct) {
  uint32_t duty = (uint32_t)pct * ((1u << LCD_BL_RES_BITS) - 1) / 100u;
  ledcWrite(LCD_BL, duty);
  s_bl = pct;
}

void flushCb(lv_disp_drv_t *drv, const lv_area_t *a, lv_color_t *color_p) {
  int64_t t0 = esp_timer_get_time();
  int16_t w = (int16_t)(a->x2 - a->x1 + 1);
  int16_t h = (int16_t)(a->y2 - a->y1 + 1);
#ifdef DEVTOOLS
  mirrorArea(a, color_p);
#endif
  if (s_swap) s_gfx->draw16bitBeRGBBitmap(a->x1, a->y1, reinterpret_cast<uint16_t *>(color_p), w, h);
  else s_gfx->draw16bitRGBBitmap(a->x1, a->y1, reinterpret_cast<uint16_t *>(color_p), w, h);
  int64_t t1 = esp_timer_get_time();
  s_lastFlushUs = (uint32_t)(t1 - t0);
  if (s_lastFlushUs > s_maxFlushUs) s_maxFlushUs = s_lastFlushUs;
  if (lv_disp_flush_is_last(drv)) {
    s_frameDoneUs = t1;
    s_frames = s_frames + 1;
    s_firstFrame = true;
  }
  lv_disp_flush_ready(drv);
}

#if BOARD_LCD_DRIVER == LCD_DRV_ST77922 || BOARD_LCD_DRIVER == LCD_DRV_AXS15231B
// QSPI panels (ST77922 / AXS15231B): align x to 4-pixel boundaries.
void rounderCb(lv_disp_drv_t *, lv_area_t *area) {
  area->x1 &= ~3;
  area->x2 |= 3;
  if (area->x2 > LCD_WIDTH - 1) area->x2 = LCD_WIDTH - 1;
}
#endif

void readCb(lv_indev_drv_t *, lv_indev_data_t *data) {
#ifdef DEVTOOLS
  if (injectedPoint(data)) {
    s_touchMs = millis();
    return;
  }
#endif
  TouchPoint pts[TouchDriver::kMaxPoints];
  int n = TouchDriver::read(pts);
  if (n > 0) {
    s_touchMs = millis();
    if (!s_wasPressed) s_pressUs = esp_timer_get_time();
    s_wasPressed = true;
    if (s_screenOff || s_swallow) {
      // first touch only wakes the screen: swallow it until release
      s_swallow = true;
      s_wakeReq = true;
      data->point.x = s_lastX;
      data->point.y = s_lastY;
      data->state = LV_INDEV_STATE_REL;
      return;
    }
    s_lastX = pts[0].x;
    s_lastY = pts[0].y;
    data->point.x = s_lastX;
    data->point.y = s_lastY;
    data->state = LV_INDEV_STATE_PR;
  } else {
    s_wasPressed = false;
    s_swallow = false;
    data->point.x = s_lastX;
    data->point.y = s_lastY;
    data->state = LV_INDEV_STATE_REL;
  }
}

void lvLogCb(const char *buf) { Serial.print(buf); }
} // namespace

namespace Display {

bool begin(const Config &cfg) {
  s_swap = cfg.byteSwap;
  s_variant = cfg.initVariant < LCD_INIT_VARIANT_COUNT ? cfg.initVariant : 0;
#if BOARD_HAS_TCA9554
  // Waveshare ESP32-S3-Touch-LCD-3.5: TCA9554 I2C expander controls LCD_RST & LCD_CS
  if (I2CBus::probe(TCA9554_ADDR)) {
    uint8_t dirMask = (uint8_t)~((1u << TCA9554_LCD_RST_BIT) | (1u << TCA9554_LCD_CS_BIT));
    I2CBus::writeReg8(TCA9554_ADDR, 0x03, dirMask); // configure RST & CS pins as outputs
    // Pulse LCD_RST low -> high, hold LCD_CS low (active)
    I2CBus::writeReg8(TCA9554_ADDR, 0x01, 0x00);
    delay(20);
    I2CBus::writeReg8(TCA9554_ADDR, 0x01, (uint8_t)(1u << TCA9554_LCD_RST_BIT));
    delay(120);
  }
#endif

#if BOARD_LCD_DRIVER == LCD_DRV_ST77922
  s_bus = new Arduino_ESP32QSPI(LCD_CS, LCD_SCLK, LCD_D0, LCD_D1, LCD_D2, LCD_D3);
  s_gfx = new Arduino_ST77922(s_bus, s_variant, cfg.invert, cfg.bgr, LCD_WIDTH, LCD_HEIGHT, LCD_COL_OFFSET,
                              LCD_ROW_OFFSET);
  if (!s_gfx->begin(LCD_QSPI_HZ)) {
    log_e("display: ST77922 begin failed");
    return false;
  }
  s_gfx->setRotation(0);
  log_i("display: ST77922 %dx%d QSPI %d Hz, init '%s', invert=%d bgr=%d swap=%d", LCD_WIDTH, LCD_HEIGHT,
        LCD_QSPI_HZ, Arduino_ST77922::variantName(s_variant), cfg.invert, cfg.bgr, cfg.byteSwap);
#elif BOARD_LCD_DRIVER == LCD_DRV_AXS15231B
  s_invert = cfg.invert;
  s_bgr = cfg.bgr;
  s_bus = new Arduino_ESP32QSPI(LCD_CS, LCD_SCLK, LCD_D0, LCD_D1, LCD_D2, LCD_D3);
  const uint8_t *ops = (s_variant == 1) ? axs15231b_320480_type2_init_operations
                                        : axs15231b_320480_type1_init_operations;
  size_t opsLen = (s_variant == 1) ? sizeof(axs15231b_320480_type2_init_operations)
                                   : sizeof(axs15231b_320480_type1_init_operations);
  s_gfx = new Arduino_AXS15231B(s_bus, LCD_RST, 0, cfg.invert, LCD_WIDTH, LCD_HEIGHT, LCD_COL_OFFSET, LCD_ROW_OFFSET,
                                0, 0, ops, opsLen);
  if (!s_gfx->begin(LCD_QSPI_HZ)) {
    log_e("display: AXS15231B begin failed");
    return false;
  }
  s_gfx->setRotation(0);
  s_gfx->invertDisplay(cfg.invert);
  log_i("display: AXS15231B %dx%d QSPI %d Hz (variant %u)", LCD_WIDTH, LCD_HEIGHT, LCD_QSPI_HZ, s_variant);
#elif BOARD_LCD_DRIVER == LCD_DRV_ST7796
  s_invert = cfg.invert;
  s_bgr = cfg.bgr;
  s_bus = new Arduino_ESP32SPI(LCD_DC, LCD_CS, LCD_SCLK, LCD_MOSI, LCD_MISO);
  s_gfx = new Arduino_ST7796(s_bus, LCD_RST, 0, cfg.invert, LCD_WIDTH, LCD_HEIGHT, LCD_COL_OFFSET, LCD_ROW_OFFSET);
  if (!s_gfx->begin(LCD_SPI_HZ)) {
    log_e("display: ST7796 begin failed");
    return false;
  }
  s_gfx->setRotation(0);
  s_gfx->invertDisplay(cfg.invert);
  log_i("display: ST7796 %dx%d SPI %d Hz", LCD_WIDTH, LCD_HEIGHT, LCD_SPI_HZ);
#elif BOARD_LCD_DRIVER == LCD_DRV_ILI9488
  s_invert = cfg.invert;
  s_bgr = cfg.bgr;
  s_bus = new Arduino_ESP32SPI(LCD_DC, LCD_CS, LCD_SCLK, LCD_MOSI, LCD_MISO);
  s_gfx = new Arduino_ILI9488_18bit(s_bus, LCD_RST, 0, cfg.invert, LCD_WIDTH, LCD_HEIGHT, LCD_COL_OFFSET,
                                    LCD_ROW_OFFSET);
  if (!s_gfx->begin(LCD_SPI_HZ)) {
    log_e("display: ILI9488 begin failed");
    return false;
  }
  s_gfx->setRotation(0);
  s_gfx->invertDisplay(cfg.invert);
  log_i("display: ILI9488 %dx%d SPI %d Hz", LCD_WIDTH, LCD_HEIGHT, LCD_SPI_HZ);
#endif
  return true;
}

void fillRaw(uint16_t rgb565) {
  if (s_gfx) s_gfx->fillScreen(rgb565);
}

void fatal(const char *title, const char *msg) {
  backlightBegin();
  if (s_gfx) {
    s_gfx->fillScreen(0x0000);
    s_gfx->setTextColor(0xFB20);
    s_gfx->setTextSize(3);
    s_gfx->setCursor(12, 40);
    s_gfx->println(title);
    s_gfx->setTextColor(0xFFFF);
    s_gfx->setTextSize(2);
    s_gfx->setCursor(12, 100);
    s_gfx->println(msg);
  }
  writeBacklight(100);
}

bool lvglBegin() {
  lv_init();
  lv_log_register_print_cb(lvLogCb);
  const size_t px = (size_t)LCD_WIDTH * kBufLines;
  auto *b1 = static_cast<lv_color_t *>(heap_caps_malloc(px * sizeof(lv_color_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  auto *b2 = static_cast<lv_color_t *>(heap_caps_malloc(px * sizeof(lv_color_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!b1 || !b2) {
    log_e("display: draw buffer allocation failed");
    return false;
  }
  lv_disp_draw_buf_init(&s_drawBuf, b1, b2, px);
#ifdef DEVTOOLS
  s_mirror = static_cast<uint16_t *>(
      heap_caps_calloc((size_t)LCD_WIDTH * LCD_HEIGHT, sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
#endif
  lv_disp_drv_init(&s_dispDrv);
  s_dispDrv.hor_res = LCD_WIDTH;
  s_dispDrv.ver_res = LCD_HEIGHT;
  s_dispDrv.flush_cb = flushCb;
#if BOARD_LCD_DRIVER == LCD_DRV_ST77922 || BOARD_LCD_DRIVER == LCD_DRV_AXS15231B
  s_dispDrv.rounder_cb = rounderCb;
#endif
  s_dispDrv.draw_buf = &s_drawBuf;
  s_dispDrv.full_refresh = 0;
  lv_disp_drv_register(&s_dispDrv);

  lv_indev_drv_init(&s_indevDrv);
  s_indevDrv.type = LV_INDEV_TYPE_POINTER;
  s_indevDrv.read_cb = readCb;
  s_indev = lv_indev_drv_register(&s_indevDrv);
  return true;
}

lv_indev_t *touchIndev() { return s_indev; }

void backlightBegin() {
  static bool attached = false;
  if (!attached) {
    ledcAttach(LCD_BL, LCD_BL_FREQ_HZ, LCD_BL_RES_BITS);
    attached = true;
  }
  writeBacklight(0);
}

void setBacklight(uint8_t pct) {
  s_blFading = false;
  writeBacklight(pct > 100 ? 100 : pct);
}

void fadeBacklight(uint8_t pct, uint32_t ms) {
  s_blFrom = s_bl;
  s_blTo = pct > 100 ? 100 : pct;
  s_blStart = millis();
  s_blDur = ms ? ms : 1;
  s_blFading = true;
}

uint8_t backlight() { return s_bl; }

void tick(uint32_t now) {
#ifdef DEVTOOLS
  serviceSerial();
#endif
  if (s_blFading) {
    uint32_t el = now - s_blStart;
    if (el >= s_blDur) {
      s_blFading = false;
      writeBacklight(s_blTo);
    } else {
      int v = s_blFrom + (int)((int32_t)(s_blTo - s_blFrom) * (int32_t)el / (int32_t)s_blDur);
      if (v != s_bl) writeBacklight((uint8_t)v);
    }
  }
  if (now - s_fpsWindowStart >= 1000) {
    uint32_t f = s_frames;
    s_fps = (f - s_fpsFramesAtStart) * 1000u / (now - s_fpsWindowStart);
    s_fpsFramesAtStart = f;
    s_fpsWindowStart = now;
  }
}

bool firstFrameFlushed() { return s_firstFrame; }

void setInvert(bool on) {
#if BOARD_LCD_DRIVER == LCD_DRV_ST77922
  if (s_gfx) s_gfx->setInversionOn(on);
#else
  s_invert = on;
  if (s_gfx) s_gfx->invertDisplay(on);
#endif
}
bool invert() {
#if BOARD_LCD_DRIVER == LCD_DRV_ST77922
  return s_gfx ? s_gfx->inversionOn() : (LCD_INVERT != 0);
#else
  return s_invert;
#endif
}
void setBGR(bool on) {
#if BOARD_LCD_DRIVER == LCD_DRV_ST77922
  if (s_gfx) s_gfx->setBGR(on);
#else
  s_bgr = on;
#endif
}
bool bgr() {
#if BOARD_LCD_DRIVER == LCD_DRV_ST77922
  return s_gfx ? s_gfx->bgr() : LCD_BGR;
#else
  return s_bgr;
#endif
}
void setByteSwap(bool on) { s_swap = on; }
bool byteSwap() { return s_swap; }
uint8_t initVariant() { return s_variant; }
const char *initVariantName(uint8_t v) {
#if BOARD_LCD_DRIVER == LCD_DRV_ST77922
  return Arduino_ST77922::variantName(v);
#elif BOARD_LCD_DRIVER == LCD_DRV_AXS15231B
  return v == 1 ? "AXS15231B type 2" : "AXS15231B type 1";
#else
  (void)v;
  return BOARD_NAME " default";
#endif
}

uint32_t fps() { return s_fps; }
uint32_t lastFlushUs() { return s_lastFlushUs; }
uint32_t maxFlushUs() { return s_maxFlushUs; }
int64_t lastFrameDoneUs() { return s_frameDoneUs; }
uint32_t frameCount() { return s_frames; }

int64_t lastPressUs() { return s_pressUs; }
uint32_t lastTouchMs() { return s_touchMs; }
void noteActivity() { s_touchMs = millis(); }
bool touchPressed() { return s_wasPressed; }
void setScreenOff(bool off) { s_screenOff = off; }
bool screenOff() { return s_screenOff; }
bool consumeWakeRequest() {
  if (!s_wakeReq) return false;
  s_wakeReq = false;
  return true;
}

} // namespace Display
