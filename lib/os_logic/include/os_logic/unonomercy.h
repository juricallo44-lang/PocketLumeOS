// Pure UNO Show 'Em No Mercy engine (stacking +2/+4/+6/+10, Wild Color Roulette,
// Skip Everyone, Discard All, 7-0 hand swap/rotate, 25-card Mercy knockout).
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace oslogic {

enum UnoColor : uint8_t {
  UNO_RED = 0,
  UNO_YELLOW = 1,
  UNO_GREEN = 2,
  UNO_BLUE = 3,
  UNO_WILD = 4,
};

enum UnoKind : uint8_t {
  UK_0 = 0, UK_1, UK_2, UK_3, UK_4, UK_5, UK_6, UK_7, UK_8, UK_9,
  UK_SKIP = 10,
  UK_REVERSE = 11,
  UK_DRAW2 = 12,
  UK_DRAW4 = 13,       // Colored +4
  UK_SKIP_ALL = 14,    // Skip Everyone (play again!)
  UK_DISCARD_ALL = 15, // Discard all cards in hand of this color
  UK_WILD_ROULETTE = 16,
  UK_WILD_REV_DRAW4 = 17,
  UK_WILD_DRAW6 = 18,
  UK_WILD_DRAW10 = 19,
};

struct UnoCard {
  uint8_t color = UNO_RED; // UnoColor
  uint8_t kind = UK_0;     // UnoKind
};

constexpr int kUnoMercyLimit = 25;
constexpr int kUnoMaxHand = 32;
constexpr int kUnoMaxDeck = 168;

inline uint8_t unoDrawValue(uint8_t kind) {
  switch (kind) {
  case UK_DRAW2: return 2;
  case UK_DRAW4:
  case UK_WILD_REV_DRAW4: return 4;
  case UK_WILD_DRAW6: return 6;
  case UK_WILD_DRAW10: return 10;
  default: return 0;
  }
}

inline bool unoIsWild(uint8_t kind) { return kind >= UK_WILD_ROULETTE; }

const char *unoCardShort(const UnoCard &c, char out[8]);
const char *unoColorName(uint8_t color);

struct UnoNoMercyGame {
  int8_t playerCount = 4;
  bool isBot[4] = {false, true, true, true};
  bool eliminated[4] = {false, false, false, false};
  UnoCard hands[4][kUnoMaxHand];
  uint8_t handCount[4] = {0, 0, 0, 0};

  UnoCard deck[kUnoMaxDeck];
  uint16_t deckCount = 0;
  UnoCard discard[kUnoMaxDeck];
  uint16_t discardCount = 0;

  uint8_t activeColor = UNO_RED;
  int8_t turn = 0;
  int8_t dir = 1; // +1 or -1
  uint16_t pendingDraw = 0;
  uint8_t minStackDraw = 0;
  bool rouletteActive = false; // Next player must pick a color and flip until match
  int8_t winner = -1;
  uint32_t rng = 1;
  char lastAction[72] = {0};

  void reset(int players, const bool bots[4], uint32_t seed);
  bool isOver() const { return winner >= 0; }
  int aliveCount() const;
  int nextAlive(int from, int steps = 1) const;
  UnoCard topDiscard() const;

  bool canPlayCard(int player, int handIdx) const;
  bool hasPlayableCard(int player) const;

  // Play card at handIdx for current player.
  // chosenColor: 0..3 used when playing a Wild (+4/+6/+10). Ignored for Wild Roulette.
  // swapTarget: alive opponent index used when playing a 7 (-1 = auto lowest hand).
  bool playCard(int handIdx, uint8_t chosenColor = UNO_RED, int swapTarget = -1);

  // If pendingDraw > 0: draws entire stacked penalty (checking 25-card Mercy!) and advances turn.
  // Otherwise: draws 1 card (checking Mercy). If player now has a playable card, stays on their turn;
  // caller can also keep calling drawAction until playable (classic No Mercy draw-until-playable).
  // Returns number of cards actually drawn.
  int drawAction();

  // Resolve Wild Color Roulette for the current player: draws cards until revealing `chosenColor`
  // (or hitting 25-card Mercy limit), sets activeColor = chosenColor, and advances turn.
  // Returns number of cards drawn.
  int resolveRoulette(uint8_t chosenColor);

  // Execute one full bot step for the current player (if isBot[turn]).
  void stepBot();

private:
  uint32_t nextRand();
  void reshuffleIfNeeded();
  bool drawOneTo(int player, UnoCard *outCard = nullptr);
  bool checkMercyElimination(int player);
  void rotateAllHands();
  void swapHands(int p1, int p2);
  uint8_t bestColorFor(int player) const;
  int bestSwapTargetFor(int player) const;
};

} // namespace oslogic
