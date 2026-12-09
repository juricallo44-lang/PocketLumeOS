// Pure Albanian Murlan 54-card climbing/shedding engine (2-6 players).
// Hierarchy: 3 < 4 < ... < A < 2 < Black Joker < Red Joker.
// Bombs (4-of-a-kind) beat ANY play including Red Joker; only beaten by a higher Bomb.
// Strict illegal-move validation with human-readable reasons; no point scoring.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace oslogic {

enum MurlanComboKind : uint8_t {
  MC_INVALID = 0,
  MC_SINGLE = 1,
  MC_PAIR = 2,
  MC_TRIPLE = 3,
  MC_STRAIGHT = 4, // 5+ consecutive cards (A-2-3-4-5 up to 10-J-Q-K-A, no Jokers)
  MC_BOMB = 5,     // 4-of-a-kind (beats anything except a higher Bomb)
};

struct MurlanCard {
  uint8_t suit = 0; // 0=S, 1=H, 2=D, 3=C, 4=Black Joker, 5=Red Joker
  uint8_t rank = 3; // 3..13=3..K, 14=A, 15=2, 16=Black Joker, 17=Red Joker

  bool isJoker() const { return rank >= 16; }
  bool isRed() const { return suit == 1 || suit == 2 || suit == 5; }
  bool is3OfSpades() const { return suit == 0 && rank == 3; }
};

struct MurlanCombo {
  uint8_t kind = MC_INVALID;
  uint8_t len = 0;
  uint8_t highRank = 0;
};

constexpr int kMurlanMaxPlayers = 6;
constexpr int kMurlanMaxHand = 28; // 54 / 2 = 27

void formatMurlanCard(const MurlanCard &c, char out[6]);
const char *murlanRankShort(uint8_t rank);
const char *murlanComboName(const MurlanCombo &combo, char out[32]);

MurlanCombo analyzeMurlanCombo(const MurlanCard *cards, int count);
bool murlanCanBeat(const MurlanCombo &table, const MurlanCombo &play);

struct MurlanGame {
  int8_t playerCount = 4; // 2..6
  bool isBot[kMurlanMaxPlayers] = {false, true, true, true, true, true};
  MurlanCard hands[kMurlanMaxPlayers][kMurlanMaxHand];
  uint8_t handCount[kMurlanMaxPlayers] = {0};

  // Current trick on the table
  MurlanCard tableCards[14];
  uint8_t tableCount = 0;
  MurlanCombo tableCombo{};
  int8_t lastPlayer = -1; // who owns the current table play
  uint8_t consecutivePasses = 0;

  int8_t turn = 0;
  bool firstPlayPending = true; // true until 3S is played to open the hand
  bool finished[kMurlanMaxPlayers] = {false};
  int8_t finishOrder[kMurlanMaxPlayers] = {-1, -1, -1, -1, -1, -1};
  int8_t finishCount = 0;

  // Previous round first/last for optional Murlan card swap
  int8_t prevFirst = -1;
  int8_t prevLast = -1;

  uint32_t rng = 1;
  char lastAction[72] = {0};

  // Start a fresh hand (2..6 players). If applySwap is true and prevFirst/prevLast are valid,
  // swaps last place's highest card for first place's lowest card (unless last holds both Jokers).
  void reset(int players, const bool bots[kMurlanMaxPlayers], uint32_t seed, bool applySwap = false);

  bool isOver() const { return finishCount >= playerCount - 1; }
  int activePlayersLeft() const;
  bool canPass() const { return !isOver() && tableCombo.kind != MC_INVALID; }

  // Strict illegal-move validator. Returns true if legal; otherwise returns false and fills errOut.
  bool validatePlay(int player, uint32_t selMask, char *errOut = nullptr, size_t errCap = 0,
                    MurlanCombo *comboOut = nullptr) const;

  // Attempts to play the cards selected by bitmask `selMask` (bit i = hands[turn][i]).
  // Strictly blocks illegal plays (returns false, board unchanged, sets errOut if provided).
  bool playSelected(uint32_t selMask, char *errOut = nullptr, size_t errCap = 0);

  // Pass current player's turn (blocked if leading an empty table).
  bool pass(char *errOut = nullptr, size_t errCap = 0);

  // Execute one smart bot step for current player (if isBot[turn]).
  void stepBot();

private:
  uint32_t nextRand();
  void sortHand(int p);
  int nextActiveAfter(int from) const;
  void checkRoundEnd();
};

} // namespace oslogic
