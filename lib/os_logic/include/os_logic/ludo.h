// Pure 2-to-4 player Ludo engine with exact 15x15 board geometry,
// safe star squares, captures, 3-sixes forfeit, bonus turns, and AI.
#pragma once
#include <stdint.h>

namespace oslogic {

struct LudoCoord {
  int8_t r;
  int8_t c;
};

struct LudoGame {
  bool active[4] = {true, false, true, false}; // active player slots (Red, Green, Yellow, Blue)
  bool isBot[4] = {false, false, true, false};
  int8_t pos[4][4]; // -1 = yard, 0..50 = outer track rel, 51..55 = home stretch, 56 = finished
  int8_t turn = 0;
  int8_t dice = 0;         // 0 = needs roll, 1..6 = rolled
  uint8_t sixStreak = 0;   // 3 consecutive 6s forfeits turn
  int8_t winner = -1;
  uint32_t rng = 1;
  char lastAction[64] = {0};

  // players: 2 (Red vs Yellow), 3 (Red/Green/Yellow), or 4 (all four)
  void reset(int players, const bool bots[4], uint32_t seed);
  bool isOver() const { return winner >= 0; }
  bool needsRoll() const { return !isOver() && dice == 0; }

  // Roll the die (or pass forcedDice 1..6 for deterministic tests). Returns rolled value (1..6).
  int rollDice(int forcedDice = 0);

  bool canMoveToken(int player, int tokenIdx) const;
  int legalTokens(int player, int outIdx[4]) const;

  // Move tokenIdx for current player. Returns true if legal and executed.
  bool moveToken(int tokenIdx);

  // Pick best token for AI and execute roll/move.
  int chooseBotToken() const;

  // Board geometry helpers (15x15 grid)
  static int globalCell(int player, int relPos); // returns 0..51 or -1 if not on outer track
  static bool isSafeGlobal(int globalIdx);
  static LudoCoord trackCoord(int globalIdx);
  static LudoCoord tokenCoord(int player, int tokenIdx, int relPos);
  static const char *colorName(int player);

private:
  uint32_t nextRand();
  void advanceTurn();
};

} // namespace oslogic
