// Pure FIDE Chess engine + Chess.com-style dual clock + alpha-beta AI.
// Zero heap allocation, C++17, no exceptions/RTTI.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace oslogic {

enum ChessPiece : int8_t {
  CP_NONE = 0,
  CP_WP = 1, CP_WN = 2, CP_WB = 3, CP_WR = 4, CP_WQ = 5, CP_WK = 6,
  CP_BP = -1, CP_BN = -2, CP_BB = -3, CP_BR = -4, CP_BQ = -5, CP_BK = -6,
};

enum ChessCastle : uint8_t {
  CC_WK = 1 << 0,
  CC_WQ = 1 << 1,
  CC_BK = 1 << 2,
  CC_BQ = 1 << 3,
};

enum ChessMoveFlag : uint8_t {
  CMF_NONE = 0,
  CMF_CAPTURE = 1 << 0,
  CMF_EP = 1 << 1,
  CMF_CASTLE_K = 1 << 2,
  CMF_CASTLE_Q = 1 << 3,
  CMF_DOUBLE_PUSH = 1 << 4,
};

enum class ChessStatus : uint8_t {
  Playing = 0,
  CheckmateWhiteWon,
  CheckmateBlackWon,
  Stalemate,
  Draw50Move,
  DrawInsufficient,
  DrawRepetition,
  TimeoutWhiteWon,
  TimeoutBlackWon,
  TimeoutDraw,
  ResignWhiteWon,
  ResignBlackWon,
  DrawAgreed,
};

struct ChessMove {
  int8_t from = -1;
  int8_t to = -1;
  int8_t promo = 0; // 0 or 2=N, 3=B, 4=R, 5=Q (unsigned piece type)
  uint8_t flags = 0;
};

struct ChessTimePreset {
  const char *category; // "Bullet", "Blitz", "Rapid", "Custom"
  const char *label;    // e.g. "3 | 2"
  int32_t baseSec;      // 0 = unlimited (no timer)
  int32_t incSec;       // increment per move in seconds
};

constexpr int kChessTimePresetCount = 11;
extern const ChessTimePreset kChessTimePresets[kChessTimePresetCount];

struct ChessClock {
  int32_t remainMs[2] = {-1, -1}; // [0]=White, [1]=Black, -1=unlimited
  int32_t incMs = 0;
  bool enabled = false;

  void configure(int32_t baseSec, int32_t incSec);
  // Tick active side (side: +1 White, -1 Black). Returns true if active side flagged (hit 0).
  bool tick(int8_t side, uint32_t dtMs);
  // Add increment to side that just moved.
  void addIncrement(int8_t side);
  int32_t forSide(int8_t side) const { return remainMs[side > 0 ? 0 : 1]; }
  static void format(int32_t ms, char *out, size_t cap);
};

struct ChessGame {
  int8_t sq[64] = {0};       // row 0 = rank 8 (Black), row 7 = rank 1 (White)
  int8_t side = 1;           // +1 White, -1 Black
  uint8_t castle = 0x0F;
  int8_t epSq = -1;
  uint16_t halfmove = 0;
  uint16_t fullmove = 1;
  int8_t lastFrom = -1;
  int8_t lastTo = -1;
  ChessStatus status = ChessStatus::Playing;
  uint64_t hashHistory[256] = {0};
  uint16_t hashCount = 0;

  void reset();
  // Load a standard FEN string (for testing & setups). Returns true if valid.
  bool loadFen(const char *fen);

  static inline int sqOf(int r, int c) { return r * 8 + c; }
  static inline int rowOf(int s) { return s >> 3; }
  static inline int colOf(int s) { return s & 7; }
  static inline int pieceType(int8_t p) { return p < 0 ? -p : p; }
  static inline int pieceColor(int8_t p) { return p > 0 ? 1 : (p < 0 ? -1 : 0); }

  int kingSquare(int8_t color) const;
  bool isSquareAttacked(int s, int8_t byColor) const;
  bool inCheck(int8_t color) const;

  // Generates strictly LEGAL moves only (never leaves own king in check).
  int legalMoves(ChessMove *out, int maxOut) const;
  int legalMovesFrom(int fromSq, ChessMove *out, int maxOut) const;

  // Returns true if (from, to) is a legal move (with optional promo; promo=0 checks any promotion).
  bool isLegalMove(int from, int to, int8_t promo = 0) const;
  bool needsPromotion(int from, int to) const;

  // Attempts to play (from, to, promo). Strictly blocks any illegal move (returns false, board unchanged).
  bool makeMove(int from, int to, int8_t promo = 5);

  // Handle clock timeout (checks insufficient mating material for opponent -> TimeoutDraw).
  void flagTimeout(int8_t timedOutSide);
  void resign(int8_t resigningSide);
  void agreeDraw();

  bool hasInsufficientMaterial() const;
  bool sideHasMatingMaterial(int8_t color) const;
  uint64_t positionHash() const;

  // Material difference: positive = White ahead, negative = Black ahead (P=1, N/B=3, R=5, Q=9).
  int materialBalance() const;
  bool isOver() const { return status != ChessStatus::Playing; }

  // Choose an AI move calibrated to targetElo (200, 500, 750, 1000).
  bool chooseAiMove(int targetElo, uint32_t rngSeed, ChessMove &out) const;
};

} // namespace oslogic
