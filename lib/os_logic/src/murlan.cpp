#include "os_logic/murlan.h"

#include <stdio.h>
#include <string.h>

namespace oslogic {

const char *murlanRankShort(uint8_t rank) {
  switch (rank) {
  case 3: return "3";
  case 4: return "4";
  case 5: return "5";
  case 6: return "6";
  case 7: return "7";
  case 8: return "8";
  case 9: return "9";
  case 10: return "10";
  case 11: return "J";
  case 12: return "Q";
  case 13: return "K";
  case 14: return "A";
  case 15: return "2";
  case 16: return "BJ";
  case 17: return "RJ";
  default: return "?";
  }
}

void formatMurlanCard(const MurlanCard &c, char out[6]) {
  if (c.rank == 16) {
    strlcpy(out, "BJK", 6);
    return;
  }
  if (c.rank == 17) {
    strlcpy(out, "RJK", 6);
    return;
  }
  static constexpr const char *kSuit[4] = {"S", "H", "D", "C"};
  snprintf(out, 6, "%s%s", murlanRankShort(c.rank), kSuit[c.suit & 3]);
}

const char *murlanComboName(const MurlanCombo &combo, char out[32]) {
  switch (combo.kind) {
  case MC_SINGLE: snprintf(out, 32, "Single (%s)", murlanRankShort(combo.highRank)); break;
  case MC_PAIR: snprintf(out, 32, "Pair (%s)", murlanRankShort(combo.highRank)); break;
  case MC_TRIPLE: snprintf(out, 32, "Triple (%s)", murlanRankShort(combo.highRank)); break;
  case MC_STRAIGHT: snprintf(out, 32, "Straight %u (to %s)", (unsigned)combo.len, murlanRankShort(combo.highRank)); break;
  case MC_BOMB: snprintf(out, 32, "BOMB! (%s)", murlanRankShort(combo.highRank)); break;
  default: strlcpy(out, "Invalid", 32); break;
  }
  return out;
}

MurlanCombo analyzeMurlanCombo(const MurlanCard *cards, int count) {
  MurlanCombo inv{};
  if (!cards || count <= 0 || count > 14) return inv;

  if (count == 1) {
    return {MC_SINGLE, 1, cards[0].rank};
  }

  // Check if all cards share the same rank (Pair / Triple / Bomb).
  // Jokers (rank 16, 17) are NEVER wild and CANNOT be paired or bombed.
  bool sameRank = !cards[0].isJoker();
  for (int i = 1; i < count && sameRank; ++i) {
    if (cards[i].isJoker() || cards[i].rank != cards[0].rank) sameRank = false;
  }
  if (sameRank) {
    if (count == 2) return {MC_PAIR, 2, cards[0].rank};
    if (count == 3) return {MC_TRIPLE, 3, cards[0].rank};
    if (count == 4) return {MC_BOMB, 4, cards[0].rank};
    return inv;
  }

  // Check Scale / Straight: 5 or more consecutive distinct ranks, NO Jokers.
  if (count >= 5) {
    bool hasTwo = false;
    uint8_t vals[14];
    for (int i = 0; i < count; ++i) {
      if (cards[i].isJoker()) return inv; // Jokers cannot be in a straight
      if (cards[i].rank == 15) hasTwo = true;
      vals[i] = cards[i].rank;
    }

    if (hasTwo) {
      // In Murlan, 2 is low in straights: A=1, 2=2, 3..13=3..13 (no K-A-2 wrap!)
      for (int i = 0; i < count; ++i) {
        if (vals[i] == 14) vals[i] = 1;
        else if (vals[i] == 15) vals[i] = 2;
      }
    }

    // Insertion sort vals
    for (int i = 1; i < count; ++i) {
      uint8_t key = vals[i];
      int j = i - 1;
      while (j >= 0 && vals[j] > key) {
        vals[j + 1] = vals[j];
        --j;
      }
      vals[j + 1] = key;
    }

    // Strictly consecutive check
    for (int i = 1; i < count; ++i) {
      if (vals[i] != vals[i - 1] + 1) return inv;
    }
    return {MC_STRAIGHT, (uint8_t)count, vals[count - 1]};
  }

  return inv;
}

bool murlanCanBeat(const MurlanCombo &table, const MurlanCombo &play) {
  if (play.kind == MC_INVALID) return false;
  if (table.kind == MC_INVALID) return true; // Free lead on empty table

  if (play.kind == MC_BOMB) {
    if (table.kind != MC_BOMB) return true; // Bomb beats ANYTHING (including Red Joker!)
    return play.highRank > table.highRank;  // Higher Bomb beats lower Bomb
  }
  if (table.kind == MC_BOMB) return false; // Only a higher Bomb can beat a Bomb

  return (play.kind == table.kind) && (play.len == table.len) && (play.highRank > table.highRank);
}

uint32_t MurlanGame::nextRand() {
  uint32_t x = rng ? rng : 0xA1B2C3D4u;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  rng = x;
  return x;
}

void MurlanGame::sortHand(int p) {
  int n = handCount[p];
  for (int i = 1; i < n; ++i) {
    MurlanCard key = hands[p][i];
    int j = i - 1;
    while (j >= 0 && (hands[p][j].rank > key.rank || (hands[p][j].rank == key.rank && hands[p][j].suit > key.suit))) {
      hands[p][j + 1] = hands[p][j];
      --j;
    }
    hands[p][j + 1] = key;
  }
}

void MurlanGame::reset(int players, const bool bots[kMurlanMaxPlayers], uint32_t seed, bool applySwap) {
  if (players < 2) players = 2;
  if (players > kMurlanMaxPlayers) players = kMurlanMaxPlayers;
  int oldFirst = prevFirst;
  int oldLast = prevLast;

  playerCount = (int8_t)players;
  rng = seed ? seed : 0x4D55524Cu;
  for (int p = 0; p < kMurlanMaxPlayers; ++p) {
    isBot[p] = (p < players && bots) ? bots[p] : (p > 0);
    handCount[p] = 0;
    finished[p] = (p >= players);
    finishOrder[p] = -1;
  }
  finishCount = 0;
  tableCount = 0;
  tableCombo = {};
  lastPlayer = -1;
  consecutivePasses = 0;

  // Build 54-card Murlan deck (3..A, 2 in 4 suits + Black Joker + Red Joker)
  MurlanCard deck[54];
  int k = 0;
  for (uint8_t s = 0; s < 4; ++s) {
    for (uint8_t r = 3; r <= 15; ++r) {
      deck[k++] = {s, r};
    }
  }
  deck[k++] = {4, 16}; // Black Joker
  deck[k++] = {5, 17}; // Red Joker

  // Fisher-Yates shuffle
  for (int i = 53; i > 0; --i) {
    int j = (int)(nextRand() % (uint32_t)(i + 1));
    MurlanCard t = deck[i];
    deck[i] = deck[j];
    deck[j] = t;
  }

  // Deal all 54 cards round-robin
  for (int i = 0; i < 54; ++i) {
    int p = i % playerCount;
    if (handCount[p] < kMurlanMaxHand) hands[p][handCount[p]++] = deck[i];
  }
  for (int p = 0; p < playerCount; ++p) sortHand(p);

  // Optional Murlan card swap between previous 1st and last place
  bool swapped = false;
  bool swapCanceled = false;
  if (applySwap && oldFirst >= 0 && oldFirst < playerCount && oldLast >= 0 && oldLast < playerCount &&
      oldFirst != oldLast) {
    bool hasBJ = false, hasRJ = false;
    for (int i = 0; i < handCount[oldLast]; ++i) {
      if (hands[oldLast][i].rank == 16) hasBJ = true;
      if (hands[oldLast][i].rank == 17) hasRJ = true;
    }
    if (hasBJ && hasRJ) {
      swapCanceled = true;
    } else if (handCount[oldLast] > 0 && handCount[oldFirst] > 0) {
      // Hands are sorted ascending: highest card of oldLast is at back, lowest non-3S of oldFirst is at front
      int giveHiIdx = handCount[oldLast] - 1;
      int giveLoIdx = 0;
      MurlanCard tmp = hands[oldLast][giveHiIdx];
      hands[oldLast][giveHiIdx] = hands[oldFirst][giveLoIdx];
      hands[oldFirst][giveLoIdx] = tmp;
      sortHand(oldFirst);
      sortHand(oldLast);
      swapped = true;
    }
  }

  // Find who holds the 3 of Spades to lead!
  int starter = 0;
  for (int p = 0; p < playerCount; ++p) {
    for (int i = 0; i < handCount[p]; ++i) {
      if (hands[p][i].is3OfSpades()) {
        starter = p;
        break;
      }
    }
  }
  turn = (int8_t)starter;
  firstPlayPending = true;

  if (swapCanceled) {
    snprintf(lastAction, sizeof(lastAction), "P%d got both Jokers - Swap canceled! P%d leads 3S", oldLast + 1,
             starter + 1);
  } else if (swapped) {
    snprintf(lastAction, sizeof(lastAction), "Swap done (P%d <-> P%d)! P%d leads with 3S", oldLast + 1, oldFirst + 1,
             starter + 1);
  } else {
    snprintf(lastAction, sizeof(lastAction), "P%d has 3S and must open with it!", starter + 1);
  }
}

int MurlanGame::activePlayersLeft() const {
  int n = 0;
  for (int p = 0; p < playerCount; ++p)
    if (!finished[p]) ++n;
  return n;
}

int MurlanGame::nextActiveAfter(int from) const {
  for (int step = 1; step <= playerCount; ++step) {
    int p = (from + step) % playerCount;
    if (!finished[p]) return p;
  }
  return from;
}

void MurlanGame::checkRoundEnd() {
  if (finishCount >= playerCount - 1) {
    // Record the last remaining player in finishOrder
    for (int p = 0; p < playerCount; ++p) {
      if (!finished[p]) {
        finished[p] = true;
        finishOrder[finishCount++] = (int8_t)p;
        break;
      }
    }
    prevFirst = finishOrder[0];
    prevLast = finishOrder[finishCount - 1];
    snprintf(lastAction, sizeof(lastAction), "Round Over! 1st: P%d  |  Last: P%d", prevFirst + 1, prevLast + 1);
  }
}

bool MurlanGame::validatePlay(int player, uint32_t selMask, char *errOut, size_t errCap, MurlanCombo *comboOut) const {
  auto fail = [&](const char *msg) {
    if (errOut && errCap > 0) strlcpy(errOut, msg, errCap);
    return false;
  };

  if (isOver()) return fail("Round is already over");
  if (player != turn || player < 0 || player >= playerCount || finished[player]) return fail("Not your turn");

  MurlanCard picked[14];
  int cnt = 0;
  bool has3S = false;
  for (int i = 0; i < handCount[player]; ++i) {
    if (selMask & (1u << i)) {
      if (cnt >= 14) return fail("Too many cards selected");
      picked[cnt++] = hands[player][i];
      if (hands[player][i].is3OfSpades()) has3S = true;
    }
  }
  if (cnt == 0) return fail("Select cards to play");

  MurlanCombo combo = analyzeMurlanCombo(picked, cnt);
  if (comboOut) *comboOut = combo;
  if (combo.kind == MC_INVALID) {
    if (cnt == 2 && (picked[0].isJoker() || picked[1].isJoker())) return fail("Illegal: Jokers cannot be paired!");
    if (cnt == 4) return fail("Illegal: 4 cards must be a Bomb (4-of-a-kind)");
    if (cnt >= 5) return fail("Illegal: Straight must be 5+ consecutive (no Jokers)");
    return fail("Illegal combo! Play 1, 2, 3, Bomb (4), or 5+ Straight");
  }

  if (firstPlayPending && !has3S) {
    return fail("Illegal: Opening play must include 3S!");
  }

  if (!murlanCanBeat(tableCombo, combo)) {
    if (tableCombo.kind == MC_BOMB) return fail("Illegal: Only a higher Bomb beats a Bomb!");
    if (combo.kind != tableCombo.kind || combo.len != tableCombo.len) {
      return fail("Illegal: Must match table combo (or play a Bomb!)");
    }
    return fail("Illegal: Play must be higher than table!");
  }
  return true;
}

bool MurlanGame::playSelected(uint32_t selMask, char *errOut, size_t errCap) {
  MurlanCombo combo{};
  if (!validatePlay(turn, selMask, errOut, errCap, &combo)) return false;

  int p = turn;
  tableCount = 0;
  int writeIdx = 0;
  for (int i = 0; i < handCount[p]; ++i) {
    if (selMask & (1u << i)) {
      tableCards[tableCount++] = hands[p][i];
    } else {
      hands[p][writeIdx++] = hands[p][i];
    }
  }
  handCount[p] = (uint8_t)writeIdx;
  tableCombo = combo;
  lastPlayer = (int8_t)p;
  consecutivePasses = 0;
  firstPlayPending = false;

  char cn[32];
  murlanComboName(combo, cn);

  if (handCount[p] == 0) {
    finished[p] = true;
    finishOrder[finishCount++] = (int8_t)p;
    snprintf(lastAction, sizeof(lastAction), "P%d played %s and FINISHED #%d!", p + 1, cn, (int)finishCount);
    checkRoundEnd();
    if (!isOver()) turn = (int8_t)nextActiveAfter(p);
  } else {
    snprintf(lastAction, sizeof(lastAction), "P%d played %s", p + 1, cn);
    turn = (int8_t)nextActiveAfter(p);
  }
  return true;
}

bool MurlanGame::pass(char *errOut, size_t errCap) {
  if (isOver()) {
    if (errOut && errCap > 0) strlcpy(errOut, "Round is over", errCap);
    return false;
  }
  if (tableCombo.kind == MC_INVALID) {
    if (errOut && errCap > 0) strlcpy(errOut, "Illegal: You lead the table - play a combo!", errCap);
    return false;
  }

  int p = turn;
  ++consecutivePasses;
  int nxt = nextActiveAfter(p);

  bool clearTable = false;
  int nextLeader = nxt;
  if (lastPlayer >= 0 && !finished[lastPlayer]) {
    if (nxt == lastPlayer) {
      clearTable = true;
      nextLeader = lastPlayer;
    }
  } else {
    // Trick owner already finished; if all remaining active players passed, clear for next active after owner
    if (consecutivePasses >= activePlayersLeft()) {
      clearTable = true;
      nextLeader = nextActiveAfter(lastPlayer >= 0 ? lastPlayer : p);
    }
  }

  if (clearTable) {
    tableCount = 0;
    tableCombo = {};
    lastPlayer = -1;
    consecutivePasses = 0;
    turn = (int8_t)nextLeader;
    snprintf(lastAction, sizeof(lastAction), "P%d passed - Table cleared! P%d leads", p + 1, nextLeader + 1);
  } else {
    turn = (int8_t)nxt;
    snprintf(lastAction, sizeof(lastAction), "P%d passed", p + 1);
  }
  return true;
}

namespace {

// Find a straight mask of exact length `len` (or >=5 if len==0) beating `minHigh`, optionally requiring `reqIdx`
uint32_t findStraightMask(const MurlanCard *hand, int n, int targetLen, int minHigh, int reqIdx) {
  // Build map from straight rank (1=A, 2=2, 3..13=3..K, 14=A-high) to hand index
  int idxByVal[15];
  for (int v = 0; v < 15; ++v) idxByVal[v] = -1;
  for (int i = 0; i < n; ++i) {
    uint8_t r = hand[i].rank;
    if (r >= 16) continue;
    if (r == 14) {
      if (idxByVal[14] < 0) idxByVal[14] = i;
      if (idxByVal[1] < 0) idxByVal[1] = i;
    } else if (r == 15) {
      if (idxByVal[2] < 0) idxByVal[2] = i;
    } else if (r >= 3 && r <= 13) {
      if (idxByVal[r] < 0) idxByVal[r] = i;
    }
  }
  if (reqIdx >= 0 && hand[reqIdx].rank >= 3 && hand[reqIdx].rank <= 13) {
    idxByVal[hand[reqIdx].rank] = reqIdx; // Prefer the exact required card (e.g. 3S)
  }

  int loLen = targetLen > 0 ? targetLen : 5;
  int hiLen = targetLen > 0 ? targetLen : 8;
  for (int L = hiLen; L >= loLen; --L) {
    for (int start = 1; start + L - 1 <= 14; ++start) {
      int top = start + L - 1;
      if (start <= 2 && top == 14) continue; // Cannot include both low-A/2 and high-A
      if (top <= minHigh) continue;
      bool ok = true;
      bool hasReq = (reqIdx < 0);
      uint32_t mask = 0;
      for (int v = start; v <= top; ++v) {
        if (idxByVal[v] < 0) {
          ok = false;
          break;
        }
        if (idxByVal[v] == reqIdx) hasReq = true;
        mask |= (1u << idxByVal[v]);
      }
      if (ok && hasReq) return mask;
    }
  }
  return 0;
}

uint32_t findSameRankMask(const MurlanCard *hand, int n, int count, int minRank, int reqIdx) {
  for (int i = 0; i < n; ) {
    uint8_t r = hand[i].rank;
    int j = i;
    while (j < n && hand[j].rank == r) ++j;
    int avail = j - i;
    bool okRank = (count == 1) ? ((int)r > minRank) : (!hand[i].isJoker() && (int)r > minRank);
    if (okRank && avail >= count) {
      // Avoid breaking a bomb unless playing a bomb or leading with reqIdx
      if (count < 4 && avail == 4 && reqIdx < 0) {
        i = j;
        continue;
      }
      uint32_t mask = 0;
      bool hasReq = (reqIdx < 0);
      if (reqIdx >= i && reqIdx < j) {
        mask |= (1u << reqIdx);
        hasReq = true;
        int need = count - 1;
        for (int k = i; k < j && need > 0; ++k) {
          if (k == reqIdx) continue;
          mask |= (1u << k);
          --need;
        }
      } else {
        for (int k = 0; k < count; ++k) mask |= (1u << (i + k));
      }
      if (hasReq) return mask;
    }
    i = j;
  }
  return 0;
}

} // namespace

void MurlanGame::stepBot() {
  if (isOver() || !isBot[turn] || finished[turn]) return;
  int p = turn;
  const MurlanCard *h = hands[p];
  int n = handCount[p];

  // Leading an empty table
  if (tableCombo.kind == MC_INVALID) {
    int reqIdx = -1;
    if (firstPlayPending) {
      for (int i = 0; i < n; ++i)
        if (h[i].is3OfSpades()) reqIdx = i;
    }
    uint32_t mask = findStraightMask(h, n, 0, 0, reqIdx);
    if (!mask) mask = findSameRankMask(h, n, 3, 0, reqIdx);
    if (!mask) mask = findSameRankMask(h, n, 2, 0, reqIdx);
    if (!mask) mask = findSameRankMask(h, n, 1, 0, reqIdx);
    if (!mask && reqIdx >= 0) mask = (1u << reqIdx);
    if (!mask && n > 0) mask = 1u;
    if (mask) playSelected(mask);
    return;
  }

  // Responding to an existing table play
  uint32_t mask = 0;
  if (tableCombo.kind == MC_SINGLE) {
    mask = findSameRankMask(h, n, 1, tableCombo.highRank, -1);
  } else if (tableCombo.kind == MC_PAIR) {
    mask = findSameRankMask(h, n, 2, tableCombo.highRank, -1);
  } else if (tableCombo.kind == MC_TRIPLE) {
    mask = findSameRankMask(h, n, 3, tableCombo.highRank, -1);
  } else if (tableCombo.kind == MC_STRAIGHT) {
    mask = findStraightMask(h, n, tableCombo.len, tableCombo.highRank, -1);
  } else if (tableCombo.kind == MC_BOMB) {
    mask = findSameRankMask(h, n, 4, tableCombo.highRank, -1);
  }

  // Consider dropping a Bomb if we couldn't beat normally and table is scary (2/Joker/high combo/low opponent hand)
  if (!mask && tableCombo.kind != MC_BOMB) {
    bool worthy = (tableCombo.highRank >= 15) || (tableCombo.kind == MC_STRAIGHT) ||
                  (lastPlayer >= 0 && handCount[lastPlayer] <= 3) || (n <= 5);
    if (worthy) {
      mask = findSameRankMask(h, n, 4, 0, -1);
    }
  }

  if (mask && playSelected(mask)) return;
  pass();
}

} // namespace oslogic
