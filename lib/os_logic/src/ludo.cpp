#include "os_logic/ludo.h"

#include <stdio.h>
#include <string.h>

namespace oslogic {

namespace {

constexpr LudoCoord kOuterTrack[52] = {
    // 0..4 (Red arm right)
    {6, 1}, {6, 2}, {6, 3}, {6, 4}, {6, 5},
    // 5..10 (Top arm up)
    {5, 6}, {4, 6}, {3, 6}, {2, 6}, {1, 6}, {0, 6},
    // 11..12 (Top turn)
    {0, 7}, {0, 8},
    // 13..17 (Green arm down)
    {1, 8}, {2, 8}, {3, 8}, {4, 8}, {5, 8},
    // 18..23 (Right arm right)
    {6, 9}, {6, 10}, {6, 11}, {6, 12}, {6, 13}, {6, 14},
    // 24..25 (Right turn)
    {7, 14}, {8, 14},
    // 26..30 (Yellow arm left)
    {8, 13}, {8, 12}, {8, 11}, {8, 10}, {8, 9},
    // 31..36 (Bottom arm down)
    {9, 8}, {10, 8}, {11, 8}, {12, 8}, {13, 8}, {14, 8},
    // 37..38 (Bottom turn)
    {14, 7}, {14, 6},
    // 39..43 (Blue arm up)
    {13, 6}, {12, 6}, {11, 6}, {10, 6}, {9, 6},
    // 44..49 (Left arm left)
    {8, 5}, {8, 4}, {8, 3}, {8, 2}, {8, 1}, {8, 0},
    // 50..51 (Left turn)
    {7, 0}, {6, 0},
};

constexpr LudoCoord kHomeStretch[4][5] = {
    {{7, 1}, {7, 2}, {7, 3}, {7, 4}, {7, 5}},       // Red
    {{1, 7}, {2, 7}, {3, 7}, {4, 7}, {5, 7}},       // Green
    {{7, 13}, {7, 12}, {7, 11}, {7, 10}, {7, 9}},   // Yellow
    {{13, 7}, {12, 7}, {11, 7}, {10, 7}, {9, 7}},   // Blue
};

constexpr LudoCoord kHomeGoal[4] = {{7, 6}, {6, 7}, {7, 8}, {8, 7}};

constexpr LudoCoord kYardSpots[4][4] = {
    {{1, 1}, {1, 4}, {4, 1}, {4, 4}},         // Red (top-left)
    {{1, 10}, {1, 13}, {4, 10}, {4, 13}},     // Green (top-right)
    {{10, 10}, {10, 13}, {13, 10}, {13, 13}}, // Yellow (bottom-right)
    {{10, 1}, {10, 4}, {13, 1}, {13, 4}},     // Blue (bottom-left)
};

} // namespace

uint32_t LudoGame::nextRand() {
  uint32_t x = rng ? rng : 0x2468ACE1u;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  rng = x;
  return x;
}

const char *LudoGame::colorName(int player) {
  static constexpr const char *kNames[4] = {"Red", "Green", "Yellow", "Blue"};
  return (player >= 0 && player < 4) ? kNames[player] : "?";
}

int LudoGame::globalCell(int player, int relPos) {
  if (player < 0 || player >= 4 || relPos < 0 || relPos > 50) return -1;
  return (player * 13 + relPos) % 52;
}

bool LudoGame::isSafeGlobal(int g) {
  return g == 0 || g == 8 || g == 13 || g == 21 || g == 26 || g == 34 || g == 39 || g == 47;
}

LudoCoord LudoGame::trackCoord(int globalIdx) {
  if (globalIdx < 0 || globalIdx >= 52) return {7, 7};
  return kOuterTrack[globalIdx];
}

LudoCoord LudoGame::tokenCoord(int player, int tokenIdx, int relPos) {
  if (player < 0 || player >= 4) return {7, 7};
  if (tokenIdx < 0 || tokenIdx >= 4) tokenIdx = 0;
  if (relPos < 0) return kYardSpots[player][tokenIdx];
  if (relPos <= 50) return kOuterTrack[globalCell(player, relPos)];
  if (relPos <= 55) return kHomeStretch[player][relPos - 51];
  return kHomeGoal[player];
}

void LudoGame::reset(int players, const bool bots[4], uint32_t seed) {
  if (players < 2) players = 2;
  if (players > 4) players = 4;
  rng = seed ? seed : 0x55AA3311u;
  for (int p = 0; p < 4; ++p) {
    active[p] = false;
    isBot[p] = false;
    for (int t = 0; t < 4; ++t) pos[p][t] = -1;
  }
  if (players == 2) {
    // Opposite corners: Red vs Yellow
    active[0] = active[2] = true;
    isBot[0] = bots ? bots[0] : false;
    isBot[2] = bots ? bots[2] : true;
  } else {
    for (int p = 0; p < players; ++p) {
      active[p] = true;
      isBot[p] = bots ? bots[p] : (p > 0);
    }
  }
  turn = 0;
  dice = 0;
  sixStreak = 0;
  winner = -1;
  snprintf(lastAction, sizeof(lastAction), "Red's turn - Roll the die!");
}

void LudoGame::advanceTurn() {
  dice = 0;
  sixStreak = 0;
  for (int i = 1; i <= 4; ++i) {
    int nxt = (turn + i) % 4;
    if (active[nxt]) {
      turn = (int8_t)nxt;
      break;
    }
  }
}

bool LudoGame::canMoveToken(int player, int tokenIdx) const {
  if (isOver() || player != turn || dice < 1 || dice > 6) return false;
  if (tokenIdx < 0 || tokenIdx >= 4) return false;
  int p = pos[player][tokenIdx];
  if (p < 0) return dice == 6;
  if (p >= 56) return false;
  return p + dice <= 56;
}

int LudoGame::legalTokens(int player, int outIdx[4]) const {
  int n = 0;
  for (int t = 0; t < 4; ++t) {
    if (canMoveToken(player, t)) {
      if (outIdx) outIdx[n] = t;
      ++n;
    }
  }
  return n;
}

int LudoGame::rollDice(int forcedDice) {
  if (isOver() || dice != 0) return dice;
  int d = (forcedDice >= 1 && forcedDice <= 6) ? forcedDice : (int)(nextRand() % 6) + 1;
  dice = (int8_t)d;

  if (d == 6) {
    ++sixStreak;
    if (sixStreak >= 3) {
      snprintf(lastAction, sizeof(lastAction), "%s rolled three 6s - turn forfeited!", colorName(turn));
      advanceTurn();
      return d;
    }
  } else {
    sixStreak = 0;
  }

  int moves[4];
  if (legalTokens(turn, moves) == 0) {
    snprintf(lastAction, sizeof(lastAction), "%s rolled %d - no legal moves", colorName(turn), d);
    advanceTurn();
  } else {
    snprintf(lastAction, sizeof(lastAction), "%s rolled %d - pick a token", colorName(turn), d);
  }
  return d;
}

bool LudoGame::moveToken(int tokenIdx) {
  if (!canMoveToken(turn, tokenIdx)) return false;
  int p = turn;
  int rolled = dice;
  int oldPos = pos[p][tokenIdx];
  int newPos = (oldPos < 0) ? 0 : (oldPos + rolled);
  pos[p][tokenIdx] = (int8_t)newPos;

  bool captured = false;
  if (newPos >= 0 && newPos <= 50) {
    int g = globalCell(p, newPos);
    if (!isSafeGlobal(g)) {
      for (int op = 0; op < 4; ++op) {
        if (op == p || !active[op]) continue;
        for (int ot = 0; ot < 4; ++ot) {
          if (pos[op][ot] >= 0 && pos[op][ot] <= 50 && globalCell(op, pos[op][ot]) == g) {
            pos[op][ot] = -1;
            captured = true;
          }
        }
      }
    }
  }

  bool reachedHome = (newPos == 56);
  int homeCount = 0;
  for (int t = 0; t < 4; ++t)
    if (pos[p][t] == 56) ++homeCount;

  if (homeCount == 4) {
    winner = (int8_t)p;
    dice = 0;
    snprintf(lastAction, sizeof(lastAction), "%s got all 4 tokens home and WINS!", colorName(p));
    return true;
  }

  if (captured) {
    snprintf(lastAction, sizeof(lastAction), "%s captured a token! Bonus roll!", colorName(p));
    dice = 0;
    return true;
  }
  if (reachedHome) {
    snprintf(lastAction, sizeof(lastAction), "%s reached Home! Bonus roll!", colorName(p));
    dice = 0;
    return true;
  }
  if (rolled == 6) {
    snprintf(lastAction, sizeof(lastAction), "%s rolled 6 - Bonus roll!", colorName(p));
    dice = 0;
    return true;
  }

  snprintf(lastAction, sizeof(lastAction), "%s moved %d", colorName(p), rolled);
  advanceTurn();
  return true;
}

int LudoGame::chooseBotToken() const {
  int moves[4];
  int n = legalTokens(turn, moves);
  if (n <= 0) return -1;
  int best = moves[0];
  int bestScore = -10000;
  int p = turn;
  for (int i = 0; i < n; ++i) {
    int t = moves[i];
    int oldPos = pos[p][t];
    int newPos = (oldPos < 0) ? 0 : (oldPos + dice);
    int sc = 0;
    if (newPos == 56) sc += 500;
    else if (oldPos < 0) sc += 220; // get out of yard
    else if (newPos > 50) sc += 180 + newPos;
    else {
      int g = globalCell(p, newPos);
      if (isSafeGlobal(g)) sc += 140;
      else {
        // Check if capture possible
        for (int op = 0; op < 4; ++op) {
          if (op == p || !active[op]) continue;
          for (int ot = 0; ot < 4; ++ot) {
            if (pos[op][ot] >= 0 && pos[op][ot] <= 50 && globalCell(op, pos[op][ot]) == g) sc += 400;
          }
        }
      }
      // Prefer moving off unsafe squares and advancing leading token
      int oldG = globalCell(p, oldPos);
      if (oldG >= 0 && isSafeGlobal(oldG)) sc -= 35;
      sc += newPos * 2;
    }
    if (sc > bestScore) {
      bestScore = sc;
      best = t;
    }
  }
  return best;
}

} // namespace oslogic
