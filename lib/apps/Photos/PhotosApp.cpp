#include "PhotosApp.h"

#include <esp_heap_caps.h>
#include <math.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "AppKit.h"
#include "AppManager.h"
#include "Settings.h"
#include "Storage.h"
#include "TimeService.h"
#include "Toast.h"
#include "os_logic/pjpeg.h"

extern "C" {
#include "src/extra/libs/sjpg/tjpgd.h"
}

namespace {
constexpr int kMaxPics = 60;
constexpr int kThumb = 96;
constexpr int kCanvas = 296;
constexpr int kModes = 8;
constexpr int kSeeds = 24;
constexpr size_t kMaxJpegFileBytes = 4u * 1024u * 1024u;
constexpr size_t kJpegPoolBytes = 6144;
constexpr size_t kProgressiveMem = 3u * 1024u * 1024u;
const char *const kDirs[2] = {FS_ROOT "/photos", SD_ROOT "/photos"};
const char *const kTabNames[2] = {"Gallery", "Generate"};
const char *const kModeOpts = "Plasma\nMandelbrot\nVoronoi\nFlow field\nColour bars\nGradients\nGrid\nPixel check";

bool isImage(const char *name) {
  static const char *const ext[] = {"jpg", "jpeg", "sjpg", "png", "bmp"};
  for (const char *e : ext)
    if (Storage::hasExt(name, e)) return true;
  return false;
}

void *psAlloc(size_t n) { return heap_caps_malloc(n ? n : 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
void psFree(void *p) { heap_caps_free(p); }

// Resample an RGB888 buffer (sw x sh) into dst (crop square or fit inside maxW x maxH).
void resampleRgb888(const uint8_t *rgb, int sw, int sh, int maxW, int maxH, bool crop, lv_color_t *dst, int &outW,
                    int &outH) {
  float x0 = 0, y0 = 0, stepX, stepY;
  if (crop) {
    int side = sw < sh ? sw : sh;
    x0 = (float)(sw - side) / 2.0f;
    y0 = (float)(sh - side) / 2.0f;
    outW = maxW;
    outH = maxH;
    stepX = (float)side / (float)maxW;
    stepY = (float)side / (float)maxH;
  } else {
    float s = fmaxf((float)sw / (float)maxW, (float)sh / (float)maxH);
    if (s < 1.0f) s = 1.0f;
    outW = (int)((float)sw / s);
    outH = (int)((float)sh / s);
    if (outW < 1) outW = 1;
    if (outH < 1) outH = 1;
    stepX = stepY = s;
  }
  for (int oy = 0; oy < outH; ++oy) {
    int sy = (int)(y0 + (float)oy * stepY);
    if (sy >= sh) sy = sh - 1;
    const uint8_t *row = rgb + (size_t)sy * (size_t)sw * 3u;
    for (int ox = 0; ox < outW; ++ox) {
      int sx = (int)(x0 + (float)ox * stepX);
      if (sx >= sw) sx = sw - 1;
      const uint8_t *p = row + (size_t)sx * 3u;
      dst[(size_t)oy * (size_t)outW + (size_t)ox] = lv_color_make(p[0], p[1], p[2]);
    }
  }
}

uint8_t chooseJpegScale(int w, int h, int maxW, int maxH, bool crop) {
  int needW = maxW, needH = maxH;
  if (crop) {
    int side = w < h ? w : h;
    needW = (int)((int64_t)w * maxW / (side > 0 ? side : 1));
    needH = (int)((int64_t)h * maxH / (side > 0 ? side : 1));
  }
  uint8_t scale = 0;
  while (scale < 3 && (w >> (scale + 1)) >= needW && (h >> (scale + 1)) >= needH) ++scale;
  // Also ensure scaled RGB888 buffer stays bounded (~3 MB max) for huge camera photos
  while (scale < 3 && (size_t)((w + (1 << scale) - 1) >> scale) * (size_t)((h + (1 << scale) - 1) >> scale) * 3u >
                          3u * 1024u * 1024u) {
    ++scale;
  }
  return scale;
}

struct PhotoJpegIo {
  const uint8_t *data;
  size_t len;
  size_t pos;
  uint8_t *rgb;
  int sw;
  int sh;
};

size_t photoJpegIn(JDEC *jd, uint8_t *buf, size_t n) {
  auto *io = static_cast<PhotoJpegIo *>(jd->device);
  size_t left = io->len - io->pos;
  if (n > left) n = left;
  if (buf) memcpy(buf, io->data + io->pos, n);
  io->pos += n;
  return n;
}

int photoJpegOut(JDEC *jd, void *bitmap, JRECT *r) {
  auto *io = static_cast<PhotoJpegIo *>(jd->device);
  const uint8_t *s = static_cast<const uint8_t *>(bitmap);
  int bw = r->right - r->left + 1;
  int n = bw;
  if (r->left + n > io->sw) n = io->sw - r->left;
  for (int y = r->top; y <= r->bottom && y < io->sh; ++y) {
    if (n > 0) memcpy(io->rgb + ((size_t)y * (size_t)io->sw + (size_t)r->left) * 3u, s, (size_t)n * 3u);
    s += (size_t)bw * 3u;
  }
  return 1;
}

// Direct PSRAM JPEG decoder supporting baseline (TJpgDec with 6 KB pool +
// 1/2..1/8 prescaling) and progressive JPEGs (oslogic::pjpegDecode).
bool resampleJpegDirect(const char *path, int maxW, int maxH, bool crop, lv_color_t *dst, int &outW, int &outH,
                        int &srcW, int &srcH) {
  size_t flen = 0;
  char *raw = Storage::readAll(path, &flen, kMaxJpegFileBytes);
  if (!raw || flen < 4) {
    if (raw) heap_caps_free(raw);
    return false;
  }
  const auto *bytes = reinterpret_cast<const uint8_t *>(raw);
  if (bytes[0] != 0xFF || bytes[1] != 0xD8) {
    heap_caps_free(raw);
    return false;
  }

  void *pool = psAlloc(kJpegPoolBytes);
  if (pool) {
    JDEC jd;
    PhotoJpegIo io{bytes, flen, 0, nullptr, 0, 0};
    JRESULT rc = jd_prepare(&jd, photoJpegIn, pool, kJpegPoolBytes, &io);
    if (rc == JDR_OK && jd.width > 0 && jd.height > 0) {
      srcW = jd.width;
      srcH = jd.height;
      uint8_t scale = chooseJpegScale(jd.width, jd.height, maxW, maxH, crop);
      io.sw = (jd.width + (1 << scale) - 1) >> scale;
      io.sh = (jd.height + (1 << scale) - 1) >> scale;
      io.rgb = static_cast<uint8_t *>(heap_caps_calloc(1, (size_t)io.sw * (size_t)io.sh * 3u, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
      bool ok = false;
      if (io.rgb) {
        rc = jd_decomp(&jd, photoJpegOut, scale);
        if (rc == JDR_OK) {
          resampleRgb888(io.rgb, io.sw, io.sh, maxW, maxH, crop, dst, outW, outH);
          ok = true;
        }
        heap_caps_free(io.rgb);
      }
      heap_caps_free(pool);
      heap_caps_free(raw);
      return ok;
    }
    heap_caps_free(pool);
  }

  // Fallback for progressive JPEGs (and any valid JPEG TJpgDec rejects with JDR_FMT3)
  oslogic::PjpegInfo info{};
  if (oslogic::pjpegInfo(bytes, flen, info) && info.width > 0 && info.height > 0) {
    srcW = info.width;
    srcH = info.height;
    oslogic::PjpegOptions opt{};
    opt.scale = chooseJpegScale(info.width, info.height, maxW, maxH, crop);
    opt.maxMemory = kProgressiveMem;
    opt.alloc = psAlloc;
    opt.release = psFree;
    oslogic::PjpegResult r = oslogic::pjpegDecode(bytes, flen, opt);
    heap_caps_free(raw);
    if (r.status == oslogic::PjpegStatus::Ok && r.rgb) {
      resampleRgb888(r.rgb, r.width, r.height, maxW, maxH, crop, dst, outW, outH);
      heap_caps_free(r.rgb);
      return true;
    }
    if (r.rgb) heap_caps_free(r.rgb);
    return false;
  }

  heap_caps_free(raw);
  return false;
}

// Decode `path` with direct JPEG/progressive-JPEG or LVGL's decoders and resample into dst.
// crop: centre square scaled to maxW x maxH. Otherwise fit inside, never upscaled.
bool resample(const char *path, int maxW, int maxH, bool crop, lv_color_t *dst, int &outW, int &outH, int &srcW,
              int &srcH) {
  if (Storage::hasExt(path, "jpg") || Storage::hasExt(path, "jpeg")) {
    if (resampleJpegDirect(path, maxW, maxH, crop, dst, outW, outH, srcW, srcH)) return true;
  }
  char src[176];
  snprintf(src, sizeof(src), "S:%s", path);
  lv_img_decoder_dsc_t d;
  if (lv_img_decoder_open(&d, src, lv_color_black(), 0) != LV_RES_OK) return false;
  int w = (int)d.header.w, h = (int)d.header.h;
  srcW = w;
  srcH = h;
  int px = 0;
  bool alpha = false;
  if (d.header.cf == LV_IMG_CF_TRUE_COLOR_ALPHA) {
    px = LV_IMG_PX_SIZE_ALPHA_BYTE;
    alpha = true;
  } else if (d.header.cf == LV_IMG_CF_TRUE_COLOR || d.header.cf == LV_IMG_CF_TRUE_COLOR_CHROMA_KEYED) {
    px = (int)sizeof(lv_color_t);
  }
  if (!px || w <= 0 || h <= 0) {
    lv_img_decoder_close(&d);
    return false;
  }
  float x0 = 0, y0 = 0, stepX, stepY;
  if (crop) {
    int side = w < h ? w : h;
    x0 = (float)(w - side) / 2;
    y0 = (float)(h - side) / 2;
    outW = maxW;
    outH = maxH;
    stepX = (float)side / (float)maxW;
    stepY = (float)side / (float)maxH;
  } else {
    float s = fmaxf((float)w / (float)maxW, (float)h / (float)maxH);
    if (s < 1) s = 1;
    outW = (int)((float)w / s);
    outH = (int)((float)h / s);
    if (outW < 1) outW = 1;
    if (outH < 1) outH = 1;
    stepX = stepY = s;
  }
  uint8_t *line = nullptr;
  if (!d.img_data) {
    line = static_cast<uint8_t *>(heap_caps_malloc((size_t)w * (size_t)px, MALLOC_CAP_SPIRAM));
    if (!line) {
      lv_img_decoder_close(&d);
      return false;
    }
  }
  int lastRow = -1;
  bool ok = true;
  for (int oy = 0; oy < outH && ok; ++oy) {
    int sy = (int)(y0 + (float)oy * stepY);
    if (sy >= h) sy = h - 1;
    const uint8_t *row;
    if (d.img_data) {
      row = d.img_data + (size_t)sy * (size_t)w * (size_t)px;
    } else {
      if (sy != lastRow) {
        ok = lv_img_decoder_read_line(&d, 0, (lv_coord_t)sy, (lv_coord_t)w, line) == LV_RES_OK;
        lastRow = sy;
      }
      row = line;
    }
    for (int ox = 0; ox < outW && ok; ++ox) {
      int sx = (int)(x0 + (float)ox * stepX);
      if (sx >= w) sx = w - 1;
      const uint8_t *p = row + (size_t)sx * (size_t)px;
      lv_color_t c;
      memcpy(&c, p, sizeof(lv_color_t));
      if (alpha) c = lv_color_mix(c, lv_color_black(), p[LV_IMG_PX_SIZE_ALPHA_BYTE - 1]);
      dst[(size_t)oy * (size_t)outW + (size_t)ox] = c;
    }
  }
  if (line) heap_caps_free(line);
  lv_img_decoder_close(&d);
  return ok;
}

struct Pic {
  char path[160];
  uint32_t size;
  bool sd;
  bool tried;
  lv_color_t *thumb;
  lv_img_dsc_t dsc;
  lv_obj_t *cell;
};

class PhotosApp : public AppBase {
public:
  ~PhotosApp() override { releaseAll(); }
  AppId id() const override { return AppId::Photos; }
  const char *title() const override { return "Photos"; }

  void onCreate(lv_obj_t *root, const Intent &in) override {
    root_ = root;
    pics_ = static_cast<Pic *>(heap_caps_calloc(kMaxPics, sizeof(Pic), MALLOC_CAP_SPIRAM));
    Ui::header(root, "Photos");
    body_ = Ui::body(root);
    lv_obj_clear_flag(body_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_bottom(body_, 4, 0);
    tab_ = Settings::getInt("photos", "tab", 0) == 1 ? 1 : 0;
    lv_obj_t *t = Ui::tabs(
        body_, kTabNames, 2, tab_,
        [](void *ud, int i) {
          auto *self = static_cast<PhotosApp *>(ud);
          if (i == self->tab_) return;
          self->tab_ = i;
          Settings::setInt("photos", "tab", i);
          self->showTab();
        },
        this);
    lv_obj_set_width(t, lv_pct(100));
    page_ = Ui::plain(body_);
    lv_obj_set_width(page_, lv_pct(100));
    lv_obj_set_flex_grow(page_, 1);
    lv_obj_set_flex_flow(page_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(page_, 6, 0);
    timer_ = lv_timer_create([](lv_timer_t *tm) { static_cast<PhotosApp *>(tm->user_data)->onTimer(); }, 30, this);
    showTab();
    if (intentIs(in, "open_path") && in.str[0]) openPath(in.str);
  }

  void onIntent(const Intent &in) override {
    if (intentIs(in, "open_path") && in.str[0]) openPath(in.str);
  }

  void onPause() override {
    if (timer_) lv_timer_pause(timer_);
  }
  void onResume() override {
    if (timer_) lv_timer_resume(timer_);
  }

  void onDestroy() override {
    if (timer_) lv_timer_del(timer_);
    timer_ = nullptr;
    lv_async_call_cancel(asyncGallery, this);
    releaseAll();
  }

  bool onBack() override {
    if (!viewer_) return false;
    closeViewer();
    return true;
  }

private:
  struct Ctx {
    PhotosApp *app;
    int idx;
  };

  lv_obj_t *root_ = nullptr;
  lv_obj_t *body_ = nullptr;
  lv_obj_t *page_ = nullptr;
  lv_timer_t *timer_ = nullptr;
  int tab_ = 0;

  // gallery
  Pic *pics_ = nullptr;
  int nPics_ = 0;
  lv_obj_t *grid_ = nullptr;
  Ctx ctx_[kMaxPics] = {};

  // viewer
  lv_obj_t *viewer_ = nullptr;
  lv_obj_t *viewImg_ = nullptr;
  lv_obj_t *info_ = nullptr;
  lv_color_t *viewBuf_ = nullptr;
  lv_img_dsc_t viewDsc_{};
  int viewIdx_ = -1;
  char viewPath_[160] = {0};

  // generator
  lv_obj_t *canvas_ = nullptr;
  lv_color_t *cbuf_ = nullptr;
  int mode_ = 0;
  int genRow_ = -1;   // next row (or particle batch) to render; -1 = idle
  uint32_t seed_ = 1;
  double mx_ = -0.6, my_ = 0.0, mscale_ = 3.0;
  int16_t sx_[kSeeds] = {}, sy_[kSeeds] = {};
  lv_color_t scol_[kSeeds] = {};

  static void asyncGallery(void *ud) {
    auto *self = static_cast<PhotosApp *>(ud);
    if (self->tab_ == 0 && !self->viewer_) self->showTab();
  }

  void releaseAll() {
    freeThumbs();
    if (pics_) heap_caps_free(pics_);
    pics_ = nullptr;
    if (viewBuf_) heap_caps_free(viewBuf_);
    viewBuf_ = nullptr;
    if (cbuf_) heap_caps_free(cbuf_);
    cbuf_ = nullptr;
  }

  void freeThumbs() {
    if (!pics_) return;
    lv_img_cache_invalidate_src(nullptr); // thumbnails are variable images: drop cached decoder entries
    for (int i = 0; i < kMaxPics; ++i) {
      if (pics_[i].thumb) heap_caps_free(pics_[i].thumb);
      pics_[i].thumb = nullptr;
      pics_[i].cell = nullptr;
      pics_[i].tried = false;
    }
  }

  void showTab() {
    genRow_ = -1;
    lv_obj_clean(page_);
    grid_ = canvas_ = nullptr;
    if (cbuf_) {
      heap_caps_free(cbuf_);
      cbuf_ = nullptr;
    }
    if (tab_ == 0) buildGallery();
    else buildGenerator();
  }

  // ------------------------------------------------------------ gallery
  void scan() {
    freeThumbs();
    nPics_ = 0;
    if (!pics_) return;
    DirEntry *e = static_cast<DirEntry *>(heap_caps_malloc(sizeof(DirEntry) * kMaxPics, MALLOC_CAP_SPIRAM));
    if (!e) return;
    for (int d = 0; d < 2; ++d) {
      if (d == 1 && !Storage::sdMounted()) continue;
      int n = Storage::listDir(kDirs[d], e, kMaxPics);
      for (int i = 0; i < n && nPics_ < kMaxPics; ++i) {
        if (e[i].isDir || !isImage(e[i].name)) continue;
        Pic &p = pics_[nPics_++];
        Storage::joinPath(p.path, sizeof(p.path), kDirs[d], e[i].name);
        p.size = e[i].size;
        p.sd = d == 1;
      }
    }
    heap_caps_free(e);
  }

  void buildGallery() {
    scan();
    grid_ = Ui::plain(page_);
    lv_obj_add_flag(grid_, LV_OBJ_FLAG_CLICKABLE); // drag-scrollable from its gaps too
    lv_obj_set_width(grid_, lv_pct(100));
    lv_obj_set_flex_grow(grid_, 1);
    lv_obj_add_flag(grid_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(grid_, LV_DIR_VER);
    lv_obj_set_flex_flow(grid_, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_gap(grid_, 4, 0);
    lv_obj_set_style_pad_bottom(grid_, 12, 0);
    if (nPics_ == 0) {
      lv_obj_set_flex_flow(grid_, LV_FLEX_FLOW_COLUMN);
      Ui::emptyState(grid_, IconId::Photos, "No pictures. Copy JPG, PNG or BMP files to /photos, or make one in Generate.");
      return;
    }
    for (int i = 0; i < nPics_; ++i) {
      lv_obj_t *cell = lv_img_create(grid_);
      lv_obj_add_style(cell, Theme::tile(), 0);
      lv_obj_set_size(cell, kThumb, kThumb);
      lv_obj_set_style_radius(cell, 6, 0);
      lv_obj_set_style_clip_corner(cell, true, 0);
      lv_obj_add_flag(cell, LV_OBJ_FLAG_CLICKABLE);
      pics_[i].cell = cell;
      ctx_[i] = Ctx{this, i};
      lv_obj_add_event_cb(
          cell,
          [](lv_event_t *e) {
            auto *c = static_cast<Ctx *>(lv_event_get_user_data(e));
            c->app->openViewer(c->idx);
          },
          LV_EVENT_CLICKED, &ctx_[i]);
    }
  }

  bool cellVisible(lv_obj_t *cell) const {
    lv_area_t a, g;
    lv_obj_get_coords(cell, &a);
    lv_obj_get_coords(grid_, &g);
    return a.y2 >= g.y1 && a.y1 <= g.y2;
  }

  // decode one thumbnail per tick, visible cells first
  void loadNextThumb() {
    if (!grid_ || viewer_) return;
    int pick = -1;
    for (int i = 0; i < nPics_ && pick < 0; ++i)
      if (!pics_[i].tried && pics_[i].cell && cellVisible(pics_[i].cell)) pick = i;
    for (int i = 0; i < nPics_ && pick < 0; ++i)
      if (!pics_[i].tried && pics_[i].cell) pick = i;
    if (pick < 0) return;
    Pic &p = pics_[pick];
    p.tried = true;
    p.thumb = static_cast<lv_color_t *>(heap_caps_malloc(sizeof(lv_color_t) * kThumb * kThumb, MALLOC_CAP_SPIRAM));
    int ow, oh, sw, sh;
    if (!p.thumb || !resample(p.path, kThumb, kThumb, true, p.thumb, ow, oh, sw, sh)) {
      if (p.thumb) heap_caps_free(p.thumb);
      p.thumb = nullptr;
      lv_obj_t *l = lv_label_create(p.cell);
      lv_label_set_text(l, LV_SYMBOL_WARNING);
      lv_obj_center(l);
      return;
    }
    p.dsc = lv_img_dsc_t{};
    p.dsc.header.cf = LV_IMG_CF_TRUE_COLOR;
    p.dsc.header.w = kThumb;
    p.dsc.header.h = kThumb;
    p.dsc.data_size = sizeof(lv_color_t) * kThumb * kThumb;
    p.dsc.data = reinterpret_cast<const uint8_t *>(p.thumb);
    lv_img_set_src(p.cell, &p.dsc);
  }

  // ------------------------------------------------------------ viewer
  void openPath(const char *path) {
    if (tab_ != 0) {
      tab_ = 0;
      showTab();
    }
    for (int i = 0; i < nPics_; ++i)
      if (!strcmp(pics_[i].path, path)) {
        openViewer(i);
        return;
      }
    strlcpy(viewPath_, path, sizeof(viewPath_));
    openViewerPath(-1);
  }

  void openViewer(int idx) {
    if (idx < 0 || idx >= nPics_) return;
    strlcpy(viewPath_, pics_[idx].path, sizeof(viewPath_));
    openViewerPath(idx);
  }

  void openViewerPath(int idx) {
    viewIdx_ = idx;
    if (!viewer_) {
      viewer_ = Ui::plain(root_);
      lv_obj_set_size(viewer_, lv_obj_get_width(root_), lv_obj_get_height(root_));
      lv_obj_set_style_bg_color(viewer_, lv_color_black(), 0);
      lv_obj_set_style_bg_opa(viewer_, LV_OPA_COVER, 0);
      lv_obj_add_flag(viewer_, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_clear_flag(viewer_, LV_OBJ_FLAG_GESTURE_BUBBLE);
      KIT_EVENT(viewer_, PhotosApp, onViewerEvent, LV_EVENT_ALL);
      viewImg_ = lv_img_create(viewer_);
      lv_obj_center(viewImg_);
      lv_obj_clear_flag(viewImg_, LV_OBJ_FLAG_CLICKABLE);
    }
    if (info_) {
      lv_obj_del(info_);
      info_ = nullptr;
    }
    lv_coord_t vw = lv_obj_get_width(root_), vh = lv_obj_get_height(root_);
    if (!viewBuf_)
      viewBuf_ = static_cast<lv_color_t *>(heap_caps_malloc(sizeof(lv_color_t) * (size_t)vw * (size_t)vh, MALLOC_CAP_SPIRAM));
    int ow = 0, oh = 0, sw = 0, sh = 0;
    lv_img_set_src(viewImg_, LV_SYMBOL_IMAGE);
    if (!viewBuf_ || !resample(viewPath_, vw, vh, false, viewBuf_, ow, oh, sw, sh)) {
      lv_img_set_src(viewImg_, LV_SYMBOL_WARNING);
      Toast::show(ToastKind::Error, "This picture can't be decoded (format or size)");
      showInfo(0, 0);
      return;
    }
    viewDsc_ = lv_img_dsc_t{};
    viewDsc_.header.cf = LV_IMG_CF_TRUE_COLOR;
    viewDsc_.header.w = (uint32_t)ow;
    viewDsc_.header.h = (uint32_t)oh;
    viewDsc_.data_size = sizeof(lv_color_t) * (uint32_t)ow * (uint32_t)oh;
    viewDsc_.data = reinterpret_cast<const uint8_t *>(viewBuf_);
    lv_img_cache_invalidate_src(&viewDsc_);
    lv_img_set_src(viewImg_, &viewDsc_);
    lv_obj_center(viewImg_);
    lastW_ = sw;
    lastH_ = sh;
  }
  int lastW_ = 0, lastH_ = 0;

  void closeViewer() {
    if (viewer_) lv_obj_del(viewer_);
    viewer_ = viewImg_ = info_ = nullptr;
    if (viewBuf_) heap_caps_free(viewBuf_);
    viewBuf_ = nullptr;
    viewIdx_ = -1;
  }

  void onViewerEvent(lv_event_t *e) {
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_GESTURE) {
      lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_get_act());
      if ((dir != LV_DIR_LEFT && dir != LV_DIR_RIGHT) || viewIdx_ < 0 || nPics_ < 2) return;
      lv_indev_wait_release(lv_indev_get_act());
      int n = viewIdx_ + (dir == LV_DIR_LEFT ? 1 : -1);
      if (n < 0) n = nPics_ - 1;
      if (n >= nPics_) n = 0;
      openViewer(n);
    } else if (code == LV_EVENT_CLICKED) {
      if (info_) {
        lv_obj_del(info_);
        info_ = nullptr;
      } else {
        showInfo(lastW_, lastH_);
      }
    }
  }

  void showInfo(int w, int h) {
    if (info_) lv_obj_del(info_);
    info_ = Ui::card(viewer_);
    lv_obj_set_width(info_, lv_pct(92));
    lv_obj_align(info_, LV_ALIGN_BOTTOM_MID, 0, -8);
    lv_obj_set_flex_flow(info_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(info_, 4, 0);
    lv_obj_set_style_bg_opa(info_, LV_OPA_80, 0);
    Ui::label(info_, Storage::baseName(viewPath_), Theme::text());
    char t[120];
    int64_t sz = Storage::fileSize(viewPath_);
    if (w > 0) snprintf(t, sizeof(t), "%d x %d px  \xE2\x80\xA2  %lu KB  \xE2\x80\xA2  %s", w, h, (unsigned long)((sz + 1023) / 1024),
                        !strncmp(viewPath_, SD_ROOT, strlen(SD_ROOT)) ? "SD card" : "Internal");
    else snprintf(t, sizeof(t), "%lu KB", (unsigned long)((sz + 1023) / 1024));
    Ui::label(info_, t, Theme::small());
    if (viewIdx_ >= 0) {
      char pos[64];
      snprintf(pos, sizeof(pos), "%d of %d  \xE2\x80\xA2  swipe for more", viewIdx_ + 1, nPics_);
      Ui::label(info_, pos, Theme::small());
    }
    lv_obj_t *r = Ui::row(info_, 8);
    Ui::button(r, "Close", false, [](void *ud) { static_cast<PhotosApp *>(ud)->closeViewer(); }, this);
    Ui::button(r, LV_SYMBOL_TRASH " Delete", false, [](void *ud) { static_cast<PhotosApp *>(ud)->deletePhoto(); }, this);
  }

  void deletePhoto() {
    Ui::confirm("Delete picture", "Delete this picture permanently?", "Delete",
                [](void *ud) {
                  auto *self = static_cast<PhotosApp *>(ud);
                  if (!Storage::remove(self->viewPath_)) {
                    Toast::show(ToastKind::Error, "Delete failed");
                    return;
                  }
                  self->closeViewer();
                  Toast::show(ToastKind::Success, "Deleted");
                  lv_async_call(asyncGallery, self);
                },
                this, true);
  }

  // ------------------------------------------------------------ generator
  void buildGenerator() {
    lv_obj_t *r = Ui::row(page_, 6);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    mode_ = Settings::getInt("photos", "gen", 0);
    if (mode_ < 0 || mode_ >= kModes) mode_ = 0;
    lv_obj_t *dd = Ui::dropdown(
        r, kModeOpts, mode_,
        [](void *ud, int i) {
          auto *self = static_cast<PhotosApp *>(ud);
          self->mode_ = i;
          Settings::setInt("photos", "gen", i);
          self->startRender(true);
        },
        this);
    lv_obj_set_flex_grow(dd, 1);
    Ui::iconButton(r, LV_SYMBOL_SHUFFLE, [](void *ud) { static_cast<PhotosApp *>(ud)->startRender(true); }, this, 40);
    Ui::iconButton(r, LV_SYMBOL_SAVE, [](void *ud) { static_cast<PhotosApp *>(ud)->saveCanvas(); }, this, 40);
    cbuf_ = static_cast<lv_color_t *>(heap_caps_malloc(LV_CANVAS_BUF_SIZE_TRUE_COLOR(kCanvas, kCanvas), MALLOC_CAP_SPIRAM));
    if (!cbuf_) {
      Ui::emptyState(page_, IconId::Photos, "Not enough memory for the canvas.");
      return;
    }
    canvas_ = lv_canvas_create(page_);
    lv_canvas_set_buffer(canvas_, cbuf_, kCanvas, kCanvas, LV_IMG_CF_TRUE_COLOR);
    lv_obj_set_style_align(canvas_, LV_ALIGN_CENTER, 0);
    lv_obj_add_flag(canvas_, LV_OBJ_FLAG_CLICKABLE);
    KIT_EVENT(canvas_, PhotosApp, onCanvasClick, LV_EVENT_CLICKED);
    hint_ = Ui::label(page_, "", Theme::small());
    startRender(true);
  }
  lv_obj_t *hint_ = nullptr;

  void startRender(bool reseed) {
    if (!cbuf_) return;
    if (reseed) {
      seed_ = (uint32_t)Kit::randRange(1, 0x7FFFFFFF);
      if (mode_ == 1) {
        mx_ = -0.6;
        my_ = 0.0;
        mscale_ = 3.0;
      }
      for (int i = 0; i < kSeeds; ++i) {
        sx_[i] = (int16_t)Kit::randBelow(kCanvas);
        sy_[i] = (int16_t)Kit::randBelow(kCanvas);
        scol_[i] = lv_color_hsv_to_rgb((uint16_t)Kit::randBelow(360), (uint8_t)(55 + Kit::randBelow(40)),
                                       (uint8_t)(60 + Kit::randBelow(40)));
      }
    }
    if (mode_ == 3) lv_canvas_fill_bg(canvas_, lv_color_hex(0x0B0B10), LV_OPA_COVER);
    genRow_ = 0;
    static const char *const hints[kModes] = {"Plasma - tap shuffle for new colours",
                                              "Mandelbrot - tap to zoom in, shuffle to reset",
                                              "Voronoi cells from random seeds",
                                              "Flow field particles",
                                              "Colour bars: check saturation and order (R/G/B)",
                                              "Gradients: look for banding or swapped channels",
                                              "Grid: lines must be straight and 1 px wide",
                                              "Pixel check: 1 px checkerboard must look even grey"};
    if (hint_) lv_label_set_text(hint_, hints[mode_]);
  }

  void onCanvasClick(lv_event_t *) {
    if (mode_ != 1 || !canvas_) return;
    lv_point_t p;
    lv_indev_get_point(lv_indev_get_act(), &p);
    lv_area_t a;
    lv_obj_get_coords(canvas_, &a);
    double fx = (double)(p.x - a.x1) / kCanvas - 0.5, fy = (double)(p.y - a.y1) / kCanvas - 0.5;
    mx_ += fx * mscale_;
    my_ += fy * mscale_;
    mscale_ /= 3.0;
    if (mscale_ < 1e-12) mscale_ = 1e-12;
    startRender(false);
  }

  void onTimer() {
    if (tab_ == 0) {
      loadNextThumb();
      return;
    }
    if (genRow_ < 0 || !cbuf_ || !canvas_) return;
    int rows = mode_ == 1 ? 6 : mode_ == 2 ? 12 : mode_ == 3 ? 1 : 24;
    for (int i = 0; i < rows && genRow_ >= 0; ++i) {
      if (mode_ == 3) {
        renderFlowBatch(genRow_);
        if (++genRow_ >= 20) genRow_ = -1;
      } else {
        renderRow(genRow_);
        if (++genRow_ >= kCanvas) genRow_ = -1;
      }
    }
    lv_obj_invalidate(canvas_);
  }

  void put(int x, int y, lv_color_t c) {
    if (x >= 0 && y >= 0 && x < kCanvas && y < kCanvas) cbuf_[y * kCanvas + x] = c;
  }

  void renderRow(int y) {
    float ph = (float)(seed_ % 1000) / 159.0f;
    for (int x = 0; x < kCanvas; ++x) {
      lv_color_t c;
      switch (mode_) {
      case 0: { // plasma
        float fx = (float)x, fy = (float)y;
        float v = sinf(fx * 0.031f + ph) + sinf(fy * 0.027f - ph) + sinf((fx + fy) * 0.019f + ph * 2) +
                  sinf(sqrtf((fx - 148) * (fx - 148) + (fy - 148) * (fy - 148)) * 0.045f);
        uint16_t hue = (uint16_t)(((v + 4.0f) * 45.0f + (float)(seed_ % 360)));
        c = lv_color_hsv_to_rgb((uint16_t)(hue % 360), 80, 95);
        break;
      }
      case 1: { // mandelbrot
        double cr = mx_ + ((double)x / kCanvas - 0.5) * mscale_, ci = my_ + ((double)y / kCanvas - 0.5) * mscale_;
        double zr = 0, zi = 0;
        int it = 0;
        const int maxIt = 96;
        while (it < maxIt && zr * zr + zi * zi < 4.0) {
          double t = zr * zr - zi * zi + cr;
          zi = 2 * zr * zi + ci;
          zr = t;
          ++it;
        }
        c = it == maxIt ? lv_color_black() : lv_color_hsv_to_rgb((uint16_t)((it * 7 + seed_ % 360) % 360), 85, (uint8_t)(40 + it * 60 / maxIt));
        break;
      }
      case 2: { // voronoi
        int best = 0;
        int32_t d1 = INT32_MAX, d2 = INT32_MAX;
        for (int i = 0; i < kSeeds; ++i) {
          int32_t dx = x - sx_[i], dy = y - sy_[i], d = dx * dx + dy * dy;
          if (d < d1) {
            d2 = d1;
            d1 = d;
            best = i;
          } else if (d < d2) {
            d2 = d;
          }
        }
        c = (sqrtf((float)d2) - sqrtf((float)d1) < 1.5f) ? lv_color_hex(0x101014) : scol_[best];
        if (d1 < 9) c = lv_color_white();
        break;
      }
      case 4: { // colour bars + grey steps
        static const uint32_t bars[8] = {0xFFFFFF, 0xFFFF00, 0x00FFFF, 0x00FF00, 0xFF00FF, 0xFF0000, 0x0000FF, 0x000000};
        if (y < kCanvas * 3 / 4) c = lv_color_hex(bars[x * 8 / kCanvas]);
        else {
          uint8_t g = (uint8_t)((x * 8 / kCanvas) * 255 / 7);
          c = lv_color_make(g, g, g);
        }
        break;
      }
      case 5: { // gradients: R, G, B, grey bands
        uint8_t v = (uint8_t)(x * 255 / (kCanvas - 1));
        int band = y * 4 / kCanvas;
        c = band == 0 ? lv_color_make(v, 0, 0) : band == 1 ? lv_color_make(0, v, 0) : band == 2 ? lv_color_make(0, 0, v) : lv_color_make(v, v, v);
        break;
      }
      case 6: { // grid with centre cross and circle
        bool line = x % 16 == 0 || y % 16 == 0 || x == kCanvas - 1 || y == kCanvas - 1;
        int dx = x - kCanvas / 2, dy = y - kCanvas / 2;
        int r2 = dx * dx + dy * dy;
        bool circle = r2 >= 120 * 120 - 120 && r2 <= 120 * 120 + 120;
        bool cross = dx == 0 || dy == 0;
        c = cross ? lv_color_hex(0xFF3030) : circle ? lv_color_hex(0x30FF30) : line ? lv_color_white() : lv_color_black();
        break;
      }
      default: { // pixel check
        bool border = x == 0 || y == 0 || x == kCanvas - 1 || y == kCanvas - 1;
        int q = (y < kCanvas / 2 ? 0 : 2) + (x < kCanvas / 2 ? 0 : 1);
        bool on = q == 0 ? ((x + y) & 1) : q == 1 ? (y & 1) : q == 2 ? (x & 1) : ((x / 2 + y / 2) & 1);
        c = border ? lv_color_hex(0xFF0000) : on ? lv_color_white() : lv_color_black();
        break;
      }
      }
      cbuf_[y * kCanvas + x] = c;
    }
  }

  // 40 particles per batch, 20 batches
  void renderFlowBatch(int batch) {
    float ph = (float)(seed_ % 997) / 97.0f;
    for (int p = 0; p < 40; ++p) {
      float x = (float)Kit::randBelow(kCanvas), y = (float)Kit::randBelow(kCanvas);
      uint16_t hue = (uint16_t)((seed_ % 360 + (uint32_t)batch * 9 + (uint32_t)p) % 360);
      lv_color_t c = lv_color_hsv_to_rgb(hue, 70, 95);
      for (int s = 0; s < 90; ++s) {
        float a = sinf(x * 0.012f + ph) * 2.2f + cosf(y * 0.014f - ph) * 2.2f;
        x += cosf(a) * 1.4f;
        y += sinf(a) * 1.4f;
        if (x < 0 || y < 0 || x >= kCanvas || y >= kCanvas) break;
        put((int)x, (int)y, c);
      }
    }
  }

  void saveCanvas() {
    if (!cbuf_) return;
    if (genRow_ >= 0) {
      Toast::show(ToastKind::Info, "Wait until the picture is finished");
      return;
    }
    char path[96];
    time_t now = TimeService::now();
    struct tm tm;
    localtime_r(&now, &tm);
    char stamp[24];
    strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &tm);
    snprintf(path, sizeof(path), "%s/gen_%s.bmp", Kit::photosDir(), stamp);
    if (Kit::saveBmp(path, cbuf_, kCanvas, kCanvas)) {
      char t[120];
      snprintf(t, sizeof(t), "Saved to %s", path);
      Toast::show(ToastKind::Success, t);
    } else {
      Toast::show(ToastKind::Error, "Could not save the picture");
    }
  }
};
} // namespace

AppBase *createPhotosApp() { return new (std::nothrow) PhotosApp(); }
