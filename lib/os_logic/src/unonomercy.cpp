#include "os_logic/unonomercy.h"

#include <stdio.h>
#include <string.h>

namespace oslogic {

const char *unoCardShort(const UnoCard &c, char out[8]) {
  switch (c.kind) {
  case UK_0: case UK_1: case UK_2: case UK_3: case UK_4:
  case UK_5: case UK_6: case UK_7: case UK_8: case UK_9:
    snprintf(out, 8, "%d", (int)c.kind);
    break;
  case UK_SKIP: strlcpy(out, "SKIP", 8); break;
  case UK_REVERSE: strlcpy(out, "REV", 8); break;
  case UK_DRAW2: strlcpy(out, "+2", 8); break;
  case UK_DRAW4: strlcpy(out, "+4", 8); break;
  case UK_SKIP_ALL: strlcpy(out, "SKP*", 8); break;
  case UK_DISCARD_ALL: strlcpy(out, "ALL", 8); break;
  case UK_WILD_ROULETTE: strlcpy(out, "RLT", 8); break;
  case UK_WILD_REV_DRAW4: strlcpy(out, "R+4", 8); break;
  case UK_WILD_DRAW6: strlcpy(out, "+6", 8); break;
  case UK_WILD_DRAW10: strlcpy(out, "+10", 8); break;
  default: strlcpy(out, "?", 8); break;
  }
  return out;
}

const char *unoColorName(uint8_t color) {
  switch (color) {
  case UNO_RED: return "Red";
  case UNO_YELLOW: return "Yellow";
  case UNO_GREEN: return "Green";
  case UNO_BLUE: return "Blue";
  default: return "Wild";
  }
}

uint32_t UnoNoMercyGame::nextRand() {
  uint32_t x = rng ? rng : 0x6D2B79F5u;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  rng = x;
  return x;
}

void UnoNoMercyGame::reset(int players, const bool bots[4], uint32_t seed) {
  if (players < 2) players = 2;
  if (players > 4) players = 4;
  playerCount = (int8_t)players;
  for (int i = 0; i < 4; ++i) {
    isBot[i] = (i < players && bots) ? bots[i] : (i > 0);
    eliminated[i] = (i >= players);
    handCount[i] = 0;
  }
  rng = seed ? seed : 0x13579BDFu;
  deckCount = 0;
  discardCount = 0;
  pendingDraw = 0;
  minStackDraw = 0;
  rouletteActive = false;
  winner = -1;
  turn = 0;
  dir = 1;
  lastAction[0] = '\0';

  // Build authentic 152-card UNO No Mercy deck
  auto add = [&](uint8_t col, uint8_t kind, int count) {
    for (int i = 0; i < count && deckCount < kUnoMaxDeck; ++i) deck[deckCount++] = {col, kind};
  };
  for (uint8_t c = 0; c < 4; ++c) {
    for (uint8_t k = UK_0; k <= UK_9; ++k) add(c, k, 2);
    add(c, UK_SKIP, 2);
    add(c, UK_REVERSE, 2);
    add(c, UK_DRAW2, 2);
    add(c, UK_DRAW4, 2);
    add(c, UK_SKIP_ALL, 2);
    add(c, UK_DISCARD_ALL, 2);
  }
  add(UNO_WILD, UK_WILD_ROULETTE, 8);
  add(UNO_WILD, UK_WILD_REV_DRAW4, 8);
  add(UNO_WILD, UK_WILD_DRAW6, 4);
  add(UNO_WILD, UK_WILD_DRAW10, 4);

  // Fisher-Yates shuffle
  for (int i = deckCount - 1; i > 0; --i) {
    int j = (int)(nextRand() % (uint32_t)(i + 1));
    UnoCard t = deck[i];
    deck[i] = deck[j];
    deck[j] = t;
  }

  // Deal 7 cards to each active player
  for (int c = 0; c < 7; ++c) {
    for (int p = 0; p < playerCount; ++p) {
      drawOneTo(p);
    }
  }

  // Pick first discard: find a regular number card so play starts cleanly
  int startIdx = deckCount - 1;
  for (int i = deckCount - 1; i >= 0; --i) {
    if (!unoIsWild(deck[i].kind) && deck[i].kind <= UK_9) {
      startIdx = i;
      break;
    }
  }
  UnoCard first = deck[startIdx];
  deck[startIdx] = deck[--deckCount];
  discard[discardCount++] = first;
  activeColor = first.color < 4 ? first.color : (uint8_t)UNO_RED;
  snprintf(lastAction, sizeof(lastAction), "UNO No Mercy! 25 cards = Knock Out!");
}

int UnoNoMercyGame::aliveCount() const {
  int n = 0;
  for (int i = 0; i < playerCount; ++i)
    if (!eliminated[i]) ++n;
  return n;
}

int UnoNoMercyGame::nextAlive(int from, int steps) const {
  if (aliveCount() <= 0) return from;
  int cur = from;
  for (int s = 0; s < steps; ++s) {
    for (int tries = 0; tries < playerCount; ++tries) {
      cur = (cur + dir + playerCount) % playerCount;
      if (!eliminated[cur]) break;
    }
  }
  return cur;
}

UnoCard UnoNoMercyGame::topDiscard() const {
  if (discardCount == 0) return {UNO_RED, UK_0};
  return discard[discardCount - 1];
}

void UnoNoMercyGame::reshuffleIfNeeded() {
  if (deckCount > 0 || discardCount <= 1) return;
  UnoCard top = discard[discardCount - 1];
  int moveN = discardCount - 1;
  for (int i = 0; i < moveN && deckCount < kUnoMaxDeck; ++i) {
    deck[deckCount++] = discard[i];
  }
  discard[0] = top;
  discardCount = 1;
  for (int i = deckCount - 1; i > 0; --i) {
    int j = (int)(nextRand() % (uint32_t)(i + 1));
    UnoCard t = deck[i];
    deck[i] = deck[j];
    deck[j] = t;
  }
}

bool UnoNoMercyGame::drawOneTo(int player, UnoCard *outCard) {
  if (player < 0 || player >= playerCount || eliminated[player]) return false;
  reshuffleIfNeeded();
  if (deckCount == 0) return false;
  UnoCard c = deck[--deckCount];
  if (handCount[player] < kUnoMaxHand) {
    hands[player][handCount[player]++] = c;
  }
  if (outCard) *outCard = c;
  return true;
}

bool UnoNoMercyGame::checkMercyElimination(int player) {
  if (player < 0 || player >= playerCount || eliminated[player]) return false;
  if (handCount[player] < kUnoMercyLimit) return false;

  eliminated[player] = true;
  // Return eliminated player's cards underneath the top discard
  UnoCard top = topDiscard();
  int hadTop = discardCount > 0 ? 1 : 0;
  if (hadTop) --discardCount;
  for (int i = 0; i < handCount[player] && discardCount + 1 < kUnoMaxDeck; ++i) {
    discard[discardCount++] = hands[player][i];
  }
  if (hadTop) discard[discardCount++] = top;
  handCount[player] = 0;

  if (aliveCount() <= 1) {
    for (int i = 0; i < playerCount; ++i) {
      if (!eliminated[i]) {
        winner = (int8_t)i;
        break;
      }
    }
    snprintf(lastAction, sizeof(lastAction), "P%d knocked out (25+)! P%d WINS!", player + 1, winner + 1);
  } else {
    snprintf(lastAction, sizeof(lastAction), "P%d hit 25 cards - KNOCKED OUT!", player + 1);
  }
  return true;
}

bool UnoNoMercyGame::canPlayCard(int player, int handIdx) const {
  if (isOver() || rouletteActive) return false;
  if (player != turn || eliminated[player]) return false;
  if (handIdx < 0 || handIdx >= handCount[player]) return false;

  const UnoCard &c = hands[player][handIdx];
  if (pendingDraw > 0) {
    uint8_t dv = unoDrawValue(c.kind);
    return dv > 0 && dv >= minStackDraw;
  }

  if (unoIsWild(c.kind)) return true;
  if (c.color == activeColor) return true;
  UnoCard top = topDiscard();
  if (c.kind == top.kind) return true;
  return false;
}

bool UnoNoMercyGame::hasPlayableCard(int player) const {
  if (player < 0 || player >= playerCount || eliminated[player]) return false;
  for (int i = 0; i < handCount[player]; ++i) {
    if (canPlayCard(player, i)) return true;
  }
  return false;
}

void UnoNoMercyGame::swapHands(int p1, int p2) {
  if (p1 == p2 || p1 < 0 || p2 < 0 || p1 >= playerCount || p2 >= playerCount) return;
  if (eliminated[p1] || eliminated[p2]) return;
  UnoCard tmp[kUnoMaxHand];
  uint8_t c1 = handCount[p1];
  memcpy(tmp, hands[p1], sizeof(UnoCard) * c1);
  memcpy(hands[p1], hands[p2], sizeof(UnoCard) * handCount[p2]);
  handCount[p1] = handCount[p2];
  memcpy(hands[p2], tmp, sizeof(UnoCard) * c1);
  handCount[p2] = c1;
}

void UnoNoMercyGame::rotateAllHands() {
  int order[4];
  int n = 0;
  int cur = turn;
  for (int i = 0; i < playerCount; ++i) {
    if (!eliminated[cur]) order[n++] = cur;
    cur = (cur + dir + playerCount) % playerCount;
  }
  if (n < 2) return;
  // Pass each player's hand to the next player in `dir`
  UnoCard saved[kUnoMaxHand];
  uint8_t savedCnt = handCount[order[n - 1]];
  memcpy(saved, hands[order[n - 1]], sizeof(UnoCard) * savedCnt);
  for (int i = n - 1; i > 0; --i) {
    int dst = order[i];
    int src = order[i - 1];
    memcpy(hands[dst], hands[src], sizeof(UnoCard) * handCount[src]);
    handCount[dst] = handCount[src];
  }
  memcpy(hands[order[0]], saved, sizeof(UnoCard) * savedCnt);
  handCount[order[0]] = savedCnt;
}

bool UnoNoMercyGame::playCard(int handIdx, uint8_t chosenColor, int swapTarget) {
  if (!canPlayCard(turn, handIdx)) return false;
  int p = turn;
  UnoCard card = hands[p][handIdx];

  // Remove played card from hand
  for (int i = handIdx; i + 1 < handCount[p]; ++i) hands[p][i] = hands[p][i + 1];
  --handCount[p];

  // Discard All removes all other cards of the same color too
  int extraDiscarded = 0;
  if (card.kind == UK_DISCARD_ALL && card.color < 4) {
    int writeIdx = 0;
    for (int i = 0; i < handCount[p]; ++i) {
      if (hands[p][i].color == card.color) {
        if (discardCount + 1 < kUnoMaxDeck) discard[discardCount++] = hands[p][i];
        ++extraDiscarded;
      } else {
        hands[p][writeIdx++] = hands[p][i];
      }
    }
    handCount[p] = (uint8_t)writeIdx;
  }

  if (discardCount < kUnoMaxDeck) discard[discardCount++] = card;

  // Update active color
  if (unoIsWild(card.kind)) {
    if (card.kind != UK_WILD_ROULETTE) {
      activeColor = chosenColor < 4 ? chosenColor : (uint8_t)UNO_RED;
    }
  } else {
    activeColor = card.color;
  }

  // Immediate win if hand is now empty!
  if (handCount[p] == 0) {
    winner = (int8_t)p;
    pendingDraw = 0;
    minStackDraw = 0;
    rouletteActive = false;
    snprintf(lastAction, sizeof(lastAction), "P%d emptied their hand and WINS!", p + 1);
    return true;
  }

  char cs[8];
  unoCardShort(card, cs);

  // Resolve card effect
  switch (card.kind) {
  case UK_0:
    rotateAllHands();
    snprintf(lastAction, sizeof(lastAction), "P%d played 0 - all hands rotated!", p + 1);
    turn = (int8_t)nextAlive(p, 1);
    break;

  case UK_7: {
    int tgt = swapTarget;
    if (tgt < 0 || tgt >= playerCount || tgt == p || eliminated[tgt]) tgt = bestSwapTargetFor(p);
    if (tgt >= 0 && tgt != p) {
      swapHands(p, tgt);
      snprintf(lastAction, sizeof(lastAction), "P%d played 7 - swapped with P%d!", p + 1, tgt + 1);
    } else {
      snprintf(lastAction, sizeof(lastAction), "P%d played 7", p + 1);
    }
    turn = (int8_t)nextAlive(p, 1);
    break;
  }

  case UK_SKIP:
    snprintf(lastAction, sizeof(lastAction), "P%d skipped P%d!", p + 1, nextAlive(p, 1) + 1);
    turn = (int8_t)nextAlive(p, 2);
    break;

  case UK_REVERSE:
    if (aliveCount() == 2) {
      snprintf(lastAction, sizeof(lastAction), "P%d reversed (goes again)!", p + 1);
      // In 2-player, Reverse acts as Skip -> current player goes again
    } else {
      dir = (int8_t)-dir;
      snprintf(lastAction, sizeof(lastAction), "P%d reversed direction!", p + 1);
      turn = (int8_t)nextAlive(p, 1);
    }
    break;

  case UK_SKIP_ALL:
    snprintf(lastAction, sizeof(lastAction), "P%d skipped EVERYONE! Goes again!", p + 1);
    // Same player plays again
    break;

  case UK_DISCARD_ALL:
    snprintf(lastAction, sizeof(lastAction), "P%d discarded %d %s cards!", p + 1, extraDiscarded + 1,
             unoColorName(card.color));
    turn = (int8_t)nextAlive(p, 1);
    break;

  case UK_DRAW2:
  case UK_DRAW4:
  case UK_WILD_DRAW6:
  case UK_WILD_DRAW10: {
    uint8_t dv = unoDrawValue(card.kind);
    pendingDraw = (uint16_t)(pendingDraw + dv);
    if (dv > minStackDraw) minStackDraw = dv;
    if (unoIsWild(card.kind)) {
      snprintf(lastAction, sizeof(lastAction), "P%d played %s (%s)! Stack: +%u", p + 1, cs, unoColorName(activeColor),
               (unsigned)pendingDraw);
    } else {
      snprintf(lastAction, sizeof(lastAction), "P%d played %s! Stack: +%u", p + 1, cs, (unsigned)pendingDraw);
    }
    turn = (int8_t)nextAlive(p, 1);
    break;
  }

  case UK_WILD_REV_DRAW4:
    dir = (int8_t)-dir;
    pendingDraw = (uint16_t)(pendingDraw + 4);
    if (4 > minStackDraw) minStackDraw = 4;
    snprintf(lastAction, sizeof(lastAction), "P%d Wild Rev +4 (%s)! Stack: +%u", p + 1, unoColorName(activeColor),
             (unsigned)pendingDraw);
    turn = (int8_t)nextAlive(p, 1);
    break;

  case UK_WILD_ROULETTE:
    turn = (int8_t)nextAlive(p, 1);
    rouletteActive = true;
    snprintf(lastAction, sizeof(lastAction), "Color Roulette! P%d picks a color!", turn + 1);
    break;

  default:
    snprintf(lastAction, sizeof(lastAction), "P%d played %s %s%s", p + 1, unoColorName(card.color), cs,
             handCount[p] == 1 ? " - UNO!" : "");
    turn = (int8_t)nextAlive(p, 1);
    break;
  }
  return true;
}

int UnoNoMercyGame::drawAction() {
  if (isOver() || rouletteActive) return 0;
  int p = turn;
  if (eliminated[p]) return 0;

  if (pendingDraw > 0) {
    int toDraw = pendingDraw;
    pendingDraw = 0;
    minStackDraw = 0;
    int drawn = 0;
    bool knockedOut = false;
    for (int i = 0; i < toDraw; ++i) {
      if (!drawOneTo(p)) break;
      ++drawn;
      if (checkMercyElimination(p)) {
        knockedOut = true;
        break;
      }
    }
    if (!knockedOut) {
      snprintf(lastAction, sizeof(lastAction), "P%d took +%d penalty cards!", p + 1, drawn);
    }
    if (!isOver()) turn = (int8_t)nextAlive(p, 1);
    return drawn;
  }

  // Normal draw: 1 card (No Mercy lets you draw until playable or Mercy knockout)
  UnoCard c;
  if (!drawOneTo(p, &c)) {
    snprintf(lastAction, sizeof(lastAction), "Deck empty - P%d passed", p + 1);
    turn = (int8_t)nextAlive(p, 1);
    return 0;
  }
  if (checkMercyElimination(p)) {
    if (!isOver()) turn = (int8_t)nextAlive(p, 1);
    return 1;
  }
  if (canPlayCard(p, handCount[p] - 1)) {
    snprintf(lastAction, sizeof(lastAction), "P%d drew a playable card!", p + 1);
  } else {
    snprintf(lastAction, sizeof(lastAction), "P%d drew 1 card (keep drawing)", p + 1);
  }
  return 1;
}

int UnoNoMercyGame::resolveRoulette(uint8_t chosenColor) {
  if (isOver() || !rouletteActive) return 0;
  if (chosenColor >= 4) chosenColor = UNO_RED;
  int p = turn;
  rouletteActive = false;
  activeColor = chosenColor;

  int drawn = 0;
  bool knockedOut = false;
  while (drawn < kUnoMercyLimit) {
    UnoCard c;
    if (!drawOneTo(p, &c)) break;
    ++drawn;
    if (checkMercyElimination(p)) {
      knockedOut = true;
      break;
    }
    if (!unoIsWild(c.kind) && c.color == chosenColor) break;
  }
  if (!knockedOut) {
    snprintf(lastAction, sizeof(lastAction), "Roulette (%s): P%d drew %d!", unoColorName(chosenColor), p + 1, drawn);
  }
  if (!isOver()) turn = (int8_t)nextAlive(p, 1);
  return drawn;
}

uint8_t UnoNoMercyGame::bestColorFor(int player) const {
  int cnt[4] = {0, 0, 0, 0};
  for (int i = 0; i < handCount[player]; ++i) {
    if (hands[player][i].color < 4) ++cnt[hands[player][i].color];
  }
  uint8_t best = 0;
  for (uint8_t c = 1; c < 4; ++c)
    if (cnt[c] > cnt[best]) best = c;
  return best;
}

int UnoNoMercyGame::bestSwapTargetFor(int player) const {
  int best = -1;
  int minCards = 999;
  for (int i = 0; i < playerCount; ++i) {
    if (i == player || eliminated[i]) continue;
    if (handCount[i] < minCards) {
      minCards = handCount[i];
      best = i;
    }
  }
  return best;
}

void UnoNoMercyGame::stepBot() {
  if (isOver() || !isBot[turn]) return;
  int p = turn;

  if (rouletteActive) {
    resolveRoulette((uint8_t)(nextRand() % 4));
    return;
  }

  // Pick highest-value playable card
  int bestIdx = -1;
  int bestScore = -1000;
  for (int i = 0; i < handCount[p]; ++i) {
    if (!canPlayCard(p, i)) continue;
    const UnoCard &c = hands[p][i];
    int sc = 10;
    if (pendingDraw > 0) {
      // Prefer smallest draw card that still stacks
      sc = 100 - unoDrawValue(c.kind);
    } else {
      if (c.kind == UK_DISCARD_ALL) {
        int same = 0;
        for (int j = 0; j < handCount[p]; ++j)
          if (hands[p][j].color == c.color) ++same;
        sc = 60 + same * 15;
      } else if (c.kind == UK_SKIP_ALL) sc = 55;
      else if (c.kind == UK_DRAW4) sc = 50;
      else if (c.kind == UK_DRAW2) sc = 45;
      else if (c.kind == UK_SKIP || c.kind == UK_REVERSE) sc = 35;
      else if (c.kind == UK_7) {
        int tgt = bestSwapTargetFor(p);
        sc = (tgt >= 0 && handCount[tgt] + 1 < handCount[p]) ? 70 : 5;
      } else if (c.kind == UK_0) {
        sc = (handCount[p] >= 8) ? 40 : 4;
      } else if (unoIsWild(c.kind)) {
        sc = 15; // save wilds unless needed
      } else {
        sc = 25 + (int)c.kind;
      }
    }
    if (sc > bestScore) {
      bestScore = sc;
      bestIdx = i;
    }
  }

  if (bestIdx >= 0) {
    playCard(bestIdx, bestColorFor(p), bestSwapTargetFor(p));
    return;
  }

  // Otherwise draw (either take stack penalty or draw-until-playable)
  if (pendingDraw > 0) {
    drawAction();
    return;
  }
  while (!isOver() && turn == p && !hasPlayableCard(p)) {
    if (drawAction() == 0) break;
  }
  if (!isOver() && turn == p && hasPlayableCard(p)) {
    for (int i = 0; i < handCount[p]; ++i) {
      if (canPlayCard(p, i)) {
        playCard(i, bestColorFor(p), bestSwapTargetFor(p));
        break;
      }
    }
  }
}

} // namespace oslogic
