// Pure engines for 6 classic Card Games + 3 classic Board/Tabletop Games:
// Blackjack, Klondike Solitaire, Crazy Eights, 5-Card Poker, War, Higher/Lower,
// Peg Solitaire, Lights Out, Mastermind.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace oslogic {

// Standard 52-card playing card: suit 0..3 (Spades, Hearts, Diamonds, Clubs), rank 1..13 (A, 2..10, J, Q, K)
struct PlayingCard {
  uint8_t suit = 0; // 0=S, 1=H, 2=D, 3=C
  uint8_t rank = 1; // 1=A .. 13=K
  bool isRed() const { return suit == 1 || suit == 2; }
};

void formatCard(const PlayingCard &c, char out[6]); // e.g. "AS", "10H", "KD"
const char *suitName(uint8_t suit);
const char *suitShort(uint8_t suit);

// ------------------------------------------------------------------ 1. Blackjack (21)
enum class BlackjackPhase : uint8_t { Betting, PlayerTurn, RoundOver };

struct BlackjackGame {
  PlayingCard deck[52];
  uint8_t deckTop = 0;
  PlayingCard player[12];
  uint8_t playerCount = 0;
  PlayingCard dealer[12];
  uint8_t dealerCount = 0;
  int32_t chips = 500;
  int32_t bet = 25;
  BlackjackPhase phase = BlackjackPhase::Betting;
  char result[48] = {0};
  uint32_t rng = 1;

  void init(uint32_t seed);
  void setBet(int32_t b);
  bool deal();
  bool hit();
  bool stand();
  bool doubleDown();
  static int handValue(const PlayingCard *cards, int count, bool *isSoft = nullptr);

private:
  void reshuffle();
  PlayingCard draw();
  void finishDealer();
};

// ------------------------------------------------------------------ 2. Klondike Solitaire
struct SolitaireGame {
  PlayingCard stock[24];
  uint8_t stockCount = 0;
  PlayingCard waste[24];
  uint8_t wasteCount = 0;
  PlayingCard found[4][13];
  uint8_t foundCount[4] = {0, 0, 0, 0};
  PlayingCard tab[7][19];
  uint8_t tabCount[7] = {0};
  uint8_t tabFaceUp[7] = {0}; // index of first face-up card in column
  uint16_t moves = 0;
  bool won = false;
  uint32_t rng = 1;

  void reset(uint32_t seed);
  void drawStock();
  bool moveWasteToFoundation();
  bool moveWasteToTab(int dstCol);
  bool moveTabToFoundation(int srcCol);
  bool moveTabToTab(int srcCol, int cardIdx, int dstCol);
  // Convenience: auto-move waste or top card of srcCol to any valid foundation
  bool autoMoveFoundation();

private:
  void checkWin();
};

// ------------------------------------------------------------------ 3. Crazy Eights
struct CrazyEightsGame {
  int8_t playerCount = 4;
  bool isBot[4] = {false, true, true, true};
  PlayingCard hands[4][32];
  uint8_t handCount[4] = {0};
  PlayingCard deck[52];
  uint8_t deckCount = 0;
  PlayingCard discard[52];
  uint8_t discardCount = 0;
  uint8_t activeSuit = 0;
  int8_t turn = 0;
  int8_t winner = -1;
  uint32_t rng = 1;
  char lastAction[64] = {0};

  void reset(int players, const bool bots[4], uint32_t seed);
  bool isOver() const { return winner >= 0; }
  PlayingCard topDiscard() const;
  bool canPlay(int player, int handIdx) const;
  bool play(int handIdx, uint8_t chosenSuit = 0);
  bool drawCard();
  void stepBot();
};

// ------------------------------------------------------------------ 4. 5-Card Draw Poker
enum class PokerPhase : uint8_t { Ready, Drawn };

struct VideoPokerGame {
  PlayingCard deck[52];
  uint8_t deckTop = 0;
  PlayingCard hand[5];
  bool hold[5] = {false};
  int32_t chips = 200;
  int32_t bet = 10;
  PokerPhase phase = PokerPhase::Ready;
  char lastHand[40] = {0};
  int32_t lastPayout = 0;
  uint32_t rng = 1;

  void init(uint32_t seed);
  bool deal();
  void toggleHold(int idx);
  int32_t draw(); // returns payout
  static int evaluateHand(const PlayingCard h[5], const char **nameOut);
};

// ------------------------------------------------------------------ 5. War (Card Battle)
struct WarGame {
  PlayingCard p1[52];
  uint8_t n1 = 0;
  PlayingCard p2[52];
  uint8_t n2 = 0;
  PlayingCard last1{};
  PlayingCard last2{};
  bool hasCards = false;
  bool lastWasWar = false;
  int8_t winner = 0; // 0=playing, 1=P1, 2=P2
  uint16_t rounds = 0;
  char status[64] = {0};
  uint32_t rng = 1;

  void reset(uint32_t seed);
  bool isOver() const { return winner != 0; }
  void flipRound();
};

// ------------------------------------------------------------------ 6. Higher or Lower
struct HiLoGame {
  PlayingCard deck[52];
  uint8_t deckTop = 0;
  PlayingCard current{};
  PlayingCard previous{};
  bool hasPrev = false;
  int streak = 0;
  int bestStreak = 0;
  bool over = false;
  char status[48] = {0};
  uint32_t rng = 1;

  void reset(uint32_t seed);
  // guessHigher: true = Higher, false = Lower. Tie counts as safe push.
  bool guess(bool guessHigher);
};

// ------------------------------------------------------------------ 7. Peg Solitaire (33-hole English)
struct PegSolitaireGame {
  // -1=invalid corner, 0=empty hole, 1=peg
  int8_t cell[7][7] = {{0}};
  int8_t pegsLeft = 32;
  bool over = false;
  bool won = false;

  void reset();
  bool canJump(int fr, int fc, int tr, int tc) const;
  bool jump(int fr, int fc, int tr, int tc);
  bool hasAnyMove() const;
};

// ------------------------------------------------------------------ 8. Lights Out (5x5)
struct LightsOutGame {
  uint8_t cell[5][5] = {{0}}; // 0=off, 1=on
  uint16_t moves = 0;
  uint8_t level = 1;
  bool solved = false;
  uint32_t rng = 1;

  void reset(uint8_t lvl, uint32_t seed);
  void press(int r, int c);
};

// ------------------------------------------------------------------ 9. Mastermind (4 pegs, 6 colors, 8 rows)
struct MastermindGame {
  static constexpr int kCols = 4;
  static constexpr int kColors = 6;
  static constexpr int kMaxRows = 8;

  uint8_t secret[kCols] = {0};
  uint8_t guess[kMaxRows][kCols] = {{0}};
  uint8_t exact[kMaxRows] = {0};   // right color, right position
  uint8_t partial[kMaxRows] = {0}; // right color, wrong position
  int8_t row = 0;
  int8_t status = 0; // 0=playing, 1=won, -1=lost

  void reset(uint32_t seed);
  bool isOver() const { return status != 0; }
  bool submit(const uint8_t code[kCols]);
};

} // namespace oslogic
