#include "os_logic/cardgames.h"

#include <stdio.h>
#include <string.h>

namespace oslogic {

namespace {
inline uint32_t xorshift(uint32_t &s) {
  uint32_t x = s ? s : 0x5A17E321u;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  s = x;
  return x;
}

void buildShuffledDeck(PlayingCard deck[52], uint32_t &rng) {
  int k = 0;
  for (uint8_t s = 0; s < 4; ++s)
    for (uint8_t r = 1; r <= 13; ++r) deck[k++] = {s, r};
  for (int i = 51; i > 0; --i) {
    int j = (int)(xorshift(rng) % (uint32_t)(i + 1));
    PlayingCard t = deck[i];
    deck[i] = deck[j];
    deck[j] = t;
  }
}

int cardStrengthAceHigh(const PlayingCard &c) { return c.rank == 1 ? 14 : (int)c.rank; }
} // namespace

const char *suitName(uint8_t suit) {
  static constexpr const char *kN[4] = {"Spades", "Hearts", "Diamonds", "Clubs"};
  return kN[suit & 3];
}

const char *suitShort(uint8_t suit) {
  static constexpr const char *kS[4] = {"S", "H", "D", "C"};
  return kS[suit & 3];
}

void formatCard(const PlayingCard &c, char out[6]) {
  static constexpr const char *kR[14] = {"?", "A", "2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K"};
  const char *r = (c.rank >= 1 && c.rank <= 13) ? kR[c.rank] : "?";
  snprintf(out, 6, "%s%s", r, suitShort(c.suit));
}

// ================================================================== 1. Blackjack
void BlackjackGame::reshuffle() {
  buildShuffledDeck(deck, rng);
  deckTop = 0;
}

PlayingCard BlackjackGame::draw() {
  if (deckTop >= 52) reshuffle();
  return deck[deckTop++];
}

void BlackjackGame::init(uint32_t seed) {
  rng = seed ? seed : 0x21212121u;
  chips = 500;
  bet = 25;
  playerCount = dealerCount = 0;
  phase = BlackjackPhase::Betting;
  strlcpy(result, "Place your bet & tap Deal!", sizeof(result));
  reshuffle();
}

void BlackjackGame::setBet(int32_t b) {
  if (phase == BlackjackPhase::PlayerTurn) return;
  if (b < 5) b = 5;
  if (chips <= 0) chips = 500;
  if (b > chips) b = chips;
  bet = b;
}

int BlackjackGame::handValue(const PlayingCard *cards, int count, bool *isSoft) {
  int total = 0;
  int aces = 0;
  for (int i = 0; i < count; ++i) {
    uint8_t r = cards[i].rank;
    if (r == 1) {
      total += 11;
      ++aces;
    } else if (r >= 10) {
      total += 10;
    } else {
      total += r;
    }
  }
  while (total > 21 && aces > 0) {
    total -= 10;
    --aces;
  }
  if (isSoft) *isSoft = (aces > 0);
  return total;
}

bool BlackjackGame::deal() {
  if (phase == BlackjackPhase::PlayerTurn) return false;
  if (chips <= 0) chips = 500;
  if (bet > chips) bet = chips;
  if (bet < 5) bet = chips;
  if (deckTop > 38) reshuffle();

  chips -= bet;
  playerCount = dealerCount = 0;
  player[playerCount++] = draw();
  dealer[dealerCount++] = draw();
  player[playerCount++] = draw();
  dealer[dealerCount++] = draw();

  int pv = handValue(player, playerCount);
  int dv = handValue(dealer, dealerCount);
  if (pv == 21) {
    phase = BlackjackPhase::RoundOver;
    if (dv == 21) {
      chips += bet;
      strlcpy(result, "Both Blackjack - Push!", sizeof(result));
    } else {
      int32_t win = bet + (bet * 3) / 2;
      chips += win;
      snprintf(result, sizeof(result), "BLACKJACK! Won +%ld!", (long)(win - bet));
    }
    return true;
  }
  phase = BlackjackPhase::PlayerTurn;
  strlcpy(result, "Hit, Stand, or Double Down", sizeof(result));
  return true;
}

bool BlackjackGame::hit() {
  if (phase != BlackjackPhase::PlayerTurn || playerCount >= 12) return false;
  player[playerCount++] = draw();
  int pv = handValue(player, playerCount);
  if (pv > 21) {
    phase = BlackjackPhase::RoundOver;
    snprintf(result, sizeof(result), "Bust (%d)! Dealer wins.", pv);
  } else if (pv == 21) {
    finishDealer();
  }
  return true;
}

bool BlackjackGame::stand() {
  if (phase != BlackjackPhase::PlayerTurn) return false;
  finishDealer();
  return true;
}

bool BlackjackGame::doubleDown() {
  if (phase != BlackjackPhase::PlayerTurn || playerCount != 2 || chips < bet) return false;
  chips -= bet;
  bet *= 2;
  player[playerCount++] = draw();
  int pv = handValue(player, playerCount);
  if (pv > 21) {
    phase = BlackjackPhase::RoundOver;
    snprintf(result, sizeof(result), "Doubled & Busted (%d)!", pv);
    bet /= 2;
  } else {
    finishDealer();
    bet /= 2;
  }
  return true;
}

void BlackjackGame::finishDealer() {
  while (dealerCount < 12 && handValue(dealer, dealerCount) < 17) {
    dealer[dealerCount++] = draw();
  }
  int pv = handValue(player, playerCount);
  int dv = handValue(dealer, dealerCount);
  phase = BlackjackPhase::RoundOver;
  if (dv > 21 || pv > dv) {
    chips += bet * 2;
    snprintf(result, sizeof(result), "You Win (%d vs %d)! +%ld", pv, dv, (long)bet);
  } else if (pv == dv) {
    chips += bet;
    snprintf(result, sizeof(result), "Push (%d vs %d) - Bet returned", pv, dv);
  } else {
    snprintf(result, sizeof(result), "Dealer Wins (%d vs %d)", dv, pv);
  }
}

// ================================================================== 2. Klondike Solitaire
void SolitaireGame::reset(uint32_t seed) {
  rng = seed ? seed : 0x50117A1Eu;
  PlayingCard deck[52];
  buildShuffledDeck(deck, rng);
  int pos = 0;
  for (int c = 0; c < 7; ++c) {
    tabCount[c] = (uint8_t)(c + 1);
    tabFaceUp[c] = (uint8_t)c;
    for (int r = 0; r <= c; ++r) tab[c][r] = deck[pos++];
  }
  stockCount = 0;
  while (pos < 52) stock[stockCount++] = deck[pos++];
  wasteCount = 0;
  for (int f = 0; f < 4; ++f) foundCount[f] = 0;
  moves = 0;
  won = false;
}

void SolitaireGame::drawStock() {
  if (won) return;
  if (stockCount > 0) {
    waste[wasteCount++] = stock[--stockCount];
    ++moves;
  } else if (wasteCount > 0) {
    while (wasteCount > 0) stock[stockCount++] = waste[--wasteCount];
    ++moves;
  }
}

static bool canPlaceOnFoundation(const SolitaireGame &g, const PlayingCard &c, int &outF) {
  int f = c.suit & 3;
  uint8_t need = (uint8_t)(g.foundCount[f] + 1);
  if (c.rank == need) {
    outF = f;
    return true;
  }
  return false;
}

static bool canPlaceOnTab(const SolitaireGame &g, const PlayingCard &c, int dstCol) {
  if (dstCol < 0 || dstCol >= 7) return false;
  if (g.tabCount[dstCol] == 0) return c.rank == 13; // King on empty
  const PlayingCard &top = g.tab[dstCol][g.tabCount[dstCol] - 1];
  return (top.isRed() != c.isRed()) && (top.rank == c.rank + 1);
}

void SolitaireGame::checkWin() {
  won = (foundCount[0] == 13 && foundCount[1] == 13 && foundCount[2] == 13 && foundCount[3] == 13);
}

bool SolitaireGame::moveWasteToFoundation() {
  if (won || wasteCount == 0) return false;
  int f = -1;
  PlayingCard c = waste[wasteCount - 1];
  if (!canPlaceOnFoundation(*this, c, f)) return false;
  found[f][foundCount[f]++] = c;
  --wasteCount;
  ++moves;
  checkWin();
  return true;
}

bool SolitaireGame::moveWasteToTab(int dstCol) {
  if (won || wasteCount == 0 || dstCol < 0 || dstCol >= 7 || tabCount[dstCol] >= 19) return false;
  PlayingCard c = waste[wasteCount - 1];
  if (!canPlaceOnTab(*this, c, dstCol)) return false;
  if (tabCount[dstCol] == 0) tabFaceUp[dstCol] = 0;
  tab[dstCol][tabCount[dstCol]++] = c;
  --wasteCount;
  ++moves;
  return true;
}

bool SolitaireGame::moveTabToFoundation(int srcCol) {
  if (won || srcCol < 0 || srcCol >= 7 || tabCount[srcCol] == 0) return false;
  PlayingCard c = tab[srcCol][tabCount[srcCol] - 1];
  int f = -1;
  if (!canPlaceOnFoundation(*this, c, f)) return false;
  found[f][foundCount[f]++] = c;
  --tabCount[srcCol];
  if (tabCount[srcCol] > 0 && tabFaceUp[srcCol] >= tabCount[srcCol]) {
    tabFaceUp[srcCol] = (uint8_t)(tabCount[srcCol] - 1);
  }
  ++moves;
  checkWin();
  return true;
}

bool SolitaireGame::moveTabToTab(int srcCol, int cardIdx, int dstCol) {
  if (won || srcCol < 0 || srcCol >= 7 || dstCol < 0 || dstCol >= 7 || srcCol == dstCol) return false;
  if (cardIdx < tabFaceUp[srcCol] || cardIdx >= tabCount[srcCol]) return false;
  int count = tabCount[srcCol] - cardIdx;
  if (tabCount[dstCol] + count > 19) return false;
  PlayingCard lead = tab[srcCol][cardIdx];
  if (!canPlaceOnTab(*this, lead, dstCol)) return false;
  if (tabCount[dstCol] == 0) tabFaceUp[dstCol] = 0;
  for (int i = 0; i < count; ++i) tab[dstCol][tabCount[dstCol]++] = tab[srcCol][cardIdx + i];
  tabCount[srcCol] = (uint8_t)cardIdx;
  if (tabCount[srcCol] > 0 && tabFaceUp[srcCol] >= tabCount[srcCol]) {
    tabFaceUp[srcCol] = (uint8_t)(tabCount[srcCol] - 1);
  }
  ++moves;
  return true;
}

bool SolitaireGame::autoMoveFoundation() {
  if (moveWasteToFoundation()) return true;
  for (int c = 0; c < 7; ++c)
    if (moveTabToFoundation(c)) return true;
  return false;
}

// ================================================================== 3. Crazy Eights
void CrazyEightsGame::reset(int players, const bool bots[4], uint32_t seed) {
  playerCount = (int8_t)(players < 2 ? 2 : (players > 4 ? 4 : players));
  rng = seed ? seed : 0x88888888u;
  buildShuffledDeck(deck, rng);
  deckCount = 52;
  discardCount = 0;
  winner = -1;
  turn = 0;
  int dealN = playerCount == 2 ? 7 : 5;
  for (int p = 0; p < 4; ++p) {
    isBot[p] = (p < playerCount && bots) ? bots[p] : (p > 0);
    handCount[p] = 0;
  }
  for (int k = 0; k < dealN; ++k)
    for (int p = 0; p < playerCount; ++p) hands[p][handCount[p]++] = deck[--deckCount];

  // First non-8 card to discard
  int idx = deckCount - 1;
  for (int i = deckCount - 1; i >= 0; --i) {
    if (deck[i].rank != 8) {
      idx = i;
      break;
    }
  }
  PlayingCard top = deck[idx];
  deck[idx] = deck[--deckCount];
  discard[discardCount++] = top;
  activeSuit = top.suit;
  snprintf(lastAction, sizeof(lastAction), "Match suit (%s) or rank. 8s are Wild!", suitName(activeSuit));
}

PlayingCard CrazyEightsGame::topDiscard() const {
  return discardCount > 0 ? discard[discardCount - 1] : PlayingCard{0, 1};
}

bool CrazyEightsGame::canPlay(int player, int handIdx) const {
  if (isOver() || player != turn || handIdx < 0 || handIdx >= handCount[player]) return false;
  const PlayingCard &c = hands[player][handIdx];
  if (c.rank == 8) return true;
  if (c.suit == activeSuit) return true;
  if (c.rank == topDiscard().rank) return true;
  return false;
}

bool CrazyEightsGame::play(int handIdx, uint8_t chosenSuit) {
  if (!canPlay(turn, handIdx)) return false;
  int p = turn;
  PlayingCard c = hands[p][handIdx];
  for (int i = handIdx; i + 1 < handCount[p]; ++i) hands[p][i] = hands[p][i + 1];
  --handCount[p];
  if (discardCount < 52) discard[discardCount++] = c;
  activeSuit = (c.rank == 8) ? (uint8_t)(chosenSuit & 3) : c.suit;

  char cs[6];
  formatCard(c, cs);
  if (handCount[p] == 0) {
    winner = (int8_t)p;
    snprintf(lastAction, sizeof(lastAction), "P%d played %s and WINS!", p + 1, cs);
    return true;
  }
  if (c.rank == 8) snprintf(lastAction, sizeof(lastAction), "P%d played Crazy 8 -> %s!", p + 1, suitName(activeSuit));
  else snprintf(lastAction, sizeof(lastAction), "P%d played %s", p + 1, cs);
  turn = (int8_t)((turn + 1) % playerCount);
  return true;
}

bool CrazyEightsGame::drawCard() {
  if (isOver()) return false;
  if (deckCount == 0 && discardCount > 1) {
    PlayingCard top = discard[discardCount - 1];
    int n = discardCount - 1;
    for (int i = 0; i < n; ++i) deck[deckCount++] = discard[i];
    discard[0] = top;
    discardCount = 1;
    for (int i = deckCount - 1; i > 0; --i) {
      int j = (int)(xorshift(rng) % (uint32_t)(i + 1));
      PlayingCard t = deck[i];
      deck[i] = deck[j];
      deck[j] = t;
    }
  }
  int p = turn;
  if (deckCount == 0 || handCount[p] >= 32) {
    snprintf(lastAction, sizeof(lastAction), "P%d passed (no cards)", p + 1);
    turn = (int8_t)((turn + 1) % playerCount);
    return false;
  }
  hands[p][handCount[p]++] = deck[--deckCount];
  snprintf(lastAction, sizeof(lastAction), "P%d drew a card", p + 1);
  if (!canPlay(p, handCount[p] - 1)) {
    turn = (int8_t)((turn + 1) % playerCount);
  }
  return true;
}

void CrazyEightsGame::stepBot() {
  if (isOver() || !isBot[turn]) return;
  int p = turn;
  int nonEight = -1, eightIdx = -1;
  for (int i = 0; i < handCount[p]; ++i) {
    if (!canPlay(p, i)) continue;
    if (hands[p][i].rank == 8) eightIdx = i;
    else if (nonEight < 0) nonEight = i;
  }
  if (nonEight >= 0) {
    play(nonEight, activeSuit);
    return;
  }
  if (eightIdx >= 0) {
    int sc[4] = {0, 0, 0, 0};
    for (int i = 0; i < handCount[p]; ++i)
      if (i != eightIdx) ++sc[hands[p][i].suit & 3];
    uint8_t best = 0;
    for (uint8_t s = 1; s < 4; ++s)
      if (sc[s] > sc[best]) best = s;
    play(eightIdx, best);
    return;
  }
  drawCard();
  if (!isOver() && turn == p && canPlay(p, handCount[p] - 1)) {
    play(handCount[p] - 1, activeSuit);
  }
}

// ================================================================== 4. 5-Card Draw Poker
void VideoPokerGame::init(uint32_t seed) {
  rng = seed ? seed : 0x77777777u;
  chips = 200;
  bet = 10;
  phase = PokerPhase::Ready;
  lastPayout = 0;
  strlcpy(lastHand, "Tap Deal to start!", sizeof(lastHand));
  for (int i = 0; i < 5; ++i) {
    hand[i] = {(uint8_t)(i & 3), (uint8_t)(10 + (i % 4))};
    hold[i] = false;
  }
}

bool VideoPokerGame::deal() {
  if (phase == PokerPhase::Drawn) return false;
  if (chips < bet) chips = 200;
  chips -= bet;
  buildShuffledDeck(deck, rng);
  deckTop = 0;
  for (int i = 0; i < 5; ++i) {
    hand[i] = deck[deckTop++];
    hold[i] = false;
  }
  phase = PokerPhase::Drawn;
  lastPayout = 0;
  strlcpy(lastHand, "Tap cards to HOLD, then Draw", sizeof(lastHand));
  return true;
}

void VideoPokerGame::toggleHold(int idx) {
  if (phase != PokerPhase::Drawn || idx < 0 || idx >= 5) return;
  hold[idx] = !hold[idx];
}

int VideoPokerGame::evaluateHand(const PlayingCard h[5], const char **nameOut) {
  int rankCnt[15] = {0};
  int suitCnt[4] = {0};
  for (int i = 0; i < 5; ++i) {
    int r = h[i].rank;
    ++rankCnt[r];
    if (r == 1) ++rankCnt[14];
    ++suitCnt[h[i].suit & 3];
  }
  bool flush = false;
  for (int s = 0; s < 4; ++s)
    if (suitCnt[s] == 5) flush = true;

  bool straight = false;
  bool royal = false;
  for (int start = 1; start <= 10; ++start) {
    bool ok = true;
    for (int k = 0; k < 5; ++k)
      if (rankCnt[start + k] != 1) ok = false;
    if (ok) {
      straight = true;
      if (start == 10) royal = true;
      break;
    }
  }

  int quads = 0, trips = 0, pairs = 0, highPair = 0;
  for (int r = 1; r <= 13; ++r) {
    if (rankCnt[r] == 4) ++quads;
    else if (rankCnt[r] == 3) ++trips;
    else if (rankCnt[r] == 2) {
      ++pairs;
      if (r == 1 || r >= 11) highPair = 1;
    }
  }

  if (royal && flush) {
    if (nameOut) *nameOut = "Royal Flush! (250x)";
    return 250;
  }
  if (straight && flush) {
    if (nameOut) *nameOut = "Straight Flush! (50x)";
    return 50;
  }
  if (quads) {
    if (nameOut) *nameOut = "Four of a Kind! (25x)";
    return 25;
  }
  if (trips && pairs) {
    if (nameOut) *nameOut = "Full House! (9x)";
    return 9;
  }
  if (flush) {
    if (nameOut) *nameOut = "Flush! (6x)";
    return 6;
  }
  if (straight) {
    if (nameOut) *nameOut = "Straight! (4x)";
    return 4;
  }
  if (trips) {
    if (nameOut) *nameOut = "Three of a Kind! (3x)";
    return 3;
  }
  if (pairs == 2) {
    if (nameOut) *nameOut = "Two Pair! (2x)";
    return 2;
  }
  if (pairs == 1 && highPair) {
    if (nameOut) *nameOut = "Jacks or Better! (1x)";
    return 1;
  }
  if (nameOut) *nameOut = "No Winning Hand";
  return 0;
}

int32_t VideoPokerGame::draw() {
  if (phase != PokerPhase::Drawn) return 0;
  for (int i = 0; i < 5; ++i) {
    if (!hold[i] && deckTop < 52) hand[i] = deck[deckTop++];
  }
  const char *name = "";
  int mult = evaluateHand(hand, &name);
  lastPayout = bet * mult;
  chips += lastPayout;
  strlcpy(lastHand, name, sizeof(lastHand));
  phase = PokerPhase::Ready;
  return lastPayout;
}

// ================================================================== 5. War
void WarGame::reset(uint32_t seed) {
  rng = seed ? seed : 0x11223344u;
  PlayingCard deck[52];
  buildShuffledDeck(deck, rng);
  n1 = n2 = 26;
  for (int i = 0; i < 26; ++i) {
    p1[i] = deck[i];
    p2[i] = deck[26 + i];
  }
  hasCards = false;
  lastWasWar = false;
  winner = 0;
  rounds = 0;
  strlcpy(status, "Tap Flip to battle!", sizeof(status));
}

void WarGame::flipRound() {
  if (isOver()) return;
  if (n1 == 0) {
    winner = 2;
    return;
  }
  if (n2 == 0) {
    winner = 1;
    return;
  }

  PlayingCard pot[52];
  int potN = 0;
  lastWasWar = false;
  ++rounds;

  auto popFront = [](PlayingCard arr[52], uint8_t &n) -> PlayingCard {
    PlayingCard c = arr[0];
    for (int i = 0; i + 1 < n; ++i) arr[i] = arr[i + 1];
    --n;
    return c;
  };
  auto pushBack = [](PlayingCard arr[52], uint8_t &n, PlayingCard c) {
    if (n < 52) arr[n++] = c;
  };

  while (true) {
    if (n1 == 0) {
      winner = 2;
      strlcpy(status, "P2 wins the War!", sizeof(status));
      return;
    }
    if (n2 == 0) {
      winner = 1;
      strlcpy(status, "You win the War!", sizeof(status));
      return;
    }
    PlayingCard c1 = popFront(p1, n1);
    PlayingCard c2 = popFront(p2, n2);
    last1 = c1;
    last2 = c2;
    hasCards = true;
    if (potN < 52) pot[potN++] = c1;
    if (potN < 52) pot[potN++] = c2;

    int v1 = cardStrengthAceHigh(c1);
    int v2 = cardStrengthAceHigh(c2);
    if (v1 > v2) {
      for (int i = 0; i < potN; ++i) pushBack(p1, n1, pot[i]);
      snprintf(status, sizeof(status), "%sYou win %d cards!", lastWasWar ? "WAR! " : "", potN);
      break;
    } else if (v2 > v1) {
      for (int i = 0; i < potN; ++i) pushBack(p2, n2, pot[i]);
      snprintf(status, sizeof(status), "%sCPU wins %d cards!", lastWasWar ? "WAR! " : "", potN);
      break;
    } else {
      // WAR! Put up to 3 face-down cards from each player (keeping at least 1 for showdown)
      lastWasWar = true;
      for (int k = 0; k < 3; ++k) {
        if (n1 > 1 && potN < 52) pot[potN++] = popFront(p1, n1);
        if (n2 > 1 && potN < 52) pot[potN++] = popFront(p2, n2);
      }
      if (n1 == 0 || n2 == 0) {
        winner = n1 > 0 ? 1 : 2;
        snprintf(status, sizeof(status), "%s wins the War!", winner == 1 ? "You" : "CPU");
        return;
      }
    }
  }
  if (n1 == 0) winner = 2;
  else if (n2 == 0) winner = 1;
}

// ================================================================== 6. Higher or Lower
void HiLoGame::reset(uint32_t seed) {
  rng = seed ? seed : 0x65432109u;
  buildShuffledDeck(deck, rng);
  deckTop = 0;
  current = deck[deckTop++];
  hasPrev = false;
  streak = 0;
  over = false;
  strlcpy(status, "Will the next card be Higher or Lower?", sizeof(status));
}

bool HiLoGame::guess(bool guessHigher) {
  if (over) return false;
  if (deckTop >= 52) {
    buildShuffledDeck(deck, rng);
    deckTop = 0;
  }
  previous = current;
  hasPrev = true;
  current = deck[deckTop++];
  int vPrev = cardStrengthAceHigh(previous);
  int vCur = cardStrengthAceHigh(current);
  if (vCur == vPrev) {
    strlcpy(status, "Tie! Streak safe - keep going!", sizeof(status));
    return true;
  }
  bool ok = guessHigher ? (vCur > vPrev) : (vCur < vPrev);
  if (ok) {
    ++streak;
    if (streak > bestStreak) bestStreak = streak;
    snprintf(status, sizeof(status), "Correct! Streak: %d", streak);
    return true;
  }
  over = true;
  snprintf(status, sizeof(status), "Wrong! Final streak: %d", streak);
  return false;
}

// ================================================================== 7. Peg Solitaire
void PegSolitaireGame::reset() {
  for (int r = 0; r < 7; ++r) {
    for (int c = 0; c < 7; ++c) {
      bool corner = (r < 2 || r > 4) && (c < 2 || c > 4);
      cell[r][c] = corner ? -1 : 1;
    }
  }
  cell[3][3] = 0; // Center hole starts empty
  pegsLeft = 32;
  over = false;
  won = false;
}

bool PegSolitaireGame::canJump(int fr, int fc, int tr, int tc) const {
  if (fr < 0 || fr >= 7 || fc < 0 || fc >= 7 || tr < 0 || tr >= 7 || tc < 0 || tc >= 7) return false;
  if (cell[fr][fc] != 1 || cell[tr][tc] != 0) return false;
  int dr = tr - fr, dc = tc - fc;
  if (!((dr == 0 && (dc == 2 || dc == -2)) || (dc == 0 && (dr == 2 || dr == -2)))) return false;
  int mr = (fr + tr) / 2, mc = (fc + tc) / 2;
  return cell[mr][mc] == 1;
}

bool PegSolitaireGame::hasAnyMove() const {
  static constexpr int8_t kD[4][2] = {{-2, 0}, {2, 0}, {0, -2}, {0, 2}};
  for (int r = 0; r < 7; ++r)
    for (int c = 0; c < 7; ++c)
      if (cell[r][c] == 1)
        for (int d = 0; d < 4; ++d)
          if (canJump(r, c, r + kD[d][0], c + kD[d][1])) return true;
  return false;
}

bool PegSolitaireGame::jump(int fr, int fc, int tr, int tc) {
  if (!canJump(fr, fc, tr, tc)) return false;
  cell[fr][fc] = 0;
  cell[(fr + tr) / 2][(fc + tc) / 2] = 0;
  cell[tr][tc] = 1;
  --pegsLeft;
  if (!hasAnyMove()) {
    over = true;
    won = (pegsLeft == 1);
  }
  return true;
}

// ================================================================== 8. Lights Out
void LightsOutGame::reset(uint8_t lvl, uint32_t seed) {
  memset(cell, 0, sizeof(cell));
  level = lvl < 1 ? 1 : lvl;
  rng = seed ? seed : 0x10101010u;
  // Generate guaranteed-solvable board by applying random presses from all-off
  int presses = 4 + (level > 12 ? 12 : level);
  for (int i = 0; i < presses; ++i) {
    int r = (int)(xorshift(rng) % 5);
    int c = (int)(xorshift(rng) % 5);
    press(r, c);
  }
  // Ensure at least 1 light is on
  bool any = false;
  for (int r = 0; r < 5; ++r)
    for (int c = 0; c < 5; ++c)
      if (cell[r][c]) any = true;
  if (!any) press(2, 2);
  moves = 0;
  solved = false;
}

void LightsOutGame::press(int r, int c) {
  if (r < 0 || r >= 5 || c < 0 || c >= 5) return;
  static constexpr int8_t kD[5][2] = {{0, 0}, {-1, 0}, {1, 0}, {0, -1}, {0, 1}};
  for (int d = 0; d < 5; ++d) {
    int nr = r + kD[d][0], nc = c + kD[d][1];
    if (nr >= 0 && nr < 5 && nc >= 0 && nc < 5) cell[nr][nc] ^= 1;
  }
  ++moves;
  bool any = false;
  for (int i = 0; i < 5; ++i)
    for (int j = 0; j < 5; ++j)
      if (cell[i][j]) any = true;
  solved = !any;
}

// ================================================================== 9. Mastermind
void MastermindGame::reset(uint32_t seed) {
  uint32_t rng = seed ? seed : 0x5EC4E711u;
  for (int i = 0; i < kCols; ++i) secret[i] = (uint8_t)(xorshift(rng) % kColors);
  memset(guess, 0, sizeof(guess));
  memset(exact, 0, sizeof(exact));
  memset(partial, 0, sizeof(partial));
  row = 0;
  status = 0;
}

bool MastermindGame::submit(const uint8_t code[kCols]) {
  if (isOver() || row >= kMaxRows) return false;
  uint8_t secUsed[kCols] = {0}, gUsed[kCols] = {0};
  uint8_t ex = 0, pa = 0;
  for (int i = 0; i < kCols; ++i) {
    guess[row][i] = code[i] % kColors;
    if (guess[row][i] == secret[i]) {
      ++ex;
      secUsed[i] = gUsed[i] = 1;
    }
  }
  for (int i = 0; i < kCols; ++i) {
    if (gUsed[i]) continue;
    for (int j = 0; j < kCols; ++j) {
      if (!secUsed[j] && guess[row][i] == secret[j]) {
        ++pa;
        secUsed[j] = 1;
        break;
      }
    }
  }
  exact[row] = ex;
  partial[row] = pa;
  ++row;
  if (ex == kCols) status = 1;
  else if (row >= kMaxRows) status = -1;
  return true;
}

} // namespace oslogic
