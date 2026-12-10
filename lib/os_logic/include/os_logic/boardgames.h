// Pure engines for 15 classic board & puzzle games:
// Checkers, Connect Four, Othello, Mancala, Gomoku, Tic-Tac-Toe,
// Dots & Boxes, Nine Men's Morris, Snakes & Ladders, Battleship, Minesweeper, Memory Match,
// Peg Solitaire, Lights Out, Mastermind.
#pragma once
#include <stdint.h>

namespace oslogic {

// ------------------------------------------------------------------ 1. Checkers (Draughts)
struct CheckersMove {
  int8_t fromR = -1, fromC = -1;
  int8_t toR = -1, toC = -1;
  int8_t capR = -1, capC = -1; // >=0 if jump capture
};

struct CheckersGame {
  // 0=empty, 1=Red man (moves up), 2=Red king, -1=Black man (moves down), -2=Black king
  int8_t cell[8][8] = {{0}};
  int8_t turn = 1; // +1 Red, -1 Black
  int8_t chainR = -1, chainC = -1; // forced multi-jump piece, or -1
  int8_t winner = 0;               // 0=playing, +1=Red, -1=Black

  void reset();
  bool isOver() const { return winner != 0; }
  int legalMoves(CheckersMove *out, int maxOut) const;
  int legalMovesFrom(int r, int c, CheckersMove *out, int maxOut) const;
  bool makeMove(int fr, int fc, int tr, int tc);
  bool chooseAiMove(uint32_t rngSeed, CheckersMove &out) const;
};

// ------------------------------------------------------------------ 2. Connect Four
struct Connect4Game {
  int8_t cell[6][7] = {{0}}; // 0=empty, 1=Red, -1=Yellow
  int8_t turn = 1;
  int8_t winner = 0; // 0=playing, 1=Red, -1=Yellow, 2=Draw
  int8_t winR[4] = {-1, -1, -1, -1};
  int8_t winC[4] = {-1, -1, -1, -1};

  void reset();
  bool isOver() const { return winner != 0; }
  bool canDrop(int col) const { return !isOver() && col >= 0 && col < 7 && cell[0][col] == 0; }
  int drop(int col); // returns landing row 0..5, or -1 if illegal
  int chooseAiCol(uint32_t rngSeed) const;
};

// ------------------------------------------------------------------ 3. Othello / Reversi
struct OthelloGame {
  int8_t cell[8][8] = {{0}}; // 0=empty, 1=Black (goes first), -1=White
  int8_t turn = 1;
  bool over = false;
  int8_t winner = 0; // 1=Black, -1=White, 2=Draw
  bool lastPassed = false;

  void reset();
  bool isOver() const { return over; }
  int countFlips(int r, int c, int8_t player) const;
  bool canPlay(int r, int c) const { return !over && countFlips(r, c, turn) > 0; }
  bool hasAnyMove(int8_t player) const;
  bool play(int r, int c);
  void counts(int &blackOut, int &whiteOut) const;
  bool chooseAiMove(int &outR, int &outC) const;
};

// ------------------------------------------------------------------ 4. Mancala (Kalah)
struct MancalaGame {
  // P1 pits: 0..5, P1 store: 6; P2 pits: 7..12, P2 store: 13
  uint8_t pits[14] = {0};
  int8_t turn = 0; // 0 = P1 (bottom), 1 = P2 (top)
  bool over = false;
  int8_t winner = -1; // 0=P1, 1=P2, 2=Draw
  bool extraTurn = false;

  void reset();
  bool isOver() const { return over; }
  bool canSow(int pit) const;
  bool sow(int pit);
  int chooseAiPit() const;
};

// ------------------------------------------------------------------ 5. Gomoku (11x11 Five in a Row)
struct GomokuGame {
  static constexpr int kN = 11;
  int8_t cell[kN][kN] = {{0}}; // 0=empty, 1=Black, -1=White
  int8_t turn = 1;
  int8_t winner = 0; // 0=playing, 1=Black, -1=White, 2=Draw
  int8_t lastR = -1, lastC = -1;
  int8_t winR[5] = {-1, -1, -1, -1, -1};
  int8_t winC[5] = {-1, -1, -1, -1, -1};

  void reset();
  bool isOver() const { return winner != 0; }
  bool play(int r, int c);
  bool chooseAiMove(uint32_t rngSeed, int &outR, int &outC) const;
};

// ------------------------------------------------------------------ 6. Tic-Tac-Toe
struct TicTacToeGame {
  int8_t cell[9] = {0}; // 0=empty, 1=X, -1=O
  int8_t turn = 1;
  int8_t winner = 0; // 0=playing, 1=X, -1=O, 2=Draw
  int8_t winLine[3] = {-1, -1, -1};

  void reset();
  bool isOver() const { return winner != 0; }
  bool play(int idx);
  int chooseAiMove(bool unbeatable, uint32_t rngSeed) const;
};

// ------------------------------------------------------------------ 7. Dots & Boxes (4x4 boxes)
struct DotsBoxesGame {
  static constexpr int kBoxes = 4; // 5x5 dots
  uint8_t hEdge[5][4] = {{0}};     // 0=none, 1=P1, 2=P2
  uint8_t vEdge[4][5] = {{0}};
  uint8_t box[4][4] = {{0}};       // 0=none, 1=P1, 2=P2
  int8_t turn = 1;                 // 1 or 2
  uint8_t score[2] = {0, 0};
  int8_t winner = 0;               // 0=playing, 1=P1, 2=P2, 3=Draw

  void reset();
  bool isOver() const { return winner != 0; }
  // horiz=true: (r in 0..4, c in 0..3). horiz=false: (r in 0..3, c in 0..4).
  // Returns boxes completed (0..2), or -1 if illegal.
  int claimEdge(bool horiz, int r, int c);
  bool chooseAiEdge(uint32_t rngSeed, bool &outHoriz, int &outR, int &outC) const;
};

// ------------------------------------------------------------------ 8. Nine Men's Morris (24 nodes)
struct MorrisGame {
  // 24 nodes: 0..7 outer ring, 8..15 middle ring, 16..23 inner ring (clockwise from top-left)
  int8_t node[24] = {0}; // 0=empty, 1=P1 (White), -1=P2 (Black)
  int8_t toPlace[2] = {9, 9};
  int8_t turn = 1;
  bool mustRemove = false;
  int8_t winner = 0; // 0=playing, 1=P1, -1=P2

  void reset();
  bool isOver() const { return winner != 0; }
  int countPieces(int8_t player) const;
  bool isInMill(int pos, int8_t player) const;
  bool canFly(int8_t player) const { return toPlace[player > 0 ? 0 : 1] == 0 && countPieces(player) == 3; }
  static bool areAdjacent(int a, int b);
  bool canRemove(int pos) const;
  bool place(int pos);
  bool slide(int from, int to);
  bool removePiece(int pos);
  bool hasAnyMove(int8_t player) const;
  // Executes one AI step (place, slide, or remove)
  bool stepAi(uint32_t rngSeed);

  // Normalized 7x7 grid coordinates (0..6, 0..6) for rendering the 24 nodes
  static void nodeGridCoord(int pos, int &outR, int &outC);
};

// ------------------------------------------------------------------ 9. Snakes & Ladders (1..100)
struct SnakeLadderJump {
  uint8_t from;
  uint8_t to;
};

struct SnakesLaddersGame {
  static constexpr int kJumpCount = 16;
  static const SnakeLadderJump kJumps[kJumpCount];

  int8_t playerCount = 2;
  bool isBot[4] = {false, true, false, false};
  uint8_t pos[4] = {1, 1, 1, 1}; // 1..100
  int8_t turn = 0;
  int8_t lastDice = 0;
  int8_t winner = -1;
  uint32_t rng = 1;
  char lastAction[64] = {0};

  void reset(int players, const bool bots[4], uint32_t seed);
  bool isOver() const { return winner >= 0; }
  int rollAndMove(int forcedDice = 0);
  static void cellToRowCol(int cell1to100, int &outR, int &outC);
};

// ------------------------------------------------------------------ 10. Battleship (8x8)
struct BattleshipGame {
  static constexpr int kN = 8;
  static constexpr int kShipCount = 5;
  static constexpr uint8_t kShipLens[kShipCount] = {4, 3, 3, 2, 2};

  // shipId: 0=water, 1..5=ship index
  uint8_t playerShip[kN][kN] = {{0}};
  uint8_t enemyShip[kN][kN] = {{0}};
  // shot: 0=unknown, 1=miss, 2=hit
  uint8_t shotsOnEnemy[kN][kN] = {{0}};
  uint8_t shotsOnPlayer[kN][kN] = {{0}};
  int8_t winner = 0; // 0=playing, 1=Player, -1=AI
  uint32_t rng = 1;

  void reset(uint32_t seed);
  void randomizePlayerFleet(uint32_t seed);
  bool isOver() const { return winner != 0; }
  // Fire at enemy cell. Returns: -1=already shot/over, 0=miss, 1=hit, 2=hit & sunk
  int playerFire(int r, int c);
  // AI fires at player board. Returns hit/miss/sunk (0/1/2) and writes target (outR, outC).
  int enemyFire(int &outR, int &outC);
  int shipsRemaining(bool enemy) const;
  bool isShipSunk(bool enemy, uint8_t shipId) const;

private:
  uint32_t nextRand();
  void placeRandomFleet(uint8_t grid[kN][kN]);
};

// ------------------------------------------------------------------ 11. Minesweeper
struct MinesweeperGame {
  static constexpr int kMaxN = 10;
  int8_t rows = 9, cols = 9;
  int8_t mineCount = 12;
  bool minesPlaced = false;
  uint8_t mine[kMaxN][kMaxN] = {{0}};
  uint8_t adj[kMaxN][kMaxN] = {{0}};
  uint8_t state[kMaxN][kMaxN] = {{0}}; // 0=hidden, 1=revealed, 2=flagged
  int8_t status = 0;                   // 0=playing, 1=won, -1=lost
  uint32_t rng = 1;

  void reset(int r, int c, int mines, uint32_t seed);
  bool isOver() const { return status != 0; }
  bool reveal(int r, int c);
  void toggleFlag(int r, int c);
  bool chord(int r, int c);
  int flagsPlaced() const;

private:
  void placeMinesAvoiding(int safeR, int safeC);
  void checkWin();
};

// ------------------------------------------------------------------ 12. Memory Match (Pairs)
struct MemoryGame {
  static constexpr int kMaxCards = 20;
  int8_t total = 16; // 16 (4x4) or 20 (4x5)
  uint8_t symbol[kMaxCards] = {0};
  uint8_t matched[kMaxCards] = {0};
  int8_t pick1 = -1;
  int8_t pick2 = -1;
  bool twoPlayer = false;
  int8_t turn = 0; // 0 or 1
  uint16_t moves = 0;
  uint8_t score[2] = {0, 0};
  bool over = false;

  void reset(int cardCount, bool is2P, uint32_t seed);
  bool isOver() const { return over; }
  // Flip a card. Returns: 0=ignored, 1=first card, 2=matched pair, -1=mismatch (call resolveMismatch after delay)
  int flip(int idx);
  void resolveMismatch();
};

// ------------------------------------------------------------------ 13. Peg Solitaire (33-hole English)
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

// ------------------------------------------------------------------ 14. Lights Out (5x5)
struct LightsOutGame {
  uint8_t cell[5][5] = {{0}}; // 0=off, 1=on
  uint16_t moves = 0;
  uint8_t level = 1;
  bool solved = false;
  uint32_t rng = 1;

  void reset(uint8_t lvl, uint32_t seed);
  void press(int r, int c);
};

// ------------------------------------------------------------------ 15. Mastermind (4 pegs, 6 colors, 8 rows)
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
