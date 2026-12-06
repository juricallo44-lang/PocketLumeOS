#include "VectorIcons.h"

#include <esp_heap_caps.h>
#include <string.h>

namespace {
// ---------------------------------------------------------------- icon programs
// Opcodes (coordinates on a 48x48 grid):
//  L x1 y1 x2 y2          line
//  R x y w h r            stroked rounded rect
//  F x y w h r            filled rounded rect
//  C cx cy r              stroked circle
//  D cx cy r              filled circle
//  A cx cy r a0 a1        stroked arc (degrees, 0 = 3 o'clock, clockwise)
//  P n x1 y1 ...          open polyline
//  Q n x1 y1 ...          closed polyline
//  G n x1 y1 ...          filled polygon
//  W w                    stroke width (grid units, default 4)
//  K c                    1 = draw "ink", 0 = erase (cut-outs)
//  U dx dy s              cloud outline at offset (dx,dy), scale s/16
enum Op : int16_t { E = 0, L, R, F, C, D, A, P, Q, G, W, K, U };

#define ICON(name, ...) const int16_t name[] = {__VA_ARGS__, E}

// handset: a thick quarter-arc body with an ear pad (top left) and a mouth pad (bottom right)
ICON(iPhone, W, 8, A, 38, 10, 26, 90, 180, F, 5, 3, 16, 13, 5, F, 32, 27, 13, 16, 5);
// speech bubble: the tail hangs from the bottom edge, the dots sit on the bubble's centre line
ICON(iMessages, R, 6, 8, 36, 26, 9, G, 3, 13, 33, 13, 42, 23, 33, D, 15, 21, 2, D, 24, 21, 2, D, 33, 21, 2);
ICON(iSun, C, 24, 24, 8, L, 24, 5, 24, 10, L, 24, 38, 24, 43, L, 5, 24, 10, 24, L, 38, 24, 43, 24, L, 11, 11, 14, 14, L,
     34, 34, 37, 37, L, 37, 11, 34, 14, L, 14, 34, 11, 37);
ICON(iNews, R, 6, 9, 36, 30, 5, R, 13, 16, 9, 8, 1, L, 28, 16, 35, 16, L, 28, 24, 35, 24, L, 13, 32, 35, 32);
ICON(iClock, C, 24, 24, 17, L, 24, 24, 24, 13, L, 24, 24, 32, 29);
ICON(iCalc, R, 11, 5, 26, 38, 6, L, 17, 14, 31, 14, D, 18, 25, 2, D, 30, 25, 2, D, 18, 35, 2, D, 30, 35, 2);
ICON(iNotes, R, 10, 6, 28, 36, 5, L, 17, 16, 31, 16, L, 17, 23, 31, 23, L, 17, 30, 26, 30);
ICON(iFiles, Q, 6, 6, 13, 18, 13, 22, 17, 42, 17, 42, 38, 6, 38);
ICON(iCalendar, R, 7, 10, 34, 31, 6, L, 7, 19, 41, 19, L, 16, 6, 16, 13, L, 32, 6, 32, 13, D, 16, 27, 2, D, 24, 27, 2, D,
     32, 27, 2, D, 16, 34, 2, D, 24, 34, 2);
ICON(iContacts, C, 24, 17, 8, A, 24, 42, 15, 200, 340);
ICON(iMail, R, 6, 11, 36, 26, 5, P, 3, 8, 14, 24, 26, 40, 14);
ICON(iBrowser, C, 24, 24, 17, L, 7, 24, 41, 24, A, 36, 24, 18, 118, 242, A, 12, 24, 18, 298, 62);
ICON(iMaps, C, 24, 19, 11, P, 3, 15, 26, 24, 42, 33, 26, D, 24, 19, 4);
ICON(iTasks, C, 24, 24, 17, W, 5, P, 3, 16, 24, 22, 30, 33, 18);
ICON(iBell, P, 2, 13, 32, 13, 20, A, 24, 20, 11, 180, 360, L, 35, 20, 35, 32, L, 9, 33, 39, 33, D, 24, 39, 3);
ICON(iJournal, R, 10, 6, 28, 36, 4, L, 16, 6, 16, 42, Q, 5, 25, 6, 25, 19, 29, 16, 33, 19, 33, 6);
ICON(iCart, P, 6, 5, 9, 11, 9, 16, 30, 37, 30, 41, 16, 13, 16, D, 18, 37, 3, D, 33, 37, 3);
// habit streak grid: done days filled, open days outlined
ICON(iTarget, F, 6, 6, 10, 10, 3, F, 19, 6, 10, 10, 3, F, 32, 6, 10, 10, 3, F, 6, 19, 10, 10, 3, F, 19, 19, 10, 10, 3, W,
     3, R, 32, 19, 10, 10, 3, W, 4, F, 6, 32, 10, 10, 3, W, 3, R, 19, 32, 10, 10, 3, R, 32, 32, 10, 10, 3);
ICON(iWater, A, 24, 28, 12, 340, 200, L, 35, 24, 24, 6, L, 13, 24, 24, 6, W, 3, A, 24, 28, 6, 100, 170);
ICON(iBreathe, D, 24, 24, 5, W, 3, C, 24, 24, 11, W, 2, C, 24, 24, 17);
ICON(iWallet, R, 6, 12, 36, 27, 6, R, 26, 20, 16, 11, 4, D, 32, 25, 2, L, 10, 12, 32, 6);
ICON(iBooks, L, 24, 13, 24, 38, Q, 6, 24, 13, 14, 9, 5, 11, 5, 36, 14, 34, 24, 38, Q, 6, 24, 13, 34, 9, 43, 11, 43, 36, 34,
     34, 24, 38);
ICON(iCompass, C, 24, 24, 17, G, 3, 24, 11, 29, 24, 19, 24, Q, 3, 19, 24, 24, 37, 29, 24);
ICON(iBookmark, Q, 5, 14, 6, 34, 6, 34, 42, 24, 33, 14, 42);
ICON(iConvert, L, 9, 17, 38, 17, P, 3, 31, 10, 38, 17, 31, 24, L, 39, 31, 10, 31, P, 3, 17, 24, 10, 31, 17, 38);
ICON(iReceipt, Q, 10, 12, 6, 36, 6, 36, 42, 32, 39, 28, 42, 24, 39, 20, 42, 16, 39, 12, 42, 12, 6, L, 18, 15, 30, 15, L,
     18, 22, 30, 22, L, 18, 29, 26, 29);
ICON(iPercent, L, 35, 9, 13, 39, C, 15, 15, 5, C, 33, 33, 5);
ICON(iKey, C, 15, 24, 8, L, 23, 24, 41, 24, L, 35, 24, 35, 31, L, 41, 24, 41, 30);
ICON(iMorse, D, 9, 17, 3, L, 18, 17, 30, 17, D, 39, 17, 3, L, 9, 31, 21, 31, D, 30, 31, 3, D, 39, 31, 3);
ICON(iBinary, R, 8, 12, 11, 24, 5, L, 31, 12, 31, 36, L, 26, 17, 31, 12, L, 26, 36, 37, 36);
ICON(iColors, A, 24, 24, 17, 60, 360, A, 24, 24, 17, 0, 30, P, 3, 41, 24, 33, 28, 32, 37, D, 17, 16, 3, D, 27, 13, 3, D,
     34, 20, 3, D, 15, 27, 3);
ICON(iFlash, Q, 8, 15, 5, 33, 5, 33, 13, 28, 20, 28, 43, 20, 43, 20, 20, 15, 13, L, 15, 13, 33, 13, D, 24, 29, 3);
ICON(iDice, R, 7, 7, 34, 34, 8, D, 16, 16, 2, D, 24, 24, 2, D, 32, 32, 2, D, 32, 16, 2, D, 16, 32, 2);
ICON(iCoin, C, 24, 24, 17, W, 2, C, 24, 24, 12, W, 4, L, 24, 17, 24, 31);
ICON(iShuffle, P, 4, 7, 16, 15, 16, 30, 32, 40, 32, P, 4, 7, 32, 15, 32, 30, 16, 40, 16, P, 3, 35, 11, 40, 16, 35, 21, P,
     3, 35, 27, 40, 32, 35, 37);
ICON(iMultiply, R, 7, 7, 34, 34, 9, L, 17, 17, 31, 31, L, 31, 17, 17, 31);
ICON(iTrain, R, 12, 5, 24, 31, 8, L, 12, 19, 36, 19, D, 18, 28, 2, D, 30, 28, 2, L, 17, 37, 12, 43, L, 31, 37, 36, 43);
ICON(iBolt, Q, 6, 28, 4, 12, 27, 23, 27, 20, 44, 36, 20, 25, 20);
ICON(i2048, R, 7, 7, 34, 34, 7, L, 24, 7, 24, 41, L, 7, 24, 41, 24);
ICON(iMusic, L, 19, 12, 19, 34, L, 19, 12, 37, 7, L, 37, 7, 37, 30, C, 14, 34, 4, C, 32, 30, 4);
ICON(iPhotos, R, 6, 9, 36, 30, 6, P, 5, 9, 35, 20, 24, 28, 32, 32, 28, 39, 35, D, 31, 18, 3);
ICON(iCamera, R, 5, 14, 38, 26, 7, P, 4, 15, 14, 19, 8, 29, 8, 33, 14, C, 24, 27, 7);
ICON(iGear, C, 24, 24, 6, C, 24, 24, 13, W, 5, L, 24, 5, 24, 11, L, 24, 37, 24, 43, L, 5, 24, 11, 24, L, 37, 24, 43, 24, L,
     11, 11, 15, 15, L, 33, 33, 37, 37, L, 37, 11, 33, 15, L, 15, 33, 11, 37);
ICON(iInfo, C, 24, 24, 17, L, 24, 23, 24, 34, D, 24, 14, 3);
ICON(iLock, R, 11, 21, 26, 20, 5, A, 24, 21, 9, 180, 360, D, 24, 30, 3);
ICON(iMic, R, 18, 5, 12, 23, 6, A, 24, 21, 12, 0, 180, L, 24, 33, 24, 40, L, 17, 40, 31, 40);
ICON(iStar, Q, 10, 24, 5, 29, 17, 42, 18, 32, 27, 35, 41, 24, 34, 13, 41, 16, 27, 6, 18, 19, 17);
ICON(iPin, C, 24, 19, 11, P, 3, 15, 26, 24, 42, 33, 26);
ICON(iSearch, C, 21, 21, 12, W, 5, L, 30, 30, 40, 40);
ICON(iPerson, C, 24, 16, 8, A, 24, 42, 16, 200, 340);
ICON(iSpeaker, Q, 6, 7, 18, 15, 18, 25, 9, 25, 39, 15, 30, 7, 30, A, 27, 24, 8, 300, 60, A, 27, 24, 15, 300, 60);
ICON(iWifi, A, 24, 38, 30, 225, 315, A, 24, 38, 20, 225, 315, A, 24, 38, 10, 225, 315, D, 24, 38, 3);
ICON(iMoon, D, 24, 24, 16, K, 0, D, 32, 18, 13, K, 1);
// weather (cloud via U: offset dx dy, scale/16)
ICON(wClearDay, C, 24, 24, 8, L, 24, 5, 24, 10, L, 24, 38, 24, 43, L, 5, 24, 10, 24, L, 38, 24, 43, 24, L, 11, 11, 14, 14,
     L, 34, 34, 37, 37, L, 37, 11, 34, 14, L, 14, 34, 11, 37);
ICON(wClearNight, D, 24, 24, 16, K, 0, D, 32, 18, 13, K, 1);
ICON(wPartlyDay, W, 3, C, 17, 16, 7, L, 17, 4, 17, 6, L, 5, 16, 7, 16, L, 8, 7, 10, 9, L, 26, 7, 24, 9, W, 4, U, 4, 6, 14);
ICON(wPartlyNight, D, 17, 16, 10, K, 0, D, 22, 12, 8, K, 1, U, 4, 6, 14);
ICON(wCloudy, U, 0, 0, 16);
ICON(wFog, U, 0, -6, 14, L, 8, 36, 40, 36, L, 12, 42, 36, 42);
ICON(wDrizzle, U, 0, -6, 15, D, 16, 38, 2, D, 24, 42, 2, D, 32, 38, 2);
ICON(wRain, U, 0, -6, 15, L, 16, 35, 13, 43, L, 24, 35, 21, 43, L, 32, 35, 29, 43);
ICON(wSnow, U, 0, -6, 15, W, 3, L, 16, 34, 16, 42, L, 12, 38, 20, 38, L, 32, 34, 32, 42, L, 28, 38, 36, 38, D, 24, 41, 2);
ICON(wShowers, W, 3, C, 15, 14, 6, L, 15, 4, 15, 6, L, 5, 14, 7, 14, L, 8, 7, 10, 9, W, 4, U, 4, -2, 13, L, 22, 37, 19, 44,
     L, 31, 37, 28, 44);
ICON(wThunder, U, 0, -6, 15, G, 6, 26, 30, 18, 40, 23, 40, 20, 47, 30, 36, 25, 36);
// music player (shuffle, folder and info reuse iShuffle, iFiles and iInfo)
ICON(mRepeat, P, 3, 10, 26, 10, 14, 36, 14, P, 3, 31, 9, 36, 14, 31, 19, P, 3, 38, 22, 38, 34, 12, 34, P, 3, 17, 29, 12,
     34, 17, 39);
ICON(mRepeatOne, P, 3, 10, 26, 10, 14, 36, 14, P, 3, 31, 9, 36, 14, 31, 19, P, 3, 38, 22, 38, 34, 12, 34, P, 3, 17, 29,
     12, 34, 17, 39, W, 3, L, 24, 19, 24, 29, L, 21, 21, 24, 19);
ICON(mHeart, A, 17, 17, 9, 140, 340, A, 31, 17, 9, 200, 40, L, 10, 23, 24, 39, L, 38, 23, 24, 39);
ICON(mHeartFilled, D, 17, 17, 9, D, 31, 17, 9, G, 3, 9, 21, 39, 21, 24, 39);
ICON(mMore, D, 24, 11, 3, D, 24, 24, 3, D, 24, 37, 3);
ICON(mQueue, L, 7, 13, 31, 13, L, 7, 24, 31, 24, L, 7, 35, 22, 35, G, 3, 29, 29, 29, 41, 40, 35);
ICON(mSliders, L, 7, 13, 41, 13, L, 7, 24, 41, 24, L, 7, 35, 41, 35, D, 16, 13, 4, D, 31, 24, 4, D, 21, 35, 4);
ICON(mDisc, C, 24, 24, 17, C, 24, 24, 5, W, 3, A, 24, 24, 11, 200, 260);
ICON(mPlaylist, L, 6, 12, 30, 12, L, 6, 21, 30, 21, L, 6, 30, 20, 30, L, 37, 15, 37, 36, L, 37, 15, 43, 18, C, 33, 36, 4);
ICON(mRadio, R, 6, 18, 36, 22, 5, C, 17, 29, 5, L, 28, 25, 36, 25, L, 28, 32, 36, 32, L, 12, 18, 34, 8);
ICON(mLyrics, D, 16, 19, 6, G, 3, 10, 21, 22, 21, 12, 34, D, 32, 19, 6, G, 3, 26, 21, 38, 21, 28, 34);
ICON(mViz, W, 5, L, 10, 30, 10, 40, L, 19, 16, 19, 40, L, 28, 24, 28, 40, L, 37, 8, 37, 40);
ICON(mTimer, C, 24, 27, 15, L, 24, 27, 24, 18, L, 19, 6, 29, 6, L, 24, 6, 24, 12);
ICON(mBack, P, 3, 30, 8, 14, 24, 30, 40);
ICON(mGrid, R, 7, 7, 14, 14, 3, R, 27, 7, 14, 14, 3, R, 7, 27, 14, 14, 3, R, 27, 27, 14, 14, 3);
ICON(mList, D, 9, 13, 2, L, 16, 13, 40, 13, D, 9, 24, 2, L, 16, 24, 40, 24, D, 9, 35, 2, L, 16, 35, 40, 35);
ICON(mSort, L, 14, 8, 14, 40, P, 3, 8, 34, 14, 40, 20, 34, L, 32, 8, 32, 40, P, 3, 26, 14, 32, 8, 38, 14);
ICON(mPlus, L, 24, 9, 24, 39, L, 9, 24, 39, 24);
ICON(mTag, Q, 5, 6, 6, 24, 6, 42, 24, 24, 42, 6, 24, C, 15, 15, 3);
ICON(mPrev, G, 3, 35, 10, 35, 38, 16, 24, W, 5, L, 12, 10, 12, 38);
ICON(mNext, G, 3, 13, 10, 13, 38, 32, 24, W, 5, L, 36, 10, 36, 38);
ICON(mPlay, G, 3, 15, 8, 15, 40, 39, 24);
ICON(mPause, F, 12, 9, 8, 30, 2, F, 28, 9, 8, 30, 2);

const int16_t *const kPrograms[(int)IconId::Count] = {
    iPhone, iMessages, iSun, iNews, iClock, iCalc, iNotes, iFiles, iCalendar, iContacts, iMail, iBrowser,
    iMaps, iTasks, iBell, iJournal, iCart, iTarget, iWater, iBreathe, iWallet, iBooks, iCompass, iBookmark,
    iConvert, iReceipt, iPercent, iKey, iMorse, iBinary, iColors, iFlash, iDice, iCoin, iShuffle, iMultiply,
    iTrain, iBolt, i2048, iMusic, iPhotos, iCamera, iGear, iInfo,
    iLock, iMic, iStar, iPin, iSearch, iPerson, iSpeaker, iWifi, wClearDay, iMoon,
    wClearDay, wClearNight, wPartlyDay, wPartlyNight, wCloudy, wFog, wDrizzle, wRain, wSnow, wShowers, wThunder,
    iShuffle, mRepeat, mRepeatOne, mHeart, mHeartFilled, mMore, mQueue, mSliders, mDisc, mPlaylist, mRadio, mLyrics,
    mViz, mTimer, iFiles, mBack, mGrid, mList, mSort, mPlus, iInfo, mTag, mPrev, mNext, mPlay, mPause,
};

// ---------------------------------------------------------------- renderer
struct CacheEntry {
  IconId id;
  uint8_t size;
  lv_img_dsc_t dsc;
};
constexpr int kCacheMax = 320; // a full cache returns no icon, so leave room for the music icons
CacheEntry *s_cache = nullptr;
int s_cacheCount = 0;
lv_obj_t *s_canvas = nullptr;
uint8_t *s_canvasBuf = nullptr;
constexpr int kMaxSize = 96;

struct Ctx {
  float s;       // grid -> pixels
  float stroke;  // grid units
  lv_color_t ink;
};

lv_coord_t px(const Ctx &c, int v) { return (lv_coord_t)(v * c.s + 0.5f); }
// W 4 (the default) is 2 px at 30 px and 3 px at 48 px; finer W values may
// go down to 1 px, the default never does
lv_coord_t sw(const Ctx &c) {
  lv_coord_t w = (lv_coord_t)(c.stroke * c.s * 0.8f + 0.5f);
  lv_coord_t lo = c.stroke >= 4 ? 2 : 1;
  return w < lo ? lo : w;
}

void strokeRect(const Ctx &c, int x, int y, int w, int h, int r) {
  lv_draw_rect_dsc_t d;
  lv_draw_rect_dsc_init(&d);
  d.bg_opa = LV_OPA_TRANSP;
  d.border_color = c.ink;
  d.border_width = sw(c);
  d.border_opa = LV_OPA_COVER;
  d.radius = r < 0 ? LV_RADIUS_CIRCLE : px(c, r);
  lv_coord_t half = d.border_width / 2;
  lv_canvas_draw_rect(s_canvas, px(c, x) - half, px(c, y) - half, px(c, w) + d.border_width, px(c, h) + d.border_width,
                      &d);
}

void fillRect(const Ctx &c, int x, int y, int w, int h, int r) {
  lv_draw_rect_dsc_t d;
  lv_draw_rect_dsc_init(&d);
  d.bg_color = c.ink;
  d.bg_opa = LV_OPA_COVER;
  d.radius = r < 0 ? LV_RADIUS_CIRCLE : px(c, r);
  lv_canvas_draw_rect(s_canvas, px(c, x), px(c, y), px(c, w), px(c, h), &d);
}

// a full ring is drawn as a bordered circle of odd size (2R+1) centred on the
// pixel, exactly like fillCircle, so dots inside rings sit dead centre (an LVGL
// arc is 2R wide and its centre falls half a pixel up-left)
void strokeCircle(const Ctx &c, int cx, int cy, int r) {
  lv_draw_rect_dsc_t d;
  lv_draw_rect_dsc_init(&d);
  d.bg_opa = LV_OPA_TRANSP;
  d.border_color = c.ink;
  d.border_width = sw(c);
  d.border_opa = LV_OPA_COVER;
  d.radius = LV_RADIUS_CIRCLE;
  lv_coord_t rr = px(c, r) + d.border_width / 2;
  lv_canvas_draw_rect(s_canvas, px(c, cx) - rr, px(c, cy) - rr, rr * 2 + 1, rr * 2 + 1, &d);
}

void fillCircle(const Ctx &c, int cx, int cy, int r) {
  lv_coord_t rr = px(c, r);
  lv_draw_rect_dsc_t d;
  lv_draw_rect_dsc_init(&d);
  d.bg_color = c.ink;
  d.bg_opa = LV_OPA_COVER;
  d.radius = LV_RADIUS_CIRCLE;
  lv_canvas_draw_rect(s_canvas, px(c, cx) - rr, px(c, cy) - rr, rr * 2 + 1, rr * 2 + 1, &d);
}

void arc(const Ctx &c, int cx, int cy, int r, int a0, int a1) {
  lv_draw_arc_dsc_t d;
  lv_draw_arc_dsc_init(&d);
  d.color = c.ink;
  d.width = sw(c);
  d.rounded = 1;
  lv_canvas_draw_arc(s_canvas, px(c, cx), px(c, cy), px(c, r) + d.width / 2, (uint16_t)((a0 % 360 + 360) % 360),
                     (uint16_t)((a1 % 360 + 360) % 360), &d);
}

void polyline(const Ctx &c, const int16_t *pts, int n, bool closed) {
  lv_point_t p[24];
  int m = n > 23 ? 23 : n;
  for (int i = 0; i < m; ++i) {
    p[i].x = px(c, pts[i * 2]);
    p[i].y = px(c, pts[i * 2 + 1]);
  }
  if (closed) p[m++] = p[0];
  lv_draw_line_dsc_t d;
  lv_draw_line_dsc_init(&d);
  d.color = c.ink;
  d.width = sw(c);
  d.round_start = 1;
  d.round_end = 1;
  lv_canvas_draw_line(s_canvas, p, (uint32_t)m, &d);
}

void polygon(const Ctx &c, const int16_t *pts, int n) {
  lv_point_t p[24];
  int m = n > 24 ? 24 : n;
  for (int i = 0; i < m; ++i) {
    p[i].x = px(c, pts[i * 2]);
    p[i].y = px(c, pts[i * 2 + 1]);
  }
  lv_draw_rect_dsc_t d;
  lv_draw_rect_dsc_init(&d);
  d.bg_color = c.ink;
  d.bg_opa = LV_OPA_COVER;
  lv_canvas_draw_polygon(s_canvas, p, (uint32_t)m, &d);
}

// cloud outline: filled union in ink, then the same shape shrunk by the stroke in "erase"
void cloud(Ctx &c, int dx, int dy, int sc) {
  auto shape = [&](int shrink) {
    auto S = [&](int v) { return v * sc / 16; };
    fillCircle(c, dx + S(16), dy + S(28), S(8) - shrink);
    fillCircle(c, dx + S(25), dy + S(21), S(10) - shrink);
    fillCircle(c, dx + S(34), dy + S(28), S(8) - shrink);
    fillRect(c, dx + S(16), dy + S(28) - 0 + shrink, S(18), S(8) - 2 * shrink, 0);
  };
  lv_color_t ink = c.ink;
  shape(0);
  c.ink = lv_color_black();
  shape((int)(c.stroke * 0.8f + 0.5f));
  c.ink = ink;
}

void run(const int16_t *prog, int size) {
  Ctx c;
  c.s = size / 48.0f;
  c.stroke = size <= 20 ? 4.5f : 4.0f;
  c.ink = lv_color_white();
  for (const int16_t *p = prog; *p != E;) {
    switch (*p++) {
    case L: {
      int16_t pts[4] = {p[0], p[1], p[2], p[3]};
      polyline(c, pts, 2, false);
      p += 4;
      break;
    }
    case R: strokeRect(c, p[0], p[1], p[2], p[3], p[4]); p += 5; break;
    case F: fillRect(c, p[0], p[1], p[2], p[3], p[4]); p += 5; break;
    case C: strokeCircle(c, p[0], p[1], p[2]); p += 3; break;
    case D: fillCircle(c, p[0], p[1], p[2]); p += 3; break;
    case A: arc(c, p[0], p[1], p[2], p[3], p[4]); p += 5; break;
    case P:
    case Q: {
      bool closed = p[-1] == Q;
      int n = *p++;
      polyline(c, p, n, closed);
      p += n * 2;
      break;
    }
    case G: {
      int n = *p++;
      polygon(c, p, n);
      p += n * 2;
      break;
    }
    case W: c.stroke = *p++; break;
    case K: c.ink = *p++ ? lv_color_white() : lv_color_black(); break;
    case U: cloud(c, p[0], p[1], p[2]); p += 3; break;
    default: return; // malformed program: stop drawing
    }
  }
}

const lv_img_dsc_t *render(IconId id, int size) {
  if (size > kMaxSize) size = kMaxSize;
  if (!s_canvas || !s_canvasBuf || !s_cache || s_cacheCount >= kCacheMax) return nullptr;
  lv_canvas_set_buffer(s_canvas, s_canvasBuf, size, size, LV_IMG_CF_TRUE_COLOR_ALPHA);
  lv_canvas_fill_bg(s_canvas, lv_color_black(), LV_OPA_TRANSP);
  run(kPrograms[(int)id], size);
  uint8_t *mask = static_cast<uint8_t *>(heap_caps_malloc((size_t)size * size, MALLOC_CAP_SPIRAM));
  if (!mask) return nullptr;
  int x0 = size, y0 = size, x1 = -1, y1 = -1;
  for (int i = 0; i < size * size; ++i) {
    const uint8_t *px3 = s_canvasBuf + i * LV_IMG_PX_SIZE_ALPHA_BYTE;
    lv_color_t col;
    memcpy(&col, px3, sizeof(lv_color_t));
    uint8_t a = px3[LV_IMG_PX_SIZE_ALPHA_BYTE - 1];
    mask[i] = (uint8_t)((uint32_t)a * lv_color_brightness(col) / 255);
    if (mask[i] > 40) {
      int x = i % size, y = i / size;
      if (x < x0) x0 = x;
      if (x > x1) x1 = x;
      if (y < y0) y0 = y;
      if (y > y1) y1 = y;
    }
  }
  // centre the drawn ink in the square so every icon sits in the middle of
  // its tile whatever its grid coordinates
  if (x1 >= 0) {
    int dx = ((size - 1) - (x0 + x1)) / 2;
    int dy = ((size - 1) - (y0 + y1)) / 2;
    if (dx || dy) {
      // the canvas buffer is free again: use it as scratch for the shift
      uint8_t *tmp = s_canvasBuf;
      memcpy(tmp, mask, (size_t)size * size);
      memset(mask, 0, (size_t)size * size);
      for (int y = 0; y < size; ++y) {
        int sy = y - dy;
        if (sy < 0 || sy >= size) continue;
        for (int x = 0; x < size; ++x) {
          int sx = x - dx;
          if (sx >= 0 && sx < size) mask[y * size + x] = tmp[sy * size + sx];
        }
      }
    }
  }
  CacheEntry &e = s_cache[s_cacheCount++];
  e.id = id;
  e.size = (uint8_t)size;
  memset(&e.dsc, 0, sizeof(e.dsc));
  e.dsc.header.always_zero = 0;
  e.dsc.header.w = (uint32_t)size;
  e.dsc.header.h = (uint32_t)size;
  e.dsc.header.cf = LV_IMG_CF_ALPHA_8BIT;
  e.dsc.data_size = (uint32_t)size * size;
  e.dsc.data = mask;
  return &e.dsc;
}
} // namespace

namespace VectorIcons {

void begin() {
  if (s_canvas) return;
  s_cache = static_cast<CacheEntry *>(heap_caps_calloc(kCacheMax, sizeof(CacheEntry), MALLOC_CAP_SPIRAM));
  s_canvasBuf = static_cast<uint8_t *>(
      heap_caps_malloc(LV_CANVAS_BUF_SIZE_TRUE_COLOR_ALPHA(kMaxSize, kMaxSize), MALLOC_CAP_SPIRAM));
  s_canvas = lv_canvas_create(lv_layer_sys());
  lv_obj_add_flag(s_canvas, LV_OBJ_FLAG_HIDDEN);
}

const lv_img_dsc_t *get(IconId id, int size) {
  if ((int)id >= (int)IconId::Count) id = IconId::About;
  for (int i = 0; i < s_cacheCount; ++i)
    if (s_cache[i].id == id && s_cache[i].size == size) return &s_cache[i].dsc;
  return render(id, size);
}

lv_obj_t *create(lv_obj_t *parent, IconId id, int size, lv_style_t *colorStyle) {
  lv_obj_t *img = lv_img_create(parent);
  const lv_img_dsc_t *d = get(id, size);
  if (d) lv_img_set_src(img, d);
  lv_obj_set_size(img, size, size);
  if (colorStyle) lv_obj_add_style(img, colorStyle, 0);
  lv_obj_clear_flag(img, LV_OBJ_FLAG_CLICKABLE);
  return img;
}

void setIcon(lv_obj_t *img, IconId id, int size) {
  const lv_img_dsc_t *d = get(id, size);
  if (d) lv_img_set_src(img, d);
}

IconId weather(uint8_t g, bool day) {
  switch (g) {
  case 0: return day ? IconId::WxClearDay : IconId::WxClearNight;
  case 1: return day ? IconId::WxPartlyDay : IconId::WxPartlyNight;
  case 2: return IconId::WxCloudy;
  case 3: return IconId::WxFog;
  case 4: return IconId::WxDrizzle;
  case 5: return IconId::WxRain;
  case 6: return IconId::WxSnow;
  case 7: return IconId::WxShowers;
  default: return IconId::WxThunder;
  }
}

} // namespace VectorIcons
