#include <string.h>
#include <unity.h>

#include "os_logic/boardgames.h"
#include "os_logic/cardgames.h"
#include "os_logic/chess.h"
#include "os_logic/ludo.h"
#include "os_logic/murlan.h"
#include "os_logic/unonomercy.h"

using namespace oslogic;

static int sq(const char *s) {
  int c = s[0] - 'a';
  int r = 8 - (s[1] - '0');
  return r * 8 + c;
}

static void test_chess_legal_and_illegal_moves() {
  ChessGame g;
  g.reset();
  ChessMove moves[64];
  TEST_ASSERT_EQUAL_INT(20, g.legalMoves(moves, 64));

  // Block moving opponent piece, moving onto own piece, illegal jump
  TEST_ASSERT_FALSE(g.makeMove(sq("e7"), sq("e5"))); // Black's turn? No, White's
  TEST_ASSERT_FALSE(g.makeMove(sq("a1"), sq("a3"))); // Blocked by pawn
  TEST_ASSERT_FALSE(g.makeMove(sq("e2"), sq("e5"))); // Pawn can't move 3

  // Fool's mate: 1. f3 e5 2. g4 Qh4#
  TEST_ASSERT_TRUE(g.makeMove(sq("f2"), sq("f3")));
  TEST_ASSERT_TRUE(g.makeMove(sq("e7"), sq("e5")));
  TEST_ASSERT_TRUE(g.makeMove(sq("g2"), sq("g4")));
  TEST_ASSERT_TRUE(g.makeMove(sq("d8"), sq("h4")));
  TEST_ASSERT_EQUAL_INT((int)ChessStatus::CheckmateBlackWon, (int)g.status);
  TEST_ASSERT_TRUE(g.inCheck(1));
  TEST_ASSERT_EQUAL_INT(0, g.legalMoves(moves, 64));
  // No moves allowed once game is over
  TEST_ASSERT_FALSE(g.makeMove(sq("e2"), sq("e3")));
}

static void test_chess_pins_castling_ep_promo() {
  ChessGame g;
  // Pin test: White King on e1, White Rook on e2, Black Rook on e8 -> Rook cannot move horizontally!
  TEST_ASSERT_TRUE(g.loadFen("4r2k/8/8/8/8/8/4R3/4K3 w - - 0 1"));
  TEST_ASSERT_FALSE(g.makeMove(sq("e2"), sq("d2"))); // Exposes king -> BLOCKED
  TEST_ASSERT_FALSE(g.makeMove(sq("e1"), sq("e2"))); // Own piece
  TEST_ASSERT_TRUE(g.isLegalMove(sq("e2"), sq("e5"))); // Along pin ray is legal
  TEST_ASSERT_TRUE(g.isLegalMove(sq("e2"), sq("e8"))); // Capturing pinner is legal

  // Castling blocked when passing through check (Black rook on f8 attacks f1)
  TEST_ASSERT_TRUE(g.loadFen("5r1k/8/8/8/8/8/8/R3K2R w KQ - 0 1"));
  TEST_ASSERT_FALSE(g.makeMove(sq("e1"), sq("g1"))); // f1 attacked -> O-O BLOCKED
  TEST_ASSERT_TRUE(g.makeMove(sq("e1"), sq("c1")));  // O-O-O legal!
  TEST_ASSERT_EQUAL_INT(CP_WR, g.sq[sq("d1")]);
  TEST_ASSERT_EQUAL_INT(CP_WK, g.sq[sq("c1")]);

  // En passant normal + horizontal pin edge case
  TEST_ASSERT_TRUE(g.loadFen("7k/8/8/3pP3/8/8/8/4K3 w - d6 0 1"));
  TEST_ASSERT_TRUE(g.makeMove(sq("e5"), sq("d6")));
  TEST_ASSERT_EQUAL_INT(CP_WP, g.sq[sq("d6")]);
  TEST_ASSERT_EQUAL_INT(CP_NONE, g.sq[sq("d5")]); // Captured pawn removed!

  // En passant horizontal pin: White King a5, White Pawn d5, Black Pawn e5, Black Rook h5 -> EP exposes king!
  TEST_ASSERT_TRUE(g.loadFen("7k/8/8/K2Pp2r/8/8/8/8 w - e6 0 1"));
  TEST_ASSERT_FALSE(g.makeMove(sq("d5"), sq("e6"))); // Strictly BLOCKED!

  // Promotion
  TEST_ASSERT_TRUE(g.loadFen("7k/P7/8/8/8/8/8/4K3 w - - 0 1"));
  TEST_ASSERT_TRUE(g.needsPromotion(sq("a7"), sq("a8")));
  TEST_ASSERT_TRUE(g.makeMove(sq("a7"), sq("a8"), 2)); // Underpromote to Knight
  TEST_ASSERT_EQUAL_INT(CP_WN, g.sq[sq("a8")]);

  // Stalemate
  TEST_ASSERT_TRUE(g.loadFen("7k/5Q2/6K1/8/8/8/8/8 b - - 0 1"));
  TEST_ASSERT_EQUAL_INT((int)ChessStatus::Stalemate, (int)g.status);

  // Insufficient material (K+B vs K)
  TEST_ASSERT_TRUE(g.loadFen("7k/8/8/8/8/8/2B5/4K3 w - - 0 1"));
  TEST_ASSERT_EQUAL_INT((int)ChessStatus::DrawInsufficient, (int)g.status);
}

static void test_chess_clock_and_ai() {
  ChessClock clk;
  clk.configure(180, 2); // 3 | 2 Blitz
  TEST_ASSERT_TRUE(clk.enabled);
  TEST_ASSERT_EQUAL_INT32(180000, clk.forSide(1));
  char buf[16];
  ChessClock::format(clk.forSide(1), buf, sizeof(buf));
  TEST_ASSERT_EQUAL_STRING("3:00", buf);

  TEST_ASSERT_FALSE(clk.tick(1, 165500)); // 14.5s left -> under 20s shows tenths
  ChessClock::format(clk.forSide(1), buf, sizeof(buf));
  TEST_ASSERT_EQUAL_STRING("0:14.5", buf);

  clk.addIncrement(1); // +2s -> 16.5s
  TEST_ASSERT_EQUAL_INT32(16500, clk.forSide(1));
  TEST_ASSERT_TRUE(clk.tick(1, 20000)); // Flags!
  TEST_ASSERT_EQUAL_INT32(0, clk.forSide(1));

  // Timeout with insufficient mating material -> Draw
  ChessGame g;
  TEST_ASSERT_TRUE(g.loadFen("7k/8/8/8/8/8/4Q3/4K3 w - - 0 1"));
  g.flagTimeout(1); // White flags, Black only has King -> Draw!
  TEST_ASSERT_EQUAL_INT((int)ChessStatus::TimeoutDraw, (int)g.status);

  // 1000 Elo AI finds mate in 1: White Queen f6 -> g7#
  TEST_ASSERT_TRUE(g.loadFen("6k1/8/5QK1/8/8/8/8/8 w - - 0 1"));
  ChessMove ai;
  TEST_ASSERT_TRUE(g.chooseAiMove(1000, 42, ai));
  TEST_ASSERT_TRUE(g.makeMove(ai.from, ai.to, ai.promo ? ai.promo : 5));
  TEST_ASSERT_EQUAL_INT((int)ChessStatus::CheckmateWhiteWon, (int)g.status);

  // All 4 Elo tiers (200, 500, 750, 1000) play legal moves cleanly
  const int elos[4] = {200, 500, 750, 1000};
  g.reset();
  for (int ply = 0; ply < 8 && !g.isOver(); ++ply) {
    ChessMove m;
    TEST_ASSERT_TRUE(g.chooseAiMove(elos[ply % 4], 100u + (uint32_t)ply, m));
    TEST_ASSERT_TRUE(g.makeMove(m.from, m.to, m.promo ? m.promo : 5));
  }
}

static void test_uno_no_mercy() {
  UnoNoMercyGame g;
  bool bots[4] = {false, false, false, false};
  g.reset(4, bots, 12345);

  // Setup stacking test: top discard Red 5, P0 has Red +2, P1 has Blue +4 and Red +2, P2 has Wild +10
  g.discard[0] = {UNO_RED, UK_5};
  g.discardCount = 1;
  g.activeColor = UNO_RED;
  g.turn = 0;
  g.handCount[0] = 2;
  g.hands[0][0] = {UNO_RED, UK_DRAW2};
  g.hands[0][1] = {UNO_GREEN, UK_3};

  g.handCount[1] = 3;
  g.hands[1][0] = {UNO_BLUE, UK_DRAW4};
  g.hands[1][1] = {UNO_RED, UK_DRAW2};
  g.hands[1][2] = {UNO_RED, UK_9};

  g.handCount[2] = 2;
  g.hands[2][0] = {UNO_WILD, UK_WILD_DRAW10};
  g.hands[2][1] = {UNO_YELLOW, UK_1};

  TEST_ASSERT_TRUE(g.playCard(0)); // P0 plays +2 -> stack=2
  TEST_ASSERT_EQUAL_UINT16(2, g.pendingDraw);
  TEST_ASSERT_EQUAL_INT8(1, g.turn);
  TEST_ASSERT_FALSE(g.canPlayCard(1, 2)); // Red 9 blocked during stack
  TEST_ASSERT_TRUE(g.canPlayCard(1, 0));  // Blue +4 allowed on +2!
  TEST_ASSERT_TRUE(g.playCard(0));        // P1 stacks +4 -> stack=6, minStack=4
  TEST_ASSERT_EQUAL_UINT16(6, g.pendingDraw);
  TEST_ASSERT_EQUAL_UINT8(4, g.minStackDraw);
  TEST_ASSERT_TRUE(g.playCard(0, UNO_GREEN)); // P2 stacks Wild +10 -> stack=16!
  TEST_ASSERT_EQUAL_UINT16(16, g.pendingDraw);
  TEST_ASSERT_EQUAL_INT8(3, g.turn);

  // Give P3 10 cards so taking +16 triggers 25-card Mercy Knockout!
  g.handCount[3] = 10;
  for (int i = 0; i < 10; ++i) g.hands[3][i] = {UNO_BLUE, UK_1};
  g.drawAction();
  TEST_ASSERT_TRUE(g.eliminated[3]);
  TEST_ASSERT_EQUAL_INT(3, g.aliveCount());

  // Test Skip Everyone + Discard All + 7 swap + 0 rotate
  g.turn = 0;
  g.activeColor = UNO_RED;
  g.discard[g.discardCount - 1] = {UNO_RED, UK_1};
  g.handCount[0] = 4;
  g.hands[0][0] = {UNO_RED, UK_SKIP_ALL};
  g.hands[0][1] = {UNO_RED, UK_DISCARD_ALL};
  g.hands[0][2] = {UNO_RED, UK_8};
  g.hands[0][3] = {UNO_BLUE, UK_7};
  TEST_ASSERT_TRUE(g.playCard(0)); // Skip Everyone -> still P0's turn!
  TEST_ASSERT_EQUAL_INT8(0, g.turn);
  TEST_ASSERT_TRUE(g.playCard(0)); // Discard All Red -> drops Red 8 too, only Blue 7 remains!
  TEST_ASSERT_EQUAL_UINT8(1, g.handCount[0]);
  TEST_ASSERT_EQUAL_UINT8(UK_7, g.hands[0][0].kind);

  // Full bot game terminates cleanly
  bool allBots[4] = {true, true, true, true};
  g.reset(4, allBots, 999);
  int steps = 0;
  while (!g.isOver() && steps < 1000) {
    g.stepBot();
    ++steps;
  }
  TEST_ASSERT_TRUE(g.isOver());
}

static void test_ludo() {
  LudoGame g;
  bool bots[4] = {false, false, false, false};
  g.reset(2, bots, 77); // Red (0) vs Yellow (2)
  TEST_ASSERT_EQUAL_INT8(0, g.turn);

  // Roll 4 with all tokens in yard -> no moves, auto advances to Yellow (2)
  TEST_ASSERT_EQUAL_INT(4, g.rollDice(4));
  TEST_ASSERT_EQUAL_INT8(2, g.turn);

  // Three 6s in a row forfeits turn!
  g.rollDice(6);
  TEST_ASSERT_TRUE(g.moveToken(0)); // enters at 0, bonus roll
  g.rollDice(6);
  TEST_ASSERT_TRUE(g.moveToken(0)); // moves to 6, bonus roll
  g.rollDice(6);                    // 3rd six -> forfeited to Red (0)!
  TEST_ASSERT_EQUAL_INT8(0, g.turn);

  // Capture test on non-safe square vs safe star
  g.pos[0][0] = 1;  // Red at global 1 (not safe)
  g.pos[2][0] = 24; // Yellow global = (26+24)%52 = 50 -> +3 = global 1!
  g.turn = 2;
  g.dice = 0;
  g.rollDice(3);
  TEST_ASSERT_TRUE(g.moveToken(0));
  TEST_ASSERT_EQUAL_INT8(-1, g.pos[0][0]); // Red captured back to yard!
  TEST_ASSERT_EQUAL_INT8(2, g.turn);       // Bonus roll!
}

static void test_classic_board_games() {
  // Checkers: mandatory jump
  CheckersGame ck;
  ck.reset();
  memset(ck.cell, 0, sizeof(ck.cell));
  ck.cell[5][2] = 1;
  ck.cell[4][3] = -1;
  ck.cell[5][6] = 1; // Non-jumping piece
  CheckersMove cm[16];
  int cn = ck.legalMoves(cm, 16);
  TEST_ASSERT_EQUAL_INT(1, cn); // ONLY the jump is legal!
  TEST_ASSERT_EQUAL_INT8(3, cm[0].toR);
  TEST_ASSERT_EQUAL_INT8(4, cm[0].toC);
  TEST_ASSERT_TRUE(ck.makeMove(5, 2, 3, 4));
  TEST_ASSERT_EQUAL_INT8(1, ck.winner); // Black has no pieces left

  // Connect Four: win + AI block
  Connect4Game c4;
  c4.reset();
  for (int i = 0; i < 3; ++i) {
    TEST_ASSERT_TRUE(c4.drop(3) >= 0);
    if (i < 2) TEST_ASSERT_TRUE(c4.drop(4) >= 0);
  }
  // Red has 3 stacked in col 3; Yellow AI MUST block col 3!
  TEST_ASSERT_EQUAL_INT(3, c4.chooseAiCol(7));
  TEST_ASSERT_TRUE(c4.drop(4) >= 0);
  TEST_ASSERT_TRUE(c4.drop(3) >= 0); // 4 vertical in col 3
  TEST_ASSERT_EQUAL_INT8(1, c4.winner);

  // Othello
  OthelloGame ot;
  ot.reset();
  TEST_ASSERT_TRUE(ot.play(2, 3));
  int b = 0, w = 0;
  ot.counts(b, w);
  TEST_ASSERT_EQUAL_INT(4, b);
  TEST_ASSERT_EQUAL_INT(1, w);

  // Mancala: pit 2 has 4 seeds -> lands in store 6 -> extra turn!
  MancalaGame mc;
  mc.reset();
  TEST_ASSERT_TRUE(mc.sow(2));
  TEST_ASSERT_TRUE(mc.extraTurn);
  TEST_ASSERT_EQUAL_INT8(0, mc.turn);
  TEST_ASSERT_EQUAL_UINT8(1, mc.pits[6]);

  // Gomoku: 5 in a row
  GomokuGame gm;
  gm.reset();
  for (int i = 0; i < 4; ++i) {
    TEST_ASSERT_TRUE(gm.play(5, 3 + i));
    TEST_ASSERT_TRUE(gm.play(6, 3 + i));
  }
  TEST_ASSERT_TRUE(gm.play(5, 7));
  TEST_ASSERT_EQUAL_INT8(1, gm.winner);

  // Tic-Tac-Toe unbeatable AI blocks immediate win
  TicTacToeGame ttt;
  ttt.reset();
  ttt.play(0); // X
  ttt.play(4); // O
  ttt.play(1); // X threatens 2!
  TEST_ASSERT_EQUAL_INT(2, ttt.chooseAiMove(true, 1));

  // Dots & Boxes: completing a box gives extra turn
  DotsBoxesGame db;
  db.reset();
  TEST_ASSERT_EQUAL_INT(0, db.claimEdge(true, 0, 0));
  TEST_ASSERT_EQUAL_INT(0, db.claimEdge(true, 1, 0));
  TEST_ASSERT_EQUAL_INT(0, db.claimEdge(false, 0, 0));
  int cur = db.turn;
  TEST_ASSERT_EQUAL_INT(1, db.claimEdge(false, 0, 1));
  TEST_ASSERT_EQUAL_INT(cur, db.turn); // Kept turn!

  // Nine Men's Morris: forming a mill sets mustRemove
  MorrisGame mm;
  mm.reset();
  TEST_ASSERT_TRUE(mm.place(0));
  TEST_ASSERT_TRUE(mm.place(8));
  TEST_ASSERT_TRUE(mm.place(1));
  TEST_ASSERT_TRUE(mm.place(9));
  TEST_ASSERT_TRUE(mm.place(2)); // Mill 0-1-2!
  TEST_ASSERT_TRUE(mm.mustRemove);
  TEST_ASSERT_TRUE(mm.removePiece(8));
  TEST_ASSERT_FALSE(mm.mustRemove);

  // Snakes & Ladders: ladder 4 -> 25
  SnakesLaddersGame sl;
  bool slBots[4] = {false, false, false, false};
  sl.reset(2, slBots, 5);
  sl.rollAndMove(3); // 1 + 3 = 4 -> ladder to 25!
  TEST_ASSERT_EQUAL_UINT8(25, sl.pos[0]);

  // Battleship
  BattleshipGame bs;
  bs.reset(42);
  TEST_ASSERT_EQUAL_INT(5, bs.shipsRemaining(true));
  int er = -1, ec = -1;
  TEST_ASSERT_TRUE(bs.enemyFire(er, ec) >= 0);

  // Minesweeper: first click always safe
  MinesweeperGame ms;
  ms.reset(9, 9, 12, 101);
  TEST_ASSERT_TRUE(ms.reveal(4, 4));
  TEST_ASSERT_EQUAL_INT8(0, ms.status); // Not lost on first click

  // Memory Match
  MemoryGame mem;
  mem.reset(16, false, 7);
  int matchIdx = -1;
  for (int i = 1; i < 16; ++i)
    if (mem.symbol[i] == mem.symbol[0]) matchIdx = i;
  TEST_ASSERT_TRUE(matchIdx > 0);
  TEST_ASSERT_EQUAL_INT(1, mem.flip(0));
  TEST_ASSERT_EQUAL_INT(2, mem.flip(matchIdx));
  TEST_ASSERT_EQUAL_UINT8(1, mem.score[0]);
}

static void test_card_and_extra_board_games() {
  // Blackjack
  BlackjackGame bj;
  bj.init(42);
  PlayingCard aceKing[2] = {{0, 1}, {1, 13}};
  TEST_ASSERT_EQUAL_INT(21, BlackjackGame::handValue(aceKing, 2));
  PlayingCard softBust[3] = {{0, 1}, {1, 9}, {2, 5}};
  TEST_ASSERT_EQUAL_INT(15, BlackjackGame::handValue(softBust, 3));
  TEST_ASSERT_TRUE(bj.deal());
  if (bj.phase == BlackjackPhase::PlayerTurn) TEST_ASSERT_TRUE(bj.stand());
  TEST_ASSERT_EQUAL_INT((int)BlackjackPhase::RoundOver, (int)bj.phase);

  // Klondike Solitaire
  SolitaireGame sol;
  sol.reset(123);
  TEST_ASSERT_EQUAL_UINT8(24, sol.stockCount);
  sol.drawStock();
  TEST_ASSERT_EQUAL_UINT8(23, sol.stockCount);
  TEST_ASSERT_EQUAL_UINT8(1, sol.wasteCount);

  // Crazy Eights (4 bots finish cleanly)
  CrazyEightsGame c8;
  bool c8Bots[4] = {true, true, true, true};
  c8.reset(4, c8Bots, 99);
  int steps = 0;
  while (!c8.isOver() && steps < 600) {
    c8.stepBot();
    ++steps;
  }
  TEST_ASSERT_TRUE(c8.isOver());

  // 5-Card Draw Poker hand evaluation
  PlayingCard rf[5] = {{0, 10}, {0, 11}, {0, 12}, {0, 13}, {0, 1}};
  const char *name = nullptr;
  TEST_ASSERT_EQUAL_INT(250, VideoPokerGame::evaluateHand(rf, &name));
  PlayingCard fh[5] = {{0, 7}, {1, 7}, {2, 7}, {0, 2}, {3, 2}};
  TEST_ASSERT_EQUAL_INT(9, VideoPokerGame::evaluateHand(fh, &name));

  // War
  WarGame war;
  war.reset(55);
  war.flipRound();
  TEST_ASSERT_TRUE(war.hasCards);
  TEST_ASSERT_EQUAL_INT(52, war.n1 + war.n2);

  // Higher or Lower
  HiLoGame hl;
  hl.reset(77);
  hl.current = {0, 2}; // 2 is lowest -> Higher is almost always safe (or tie)
  hl.deck[hl.deckTop] = {1, 13};
  TEST_ASSERT_TRUE(hl.guess(true));
  TEST_ASSERT_EQUAL_INT(1, hl.streak);

  // Peg Solitaire
  PegSolitaireGame peg;
  peg.reset();
  TEST_ASSERT_EQUAL_INT8(32, peg.pegsLeft);
  TEST_ASSERT_TRUE(peg.jump(1, 3, 3, 3));
  TEST_ASSERT_EQUAL_INT8(31, peg.pegsLeft);
  TEST_ASSERT_EQUAL_INT8(0, peg.cell[2][3]);

  // Lights Out
  LightsOutGame lo;
  lo.reset(1, 11);
  memset(lo.cell, 0, sizeof(lo.cell));
  lo.press(2, 2); // turns on cross of 5
  TEST_ASSERT_FALSE(lo.solved);
  lo.press(2, 2); // turns them all back off!
  TEST_ASSERT_TRUE(lo.solved);

  // Mastermind
  MastermindGame mm;
  mm.reset(8);
  mm.secret[0] = 0; mm.secret[1] = 1; mm.secret[2] = 2; mm.secret[3] = 3;
  uint8_t g1[4] = {0, 2, 1, 5};
  TEST_ASSERT_TRUE(mm.submit(g1));
  TEST_ASSERT_EQUAL_UINT8(1, mm.exact[0]);
  TEST_ASSERT_EQUAL_UINT8(2, mm.partial[0]);
  uint8_t g2[4] = {0, 1, 2, 3};
  TEST_ASSERT_TRUE(mm.submit(g2));
  TEST_ASSERT_EQUAL_INT8(1, mm.status);
}

static void test_murlan() {
  // 1. Combo detection & Illegal Move Stopper
  MurlanCard bj = {4, 16}, rj = {5, 17};
  MurlanCard pairJokers[2] = {bj, rj};
  TEST_ASSERT_EQUAL_UINT8(MC_INVALID, analyzeMurlanCombo(pairJokers, 2).kind); // Jokers can't pair!

  MurlanCard wrap[5] = {{0, 13}, {1, 14}, {2, 15}, {3, 3}, {0, 4}}; // K-A-2-3-4 illegal
  TEST_ASSERT_EQUAL_UINT8(MC_INVALID, analyzeMurlanCombo(wrap, 5).kind);

  MurlanCard stLow[5] = {{0, 14}, {1, 15}, {2, 3}, {3, 4}, {0, 5}}; // A-2-3-4-5
  MurlanCombo cLow = analyzeMurlanCombo(stLow, 5);
  TEST_ASSERT_EQUAL_UINT8(MC_STRAIGHT, cLow.kind);
  TEST_ASSERT_EQUAL_UINT8(5, cLow.highRank);

  MurlanCard st2[5] = {{0, 15}, {1, 3}, {2, 4}, {3, 5}, {0, 6}}; // 2-3-4-5-6
  MurlanCombo c2 = analyzeMurlanCombo(st2, 5);
  TEST_ASSERT_EQUAL_UINT8(MC_STRAIGHT, c2.kind);
  TEST_ASSERT_EQUAL_UINT8(6, c2.highRank);
  TEST_ASSERT_TRUE(murlanCanBeat(cLow, c2));
  TEST_ASSERT_FALSE(murlanCanBeat(c2, cLow));

  // Red Joker beats Black Joker beats 2, and BOMB beats Red Joker!
  MurlanCombo sTwo = {MC_SINGLE, 1, 15};
  MurlanCombo sBJ = {MC_SINGLE, 1, 16};
  MurlanCombo sRJ = {MC_SINGLE, 1, 17};
  MurlanCombo bomb4 = {MC_BOMB, 4, 4};
  MurlanCombo bomb9 = {MC_BOMB, 4, 9};
  TEST_ASSERT_TRUE(murlanCanBeat(sTwo, sBJ));
  TEST_ASSERT_TRUE(murlanCanBeat(sBJ, sRJ));
  TEST_ASSERT_TRUE(murlanCanBeat(sRJ, bomb4));   // Bomb beats Red Joker!
  TEST_ASSERT_FALSE(murlanCanBeat(bomb4, sRJ));  // Red Joker CANNOT beat a Bomb!
  TEST_ASSERT_TRUE(murlanCanBeat(bomb4, bomb9)); // Higher Bomb beats lower Bomb!
  TEST_ASSERT_FALSE(murlanCanBeat(bomb9, bomb4));

  // 2. Game state: 3S opening enforcement & illegal pass blocker
  MurlanGame g;
  bool bots[6] = {false, false, false, false, false, false};
  g.reset(4, bots, 123);
  int starter = g.turn;
  int idx3S = -1, idxOther = -1;
  for (int i = 0; i < g.handCount[starter]; ++i) {
    if (g.hands[starter][i].is3OfSpades()) idx3S = i;
    else if (idxOther < 0) idxOther = i;
  }
  TEST_ASSERT_TRUE(idx3S >= 0);
  char err[64] = {0};
  TEST_ASSERT_FALSE(g.pass(err, sizeof(err)));                       // Cannot pass on free lead!
  TEST_ASSERT_FALSE(g.playSelected(1u << idxOther, err, sizeof(err))); // Must include 3S!
  TEST_ASSERT_TRUE(g.playSelected(1u << idx3S, err, sizeof(err)));   // Legal 3S opening!

  // 3. Multi-player full bot games (2P, 4P, and 6P) terminate cleanly without deadlock
  bool allBots[6] = {true, true, true, true, true, true};
  int playerCounts[3] = {2, 4, 6};
  for (int k = 0; k < 3; ++k) {
    g.reset(playerCounts[k], allBots, 100u + (uint32_t)k * 77u);
    int steps = 0;
    while (!g.isOver() && steps < 1000) {
      g.stepBot();
      ++steps;
    }
    TEST_ASSERT_TRUE(g.isOver());
    TEST_ASSERT_EQUAL_INT8(playerCounts[k], g.finishCount);
  }
}

void runGamesTests() {
  RUN_TEST(test_chess_legal_and_illegal_moves);
  RUN_TEST(test_chess_pins_castling_ep_promo);
  RUN_TEST(test_chess_clock_and_ai);
  RUN_TEST(test_uno_no_mercy);
  RUN_TEST(test_ludo);
  RUN_TEST(test_murlan);
  RUN_TEST(test_classic_board_games);
  RUN_TEST(test_card_and_extra_board_games);
}
