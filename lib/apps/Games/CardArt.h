#pragma once
#include <lvgl.h>
#include <stdint.h>

namespace gamesui {
namespace CardArt {

// Standard playing card renderer with corner rank + suit logos, authentic 2..10 pip
// layouts, framed J/Q/K royal cards, and colorful Red/Black Jester Jokers.
//
// suit: 0=Spades, 1=Hearts, 2=Diamonds, 3=Clubs, 4=Black Joker, 5=Red Joker
// rank: 1=Ace, 2..10, 11=J, 12=Q, 13=K, 14=Black Joker, 15=Red Joker
lv_obj_t *createCard(lv_obj_t *parent, uint8_t suit, uint8_t rank, bool faceDown, lv_coord_t w, lv_coord_t h,
                     bool selected = false);

// Helper for Murlan cards (Murlan rank: 3..13=3..K, 14=A, 15=2, 16=Black Joker, 17=Red Joker)
lv_obj_t *createMurlanCard(lv_obj_t *parent, uint8_t suit, uint8_t murlanRank, lv_coord_t w, lv_coord_t h,
                           bool selected = false);

// Small 9x9 suit icon descriptor (0=S, 1=H, 2=D, 3=C) for suit pickers & indicators
const lv_img_dsc_t *smallSuitImg(uint8_t suit);

} // namespace CardArt
} // namespace gamesui
