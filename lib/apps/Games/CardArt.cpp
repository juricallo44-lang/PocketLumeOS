#include "CardArt.h"

#include <esp_heap_caps.h>
#include <stdio.h>
#include <string.h>

#include "Theme.h"

namespace gamesui {
namespace CardArt {
namespace {

// 9x9 crisp suit icons: '.'=transparent, '@'=suit color
static const char *const kSuitSmall[4][9] = {
    // 0: Spade
    {
        "....@....",
        "...@@@...",
        "..@@@@@..",
        ".@@@@@@@.",
        "@@@@@@@@@",
        "@@@@.@@@@",
        ".@@.@.@@.",
        "....@....",
        "..@@@@@..",
    },
    // 1: Heart
    {
        ".@@...@@.",
        "@@@@.@@@@",
        "@@@@@@@@@",
        "@@@@@@@@@",
        ".@@@@@@@.",
        "..@@@@@..",
        "...@@@...",
        "....@....",
        ".........",
    },
    // 2: Diamond
    {
        "....@....",
        "...@@@...",
        "..@@@@@..",
        ".@@@@@@@.",
        "@@@@@@@@@",
        ".@@@@@@@.",
        "..@@@@@..",
        "...@@@...",
        "....@....",
    },
    // 3: Club
    {
        "...@@@...",
        "..@@@@@..",
        "...@@@...",
        ".@@.@.@@.",
        "@@@@@@@@@",
        ".@@.@.@@.",
        "....@....",
        "...@@@...",
        "..@@@@@..",
    },
};

// 18x18 large crisp suit icons for Aces & compact cards
static const char *const kSuitBig[4][18] = {
    // 0: Spade
    {
        "........@@........",
        ".......@@@@.......",
        "......@@@@@@......",
        ".....@@@@@@@@.....",
        "....@@@@@@@@@@....",
        "...@@@@@@@@@@@@...",
        "..@@@@@@@@@@@@@@..",
        ".@@@@@@@@@@@@@@@@.",
        ".@@@@@@@@@@@@@@@@.",
        ".@@@@@@@@@@@@@@@@.",
        ".@@@@@@@@@@@@@@@@.",
        "..@@@@@@..@@@@@@..",
        "...@@@@.@@.@@@@...",
        "........@@........",
        ".......@@@@.......",
        "......@@@@@@......",
        "....@@@@@@@@@@....",
        ".................. ",
    },
    // 1: Heart
    {
        ".................. ",
        "..@@@@......@@@@..",
        ".@@@@@@....@@@@@@.",
        "@@@@@@@@..@@@@@@@@",
        "@@@@@@@@@@@@@@@@@@",
        "@@@@@@@@@@@@@@@@@@",
        "@@@@@@@@@@@@@@@@@@",
        "@@@@@@@@@@@@@@@@@@",
        ".@@@@@@@@@@@@@@@@.",
        "..@@@@@@@@@@@@@@..",
        "...@@@@@@@@@@@@...",
        "....@@@@@@@@@@....",
        ".....@@@@@@@@.....",
        "......@@@@@@......",
        ".......@@@@.......",
        "........@@........",
        ".................. ",
        ".................. ",
    },
    // 2: Diamond
    {
        "........@@........",
        ".......@@@@.......",
        "......@@@@@@......",
        ".....@@@@@@@@.....",
        "....@@@@@@@@@@....",
        "...@@@@@@@@@@@@...",
        "..@@@@@@@@@@@@@@..",
        ".@@@@@@@@@@@@@@@@.",
        "@@@@@@@@@@@@@@@@@@",
        "@@@@@@@@@@@@@@@@@@",
        ".@@@@@@@@@@@@@@@@.",
        "..@@@@@@@@@@@@@@..",
        "...@@@@@@@@@@@@...",
        "....@@@@@@@@@@....",
        ".....@@@@@@@@.....",
        "......@@@@@@......",
        ".......@@@@.......",
        "........@@........",
    },
    // 3: Club
    {
        "......@@@@@@......",
        ".....@@@@@@@@.....",
        ".....@@@@@@@@.....",
        ".....@@@@@@@@.....",
        "......@@@@@@......",
        ".......@@@@.......",
        "..@@@@..@@..@@@@..",
        ".@@@@@@.@@.@@@@@@.",
        "@@@@@@@@@@@@@@@@@@",
        "@@@@@@@@@@@@@@@@@@",
        "@@@@@@@@@@@@@@@@@@",
        ".@@@@@@.@@.@@@@@@.",
        "..@@@@..@@..@@@@..",
        "........@@........",
        ".......@@@@.......",
        "......@@@@@@......",
        "....@@@@@@@@@@....",
        ".................. ",
    },
};

// 18x14 Royal Crown sprite: '.'=transp, '#'=outline, 'G'=gold, 'R'=ruby, 'B'=sapphire
static const char *const kCrownArt[14] = {
    "........##........",
    ".##....#GG#....##.",
    "#GG#...#GG#...#GG#",
    "#GG#..#GGGG#..#GG#",
    ".#GG##GGGGGG##GG#.",
    ".#GGGGGGGGGGGGGG#.",
    "..#GGRGGGGGGRGG#..",
    "..#GGGGGBBGGGGG#..",
    "..#GGGGGGGGGGGG#..",
    "..##############..",
    "..#GGGGGGGGGGGG#..",
    "..#GRGGGBBGGGRG#..",
    "..##############..",
    "..................",
};

// 20x18 Jester Hat sprite for Jokers:
// '.'=transp, '#'=outline, 'A'=primary (Red or DarkNavy), 'B'=secondary (Blue or Slate), 'Y'=gold/silver bells
static const char *const kJokerArt[18] = {
    "..##............##..",
    ".#YY#....##....#YY#.",
    "..##....#YY#....##..",
    "...##....##....##...",
    "..#AA#..#BB#..#AA#..",
    ".#AAAA##BBBB##AAAA#.",
    ".#AAAA#BBBBBB#AAAA#.",
    "..#AAA#BBBBBB#AAA#..",
    "...#AA#BBBBBB#AA#...",
    "....#A#BBBBBB#A#....",
    "....############....",
    "....#YYYYYYYYYY#....",
    "....############....",
    ".....#AAAAAAAA#.....",
    "....#AA#YYYY#AA#....",
    ".....##......##.....",
    "....................",
    "....................",
};

struct Sprite {
  uint8_t *buf = nullptr;
  lv_img_dsc_t dsc{};
};

bool s_inited = false;
Sprite s_small[4];
Sprite s_big[4];
Sprite s_crown;
Sprite s_jokerRed;
Sprite s_jokerBlack;

void buildArtSprite(Sprite &sp, int w, int h, const char *const *art, lv_color_t cAt, lv_color_t cHash, lv_color_t cG,
                    lv_color_t cR, lv_color_t cB) {
  size_t sz = (size_t)w * h * LV_IMG_PX_SIZE_ALPHA_BYTE;
  sp.buf = static_cast<uint8_t *>(heap_caps_calloc(1, sz, MALLOC_CAP_SPIRAM));
  memset(&sp.dsc, 0, sizeof(lv_img_dsc_t));
  if (!sp.buf) return;
  for (int y = 0; y < h; ++y) {
    const char *row = art[y];
    for (int x = 0; x < w; ++x) {
      char ch = row[x];
      lv_color_t col;
      bool draw = true;
      switch (ch) {
      case '@': col = cAt; break;
      case '#': col = cHash; break;
      case 'G':
      case 'Y': col = cG; break;
      case 'R':
      case 'A': col = cR; break;
      case 'B': col = cB; break;
      default: draw = false; break;
      }
      if (draw) {
        uint8_t *px = sp.buf + (y * w + x) * LV_IMG_PX_SIZE_ALPHA_BYTE;
        memcpy(px, &col, sizeof(lv_color_t));
        px[LV_IMG_PX_SIZE_ALPHA_BYTE - 1] = LV_OPA_COVER;
      }
    }
  }
  sp.dsc.header.w = (uint32_t)w;
  sp.dsc.header.h = (uint32_t)h;
  sp.dsc.header.cf = LV_IMG_CF_TRUE_COLOR_ALPHA;
  sp.dsc.data_size = (uint32_t)sz;
  sp.dsc.data = sp.buf;
}

void ensureInit() {
  if (s_inited) return;
  s_inited = true;
  lv_color_t blk = lv_color_hex(0x111827);
  lv_color_t red = lv_color_hex(0xDC2626);
  lv_color_t gold = lv_color_hex(0xFACC15);
  lv_color_t blue = lv_color_hex(0x2563EB);
  lv_color_t darkNavy = lv_color_hex(0x1E293B);
  lv_color_t sky = lv_color_hex(0x60A5FA);
  lv_color_t silver = lv_color_hex(0xCBD5E1);

  for (int s = 0; s < 4; ++s) {
    lv_color_t sc = (s == 1 || s == 2) ? red : blk;
    buildArtSprite(s_small[s], 9, 9, kSuitSmall[s], sc, blk, gold, red, blue);
    buildArtSprite(s_big[s], 18, 18, kSuitBig[s], sc, blk, gold, red, blue);
  }
  buildArtSprite(s_crown, 18, 14, kCrownArt, gold, blk, gold, red, blue);
  buildArtSprite(s_jokerRed, 20, 18, kJokerArt, red, blk, gold, red, blue);
  buildArtSprite(s_jokerBlack, 20, 18, kJokerArt, darkNavy, blk, silver, darkNavy, sky);
}

const char *rankStr(uint8_t rank) {
  static constexpr const char *kR[16] = {"?", "A", "2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K", "JK", "JK"};
  return rank < 16 ? kR[rank] : "?";
}

lv_obj_t *placeSprite(lv_obj_t *parent, const Sprite &sp, lv_coord_t x, lv_coord_t y) {
  if (!sp.buf) return nullptr;
  lv_obj_t *img = lv_img_create(parent);
  lv_img_set_src(img, &sp.dsc);
  lv_obj_set_pos(img, x, y);
  lv_obj_clear_flag(img, LV_OBJ_FLAG_CLICKABLE);
  return img;
}

// Traditional playing card pip positions in normalized 0..100 coords inside the inner box
struct PipPt {
  uint8_t x;
  uint8_t y;
};

void drawNumberPips(lv_obj_t *card, uint8_t suit, uint8_t rank, lv_coord_t w, lv_coord_t h) {
  static constexpr PipPt kP2[2] = {{50, 15}, {50, 85}};
  static constexpr PipPt kP3[3] = {{50, 15}, {50, 50}, {50, 85}};
  static constexpr PipPt kP4[4] = {{20, 15}, {80, 15}, {20, 85}, {80, 85}};
  static constexpr PipPt kP5[5] = {{20, 15}, {80, 15}, {50, 50}, {20, 85}, {80, 85}};
  static constexpr PipPt kP6[6] = {{20, 15}, {80, 15}, {20, 50}, {80, 50}, {20, 85}, {80, 85}};
  static constexpr PipPt kP7[7] = {{20, 15}, {80, 15}, {50, 32}, {20, 50}, {80, 50}, {20, 85}, {80, 85}};
  static constexpr PipPt kP8[8] = {{20, 15}, {80, 15}, {50, 32}, {20, 50}, {80, 50}, {50, 68}, {20, 85}, {80, 85}};
  static constexpr PipPt kP9[9] = {{20, 12}, {80, 12}, {20, 37}, {80, 37}, {50, 50}, {20, 63}, {80, 63}, {20, 88}, {80, 88}};
  static constexpr PipPt kP10[10] = {{20, 12}, {80, 12}, {50, 25}, {20, 37}, {80, 37},
                                     {20, 63}, {80, 63}, {50, 75}, {20, 88}, {80, 88}};

  const PipPt *pts = nullptr;
  int cnt = 0;
  switch (rank) {
  case 2: pts = kP2; cnt = 2; break;
  case 3: pts = kP3; cnt = 3; break;
  case 4: pts = kP4; cnt = 4; break;
  case 5: pts = kP5; cnt = 5; break;
  case 6: pts = kP6; cnt = 6; break;
  case 7: pts = kP7; cnt = 7; break;
  case 8: pts = kP8; cnt = 8; break;
  case 9: pts = kP9; cnt = 9; break;
  case 10: pts = kP10; cnt = 10; break;
  default: return;
  }

  // Keep inner pip zone clear of corner rank/suit indices
  int padX = w >= 66 ? 16 : 12;
  int padY = h >= 96 ? 14 : 11;
  int boxW = w - padX * 2 - 9;
  int boxH = h - padY * 2 - 9;
  if (boxW < 10) boxW = 10;
  if (boxH < 18) boxH = 18;

  for (int i = 0; i < cnt; ++i) {
    lv_coord_t px = (lv_coord_t)(padX + (pts[i].x * boxW) / 100);
    lv_coord_t py = (lv_coord_t)(padY + (pts[i].y * boxH) / 100);
    placeSprite(card, s_small[suit & 3], px, py);
  }
}

} // namespace

const lv_img_dsc_t *smallSuitImg(uint8_t suit) {
  ensureInit();
  return s_small[suit & 3].buf ? &s_small[suit & 3].dsc : nullptr;
}

lv_obj_t *createCard(lv_obj_t *parent, uint8_t suit, uint8_t rank, bool faceDown, lv_coord_t w, lv_coord_t h,
                     bool selected) {
  ensureInit();

  lv_obj_t *card = lv_obj_create(parent);
  lv_obj_remove_style_all(card);
  lv_obj_set_size(card, w, h);
  lv_obj_set_style_radius(card, w >= 52 ? 8 : 6, 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

  // Face-down card back (classic royal blue framed back)
  if (faceDown) {
    lv_obj_set_style_bg_color(card, lv_color_hex(0x1D4ED8), 0);
    lv_obj_set_style_border_color(card, lv_color_white(), 0);
    lv_obj_set_style_border_width(card, 2, 0);

    lv_obj_t *inner = lv_obj_create(card);
    lv_obj_remove_style_all(inner);
    lv_obj_set_size(inner, w > 12 ? w - 10 : w - 4, h > 12 ? h - 10 : h - 4);
    lv_obj_center(inner);
    lv_obj_set_style_radius(inner, 4, 0);
    lv_obj_set_style_bg_color(inner, lv_color_hex(0x1E40AF), 0);
    lv_obj_set_style_bg_opa(inner, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(inner, lv_color_hex(0x60A5FA), 0);
    lv_obj_set_style_border_width(inner, 1, 0);
    lv_obj_clear_flag(inner, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(inner, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *orn = lv_obj_create(inner);
    lv_obj_remove_style_all(orn);
    lv_obj_set_size(orn, 10, 10);
    lv_obj_center(orn);
    lv_obj_set_style_radius(orn, 2, 0);
    lv_obj_set_style_bg_color(orn, lv_color_hex(0x93C5FD), 0);
    lv_obj_set_style_bg_opa(orn, LV_OPA_COVER, 0);
    lv_obj_clear_flag(orn, LV_OBJ_FLAG_CLICKABLE);
    return card;
  }

  // Face-up crisp white playing card
  bool isJoker = (rank == 14 || rank == 15 || suit >= 4);
  bool isRedJoker = (rank == 15 || suit == 5);
  bool isRed = isJoker ? isRedJoker : (suit == 1 || suit == 2);
  lv_color_t ink = isRed ? lv_color_hex(0xDC2626) : lv_color_hex(0x111827);

  lv_obj_set_style_bg_color(card, lv_color_white(), 0);
  lv_obj_set_style_border_color(card, selected ? lv_color_hex(0xFACC15) : lv_color_hex(0x94A3B8), 0);
  lv_obj_set_style_border_width(card, selected ? 3 : 1, 0);

  // --- Joker Cards (Red Joker & Black Joker) ---
  if (isJoker) {
    lv_obj_t *tl = lv_label_create(card);
    lv_obj_set_style_text_font(tl, Theme::font12(), 0);
    lv_obj_set_style_text_color(tl, ink, 0);
    lv_label_set_text(tl, "JK");
    lv_obj_set_pos(tl, 3, 2);
    lv_obj_clear_flag(tl, LV_OBJ_FLAG_CLICKABLE);

    if (w >= 48 && h >= 72) {
      lv_obj_t *br = lv_label_create(card);
      lv_obj_set_style_text_font(br, Theme::font12(), 0);
      lv_obj_set_style_text_color(br, ink, 0);
      lv_label_set_text(br, "JK");
      lv_obj_align(br, LV_ALIGN_BOTTOM_RIGHT, -3, -2);
      lv_obj_clear_flag(br, LV_OBJ_FLAG_CLICKABLE);
    }

    const Sprite &jsp = isRedJoker ? s_jokerRed : s_jokerBlack;
    if (jsp.buf) {
      lv_obj_t *img = lv_img_create(card);
      lv_img_set_src(img, &jsp.dsc);
      lv_obj_align(img, LV_ALIGN_CENTER, 0, h >= 76 ? -4 : 3);
      lv_obj_clear_flag(img, LV_OBJ_FLAG_CLICKABLE);
    }

    if (h >= 76) {
      lv_obj_t *tag = lv_label_create(card);
      lv_obj_set_style_text_font(tag, Theme::font12(), 0);
      lv_obj_set_style_text_color(tag, ink, 0);
      lv_label_set_text(tag, isRedJoker ? "RED" : "BLK");
      lv_obj_align(tag, LV_ALIGN_CENTER, 0, 14);
      lv_obj_clear_flag(tag, LV_OBJ_FLAG_CLICKABLE);
    }
    return card;
  }

  uint8_t sIdx = suit & 3;
  const char *rTxt = rankStr(rank);

  // --- Top-left corner index (rank + suit logo) ---
  lv_obj_t *tlRank = lv_label_create(card);
  lv_obj_set_style_text_font(tlRank, Theme::font12(), 0);
  lv_obj_set_style_text_color(tlRank, ink, 0);
  lv_label_set_text(tlRank, rTxt);
  lv_obj_set_pos(tlRank, 3, 2);
  lv_obj_clear_flag(tlRank, LV_OBJ_FLAG_CLICKABLE);

  if (h >= 64) {
    placeSprite(card, s_small[sIdx], 3, 15);
  } else {
    // Very short cards (e.g. Solitaire 41x54): place suit icon right next to rank on top row
    placeSprite(card, s_small[sIdx], w - 12, 4);
  }

  // --- Bottom-right corner index (on standard-height cards) ---
  if (w >= 50 && h >= 76) {
    lv_obj_t *brRank = lv_label_create(card);
    lv_obj_set_style_text_font(brRank, Theme::font12(), 0);
    lv_obj_set_style_text_color(brRank, ink, 0);
    lv_label_set_text(brRank, rTxt);
    lv_obj_align(brRank, LV_ALIGN_BOTTOM_RIGHT, -3, -2);
    lv_obj_clear_flag(brRank, LV_OBJ_FLAG_CLICKABLE);

    if (s_small[sIdx].buf) {
      lv_obj_t *bs = lv_img_create(card);
      lv_img_set_src(bs, &s_small[sIdx].dsc);
      lv_obj_align(bs, LV_ALIGN_BOTTOM_RIGHT, -3, -15);
      lv_obj_clear_flag(bs, LV_OBJ_FLAG_CLICKABLE);
    }
  }

  // --- Center artwork ---
  if (rank == 1) {
    // Ace: big bold center suit logo (Ace of Spades gets ornate ring)
    if (sIdx == 0 && w >= 52 && h >= 74) {
      lv_obj_t *ring = lv_obj_create(card);
      lv_obj_remove_style_all(ring);
      lv_obj_set_size(ring, 28, 28);
      lv_obj_center(ring);
      lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
      lv_obj_set_style_border_color(ring, lv_color_hex(0x334155), 0);
      lv_obj_set_style_border_width(ring, 1, 0);
      lv_obj_clear_flag(ring, LV_OBJ_FLAG_CLICKABLE);
    }
    if (s_big[sIdx].buf) {
      lv_obj_t *big = lv_img_create(card);
      lv_img_set_src(big, &s_big[sIdx].dsc);
      lv_obj_align(big, LV_ALIGN_CENTER, 0, h < 64 ? 7 : 0);
      lv_obj_clear_flag(big, LV_OBJ_FLAG_CLICKABLE);
    }
  } else if (rank >= 11 && rank <= 13) {
    // Court cards (J, Q, K): framed inner royal panel + Crown + big rank/suit
    lv_coord_t fw = w >= 60 ? w - 26 : (w >= 48 ? w - 20 : w - 10);
    lv_coord_t fh = h >= 86 ? h - 28 : (h >= 66 ? h - 24 : h - 22);
    if (fw < 22) fw = 22;
    if (fh < 24) fh = 24;

    lv_obj_t *frame = lv_obj_create(card);
    lv_obj_remove_style_all(frame);
    lv_obj_set_size(frame, fw, fh);
    lv_obj_align(frame, LV_ALIGN_CENTER, 0, h < 64 ? 6 : 0);
    lv_obj_set_style_radius(frame, 4, 0);
    lv_color_t tint = (rank == 13) ? lv_color_hex(0xFEF9C3)
                                   : (rank == 12 ? lv_color_hex(0xFCE7F3) : lv_color_hex(0xDBEAFE));
    lv_obj_set_style_bg_color(frame, tint, 0);
    lv_obj_set_style_bg_opa(frame, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(frame, lv_color_hex(0xD97706), 0);
    lv_obj_set_style_border_width(frame, 1, 0);
    lv_obj_clear_flag(frame, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(frame, LV_OBJ_FLAG_SCROLLABLE);

    if (s_crown.buf && fh >= 36) {
      lv_obj_t *cr = lv_img_create(frame);
      lv_img_set_src(cr, &s_crown.dsc);
      lv_obj_align(cr, LV_ALIGN_TOP_MID, 0, 4);
      lv_obj_clear_flag(cr, LV_OBJ_FLAG_CLICKABLE);
    }

    lv_obj_t *cl = lv_label_create(frame);
    lv_obj_set_style_text_font(cl, fh >= 46 ? Theme::font20() : Theme::font14(), 0);
    lv_obj_set_style_text_color(cl, ink, 0);
    lv_label_set_text(cl, rTxt);
    lv_obj_align(cl, LV_ALIGN_CENTER, 0, fh >= 36 ? 7 : 0);
    lv_obj_clear_flag(cl, LV_OBJ_FLAG_CLICKABLE);

    if (s_small[sIdx].buf && fh >= 54) {
      lv_obj_t *cs = lv_img_create(frame);
      lv_img_set_src(cs, &s_small[sIdx].dsc);
      lv_obj_align(cs, LV_ALIGN_BOTTOM_MID, 0, -4);
      lv_obj_clear_flag(cs, LV_OBJ_FLAG_CLICKABLE);
    }
  } else {
    // Number cards (2..10): full authentic pip layout on medium/large cards, big suit logo on compact cards
    if (w >= 50 && h >= 76) {
      drawNumberPips(card, sIdx, rank, w, h);
    } else if (s_big[sIdx].buf) {
      lv_obj_t *big = lv_img_create(card);
      lv_img_set_src(big, &s_big[sIdx].dsc);
      lv_obj_align(big, LV_ALIGN_CENTER, 0, h < 64 ? 7 : 4);
      lv_obj_clear_flag(big, LV_OBJ_FLAG_CLICKABLE);
    }
  }

  return card;
}

lv_obj_t *createMurlanCard(lv_obj_t *parent, uint8_t suit, uint8_t murlanRank, lv_coord_t w, lv_coord_t h,
                           bool selected) {
  // Convert Murlan rank (3..13=3..K, 14=A, 15=2, 16=BJ, 17=RJ) -> standard (1=A, 2..13, 14=BJ, 15=RJ)
  uint8_t stdRank = murlanRank;
  if (murlanRank == 14) stdRank = 1;
  else if (murlanRank == 15) stdRank = 2;
  else if (murlanRank == 16) stdRank = 14;
  else if (murlanRank == 17) stdRank = 15;
  return createCard(parent, suit, stdRank, false, w, h, selected);
}

} // namespace CardArt
} // namespace gamesui
