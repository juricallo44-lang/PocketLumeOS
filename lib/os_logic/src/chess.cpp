#include "os_logic/chess.h"

#include <new>
#include <stdio.h>
#include <string.h>

namespace oslogic {

const ChessTimePreset kChessTimePresets[kChessTimePresetCount] = {
    {"Bullet", "1 min", 60, 0},
    {"Bullet", "1 | 1", 60, 1},
    {"Bullet", "2 | 1", 120, 1},
    {"Blitz", "3 min", 180, 0},
    {"Blitz", "3 | 2", 180, 2},
    {"Blitz", "5 min", 300, 0},
    {"Blitz", "5 | 3", 300, 3},
    {"Rapid", "10 min", 600, 0},
    {"Rapid", "15 | 10", 900, 10},
    {"Rapid", "30 min", 1800, 0},
    {"Unlimited", "No Timer", 0, 0},
};

void ChessClock::configure(int32_t baseSec, int32_t incSec) {
  if (baseSec <= 0) {
    enabled = false;
    remainMs[0] = remainMs[1] = -1;
    incMs = 0;
  } else {
    enabled = true;
    remainMs[0] = remainMs[1] = baseSec * 1000;
    incMs = incSec > 0 ? incSec * 1000 : 0;
  }
}

bool ChessClock::tick(int8_t side, uint32_t dtMs) {
  if (!enabled) return false;
  int idx = side > 0 ? 0 : 1;
  if (remainMs[idx] <= 0) return true;
  if (dtMs >= (uint32_t)remainMs[idx]) {
    remainMs[idx] = 0;
    return true;
  }
  remainMs[idx] -= (int32_t)dtMs;
  return false;
}

void ChessClock::addIncrement(int8_t side) {
  if (!enabled || incMs <= 0) return;
  int idx = side > 0 ? 0 : 1;
  if (remainMs[idx] > 0) remainMs[idx] += incMs;
}

void ChessClock::format(int32_t ms, char *out, size_t cap) {
  if (!out || cap == 0) return;
  if (ms < 0) {
    snprintf(out, cap, "--:--");
    return;
  }
  if (ms == 0) {
    snprintf(out, cap, "0:00.0");
    return;
  }
  if (ms < 20000) {
    int sec = ms / 1000;
    int tenth = (ms % 1000) / 100;
    snprintf(out, cap, "0:%02d.%d", sec, tenth);
    return;
  }
  int totalSec = (ms + 999) / 1000;
  int mins = totalSec / 60;
  int secs = totalSec % 60;
  snprintf(out, cap, "%d:%02d", mins, secs);
}

namespace {

constexpr int8_t kBackRank[8] = {CP_WR, CP_WN, CP_WB, CP_WQ, CP_WK, CP_WB, CP_WN, CP_WR};

inline uint64_t splitmix64(uint64_t x) {
  x += 0x9E3779B97F4A7C15ULL;
  x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
  x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
  return x ^ (x >> 31);
}

bool isAttackedBoard(const int8_t sq[64], int s, int8_t byColor) {
  int r = s >> 3;
  int c = s & 7;

  // Pawns
  int pr = r + (byColor > 0 ? 1 : -1); // White pawns attack upward (from r+1 to r)
  if (pr >= 0 && pr < 8) {
    int8_t pawn = (int8_t)(byColor * CP_WP);
    if (c > 0 && sq[pr * 8 + c - 1] == pawn) return true;
    if (c < 7 && sq[pr * 8 + c + 1] == pawn) return true;
  }

  // Knights
  static constexpr int8_t kKnightD[8][2] = {{-2, -1}, {-2, 1}, {-1, -2}, {-1, 2}, {1, -2}, {1, 2}, {2, -1}, {2, 1}};
  int8_t knight = (int8_t)(byColor * CP_WN);
  for (int i = 0; i < 8; ++i) {
    int nr = r + kKnightD[i][0], nc = c + kKnightD[i][1];
    if (nr >= 0 && nr < 8 && nc >= 0 && nc < 8 && sq[nr * 8 + nc] == knight) return true;
  }

  // King
  int8_t king = (int8_t)(byColor * CP_WK);
  for (int dr = -1; dr <= 1; ++dr) {
    for (int dc = -1; dc <= 1; ++dc) {
      if (dr == 0 && dc == 0) continue;
      int nr = r + dr, nc = c + dc;
      if (nr >= 0 && nr < 8 && nc >= 0 && nc < 8 && sq[nr * 8 + nc] == king) return true;
    }
  }

  // Orthogonal sliders (Rook / Queen)
  static constexpr int8_t kOrtho[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
  int8_t rook = (int8_t)(byColor * CP_WR);
  int8_t queen = (int8_t)(byColor * CP_WQ);
  for (int d = 0; d < 4; ++d) {
    int nr = r + kOrtho[d][0], nc = c + kOrtho[d][1];
    while (nr >= 0 && nr < 8 && nc >= 0 && nc < 8) {
      int8_t p = sq[nr * 8 + nc];
      if (p != 0) {
        if (p == rook || p == queen) return true;
        break;
      }
      nr += kOrtho[d][0];
      nc += kOrtho[d][1];
    }
  }

  // Diagonal sliders (Bishop / Queen)
  static constexpr int8_t kDiag[4][2] = {{-1, -1}, {-1, 1}, {1, -1}, {1, 1}};
  int8_t bishop = (int8_t)(byColor * CP_WB);
  for (int d = 0; d < 4; ++d) {
    int nr = r + kDiag[d][0], nc = c + kDiag[d][1];
    while (nr >= 0 && nr < 8 && nc >= 0 && nc < 8) {
      int8_t p = sq[nr * 8 + nc];
      if (p != 0) {
        if (p == bishop || p == queen) return true;
        break;
      }
      nr += kDiag[d][0];
      nc += kDiag[d][1];
    }
  }
  return false;
}

int findKingBoard(const int8_t sq[64], int8_t color) {
  int8_t k = (int8_t)(color * CP_WK);
  for (int i = 0; i < 64; ++i)
    if (sq[i] == k) return i;
  return -1;
}

void applyOnBoard(int8_t b[64], const ChessMove &m, int8_t side) {
  int8_t p = b[m.from];
  b[m.from] = CP_NONE;
  if (m.flags & CMF_EP) {
    int capSq = m.to + (side > 0 ? 8 : -8);
    b[capSq] = CP_NONE;
  }
  if (m.flags & CMF_CASTLE_K) {
    if (side > 0) {
      b[63] = CP_NONE;
      b[61] = CP_WR;
    } else {
      b[7] = CP_NONE;
      b[5] = CP_BR;
    }
  } else if (m.flags & CMF_CASTLE_Q) {
    if (side > 0) {
      b[56] = CP_NONE;
      b[59] = CP_WR;
    } else {
      b[0] = CP_NONE;
      b[3] = CP_BR;
    }
  }
  b[m.to] = m.promo ? (int8_t)(side * m.promo) : p;
}

// Piece-square tables (from White's perspective: row 0 = rank 8, row 7 = rank 1)
constexpr int16_t kPieceVal[7] = {0, 100, 320, 330, 500, 900, 20000};

constexpr int8_t kPstPawn[64] = {
     0,  0,  0,  0,  0,  0,  0,  0,
    50, 50, 50, 50, 50, 50, 50, 50,
    10, 10, 20, 30, 30, 20, 10, 10,
     5,  5, 10, 25, 25, 10,  5,  5,
     0,  0,  0, 20, 20,  0,  0,  0,
     5, -5,-10,  0,  0,-10, -5,  5,
     5, 10, 10,-20,-20, 10, 10,  5,
     0,  0,  0,  0,  0,  0,  0,  0,
};

constexpr int8_t kPstKnight[64] = {
   -50,-40,-30,-30,-30,-30,-40,-50,
   -40,-20,  0,  0,  0,  0,-20,-40,
   -30,  0, 10, 15, 15, 10,  0,-30,
   -30,  5, 15, 20, 20, 15,  5,-30,
   -30,  0, 15, 20, 20, 15,  0,-30,
   -30,  5, 10, 15, 15, 10,  5,-30,
   -40,-20,  0,  5,  5,  0,-20,-40,
   -50,-40,-30,-30,-30,-30,-40,-50,
};

constexpr int8_t kPstBishop[64] = {
   -20,-10,-10,-10,-10,-10,-10,-20,
   -10,  0,  0,  0,  0,  0,  0,-10,
   -10,  0,  5, 10, 10,  5,  0,-10,
   -10,  5,  5, 10, 10,  5,  5,-10,
   -10,  0, 10, 10, 10, 10,  0,-10,
   -10, 10, 10, 10, 10, 10, 10,-10,
   -10,  5,  0,  0,  0,  0,  5,-10,
   -20,-10,-10,-10,-10,-10,-10,-20,
};

constexpr int8_t kPstRook[64] = {
     0,  0,  0,  0,  0,  0,  0,  0,
     5, 10, 10, 10, 10, 10, 10,  5,
    -5,  0,  0,  0,  0,  0,  0, -5,
    -5,  0,  0,  0,  0,  0,  0, -5,
    -5,  0,  0,  0,  0,  0,  0, -5,
    -5,  0,  0,  0,  0,  0,  0, -5,
    -5,  0,  0,  0,  0,  0,  0, -5,
     0,  0,  0,  5,  5,  0,  0,  0,
};

constexpr int8_t kPstQueen[64] = {
   -20,-10,-10, -5, -5,-10,-10,-20,
   -10,  0,  0,  0,  0,  0,  0,-10,
   -10,  0,  5,  5,  5,  5,  0,-10,
    -5,  0,  5,  5,  5,  5,  0, -5,
     0,  0,  5,  5,  5,  5,  0, -5,
   -10,  5,  5,  5,  5,  5,  0,-10,
   -10,  0,  5,  0,  0,  0,  0,-10,
   -20,-10,-10, -5, -5,-10,-10,-20,
};

constexpr int8_t kPstKing[64] = {
   -30,-40,-40,-50,-50,-40,-40,-30,
   -30,-40,-40,-50,-50,-40,-40,-30,
   -30,-40,-40,-50,-50,-40,-40,-30,
   -30,-40,-40,-50,-50,-40,-40,-30,
   -20,-30,-30,-40,-40,-30,-30,-20,
   -10,-20,-20,-20,-20,-20,-20,-10,
    20, 20,  0,  0,  0,  0, 20, 20,
    20, 30, 10,  0,  0, 10, 30, 20,
};

int evalBoard(const ChessGame &g) {
  int score = 0; // positive = good for White
  for (int i = 0; i < 64; ++i) {
    int8_t p = g.sq[i];
    if (p == 0) continue;
    int t = p > 0 ? p : -p;
    int idx = p > 0 ? i : ((7 - (i >> 3)) * 8 + (i & 7));
    int v = kPieceVal[t];
    switch (t) {
    case 1: v += kPstPawn[idx]; break;
    case 2: v += kPstKnight[idx]; break;
    case 3: v += kPstBishop[idx]; break;
    case 4: v += kPstRook[idx]; break;
    case 5: v += kPstQueen[idx]; break;
    case 6: v += kPstKing[idx]; break;
    default: break;
    }
    score += p > 0 ? v : -v;
  }
  return g.side > 0 ? score : -score;
}

int moveScore(const ChessGame &g, const ChessMove &m) {
  int s = 0;
  if (m.flags & CMF_CAPTURE) {
    int victim = ChessGame::pieceType(g.sq[m.to]);
    if (m.flags & CMF_EP) victim = 1;
    int attacker = ChessGame::pieceType(g.sq[m.from]);
    s += 1000 + kPieceVal[victim] * 10 - kPieceVal[attacker];
  }
  if (m.promo) s += 800 + kPieceVal[m.promo];
  if (m.flags & (CMF_CASTLE_K | CMF_CASTLE_Q)) s += 60;
  return s;
}

// All search buffers live in one heap-allocated struct (routed to PSRAM on ESP32-S3)
// so negamax + quiescence uses < 64 bytes of FreeRTOS task stack per ply.
constexpr int kMaxSearchPlies = 8;

struct SearchCtx {
  int nodes = 0;
  int maxNodes = 10000;
  bool useQuiescence = false;
  ChessGame pos[kMaxSearchPlies];
  ChessMove moves[kMaxSearchPlies][218];
  int16_t scores[kMaxSearchPlies][218];
};

// Lightweight fast position step for search (avoids copying 2 KB hashHistory)
void applyLight(const ChessGame &src, const ChessMove &m, ChessGame &dst) {
  memcpy(dst.sq, src.sq, 64);
  applyOnBoard(dst.sq, m, src.side);
  dst.side = (int8_t)-src.side;
  dst.castle = src.castle;
  if (m.from == 60 || m.to == 60) dst.castle &= (uint8_t)~(CC_WK | CC_WQ);
  if (m.from == 63 || m.to == 63) dst.castle &= (uint8_t)~CC_WK;
  if (m.from == 56 || m.to == 56) dst.castle &= (uint8_t)~CC_WQ;
  if (m.from == 4 || m.to == 4) dst.castle &= (uint8_t)~(CC_BK | CC_BQ);
  if (m.from == 7 || m.to == 7) dst.castle &= (uint8_t)~CC_BK;
  if (m.from == 0 || m.to == 0) dst.castle &= (uint8_t)~CC_BQ;
  dst.epSq = (m.flags & CMF_DOUBLE_PUSH) ? (int8_t)((m.from + m.to) / 2) : -1;
  dst.halfmove = src.halfmove;
  dst.fullmove = src.fullmove;
  dst.lastFrom = m.from;
  dst.lastTo = m.to;
  dst.status = ChessStatus::Playing;
  dst.hashCount = 0;
}

// Captures-only quiescence search so the 1000 Elo bot never blunders mid-trade
int quiesce(SearchCtx &ctx, int ply, int alpha, int beta) {
  ++ctx.nodes;
  const ChessGame &g = ctx.pos[ply];
  int standPat = evalBoard(g);
  if (standPat >= beta) return beta;
  if (standPat > alpha) alpha = standPat;
  if (ply + 1 >= kMaxSearchPlies || ctx.nodes >= ctx.maxNodes) return alpha;

  ChessMove *moves = ctx.moves[ply];
  int n = g.legalMoves(moves, 218);
  int16_t *scores = ctx.scores[ply];
  int capN = 0;
  for (int i = 0; i < n; ++i) {
    if ((moves[i].flags & CMF_CAPTURE) || moves[i].promo == 5) {
      moves[capN] = moves[i];
      scores[capN] = (int16_t)moveScore(g, moves[i]);
      ++capN;
    }
  }
  for (int i = 0; i < capN; ++i) {
    int bestIdx = i;
    for (int j = i + 1; j < capN; ++j)
      if (scores[j] > scores[bestIdx]) bestIdx = j;
    if (bestIdx != i) {
      ChessMove tm = moves[i];
      moves[i] = moves[bestIdx];
      moves[bestIdx] = tm;
      int16_t ts = scores[i];
      scores[i] = scores[bestIdx];
      scores[bestIdx] = ts;
    }
    applyLight(g, moves[i], ctx.pos[ply + 1]);
    int val = -quiesce(ctx, ply + 1, -beta, -alpha);
    if (val >= beta) return beta;
    if (val > alpha) alpha = val;
    if (ctx.nodes >= ctx.maxNodes) break;
  }
  return alpha;
}

int negamax(SearchCtx &ctx, int ply, int depth, int alpha, int beta) {
  ++ctx.nodes;
  const ChessGame &g = ctx.pos[ply];
  if (depth <= 0 || ply + 1 >= kMaxSearchPlies || ctx.nodes >= ctx.maxNodes) {
    return ctx.useQuiescence ? quiesce(ctx, ply, alpha, beta) : evalBoard(g);
  }

  ChessMove *moves = ctx.moves[ply];
  int n = g.legalMoves(moves, 218);
  if (n == 0) {
    if (g.inCheck(g.side)) return -19000 - depth * 100; // checkmate (prefer faster mate)
    return 0;                                          // stalemate
  }

  int16_t *scores = ctx.scores[ply];
  for (int i = 0; i < n; ++i) scores[i] = (int16_t)moveScore(g, moves[i]);

  int best = -30000;
  for (int i = 0; i < n; ++i) {
    int bestIdx = i;
    for (int j = i + 1; j < n; ++j)
      if (scores[j] > scores[bestIdx]) bestIdx = j;
    if (bestIdx != i) {
      ChessMove tm = moves[i];
      moves[i] = moves[bestIdx];
      moves[bestIdx] = tm;
      int16_t ts = scores[i];
      scores[i] = scores[bestIdx];
      scores[bestIdx] = ts;
    }

    applyLight(g, moves[i], ctx.pos[ply + 1]);
    int val = -negamax(ctx, ply + 1, depth - 1, -beta, -alpha);
    if (val > best) best = val;
    if (val > alpha) alpha = val;
    if (alpha >= beta) break;
    if (ctx.nodes >= ctx.maxNodes) break;
  }
  return best;
}

} // namespace

void ChessGame::reset() {
  memset(sq, 0, sizeof(sq));
  for (int c = 0; c < 8; ++c) {
    sq[0 * 8 + c] = (int8_t)-kBackRank[c];
    sq[1 * 8 + c] = CP_BP;
    sq[6 * 8 + c] = CP_WP;
    sq[7 * 8 + c] = kBackRank[c];
  }
  side = 1;
  castle = CC_WK | CC_WQ | CC_BK | CC_BQ;
  epSq = -1;
  halfmove = 0;
  fullmove = 1;
  lastFrom = -1;
  lastTo = -1;
  status = ChessStatus::Playing;
  hashCount = 0;
  hashHistory[hashCount++] = positionHash();
}

bool ChessGame::loadFen(const char *fen) {
  if (!fen) return false;
  memset(sq, 0, sizeof(sq));
  int r = 0, c = 0;
  const char *p = fen;
  while (*p && *p != ' ') {
    if (*p == '/') {
      if (c != 8) return false;
      ++r;
      c = 0;
    } else if (*p >= '1' && *p <= '8') {
      c += *p - '0';
      if (c > 8) return false;
    } else {
      if (r >= 8 || c >= 8) return false;
      int8_t piece = CP_NONE;
      switch (*p) {
      case 'P': piece = CP_WP; break;
      case 'N': piece = CP_WN; break;
      case 'B': piece = CP_WB; break;
      case 'R': piece = CP_WR; break;
      case 'Q': piece = CP_WQ; break;
      case 'K': piece = CP_WK; break;
      case 'p': piece = CP_BP; break;
      case 'n': piece = CP_BN; break;
      case 'b': piece = CP_BB; break;
      case 'r': piece = CP_BR; break;
      case 'q': piece = CP_BQ; break;
      case 'k': piece = CP_BK; break;
      default: return false;
      }
      sq[r * 8 + c++] = piece;
    }
    ++p;
  }
  if (r != 7 || c != 8) return false;
  if (*p == ' ') ++p;
  side = (*p == 'b') ? -1 : 1;
  while (*p && *p != ' ') ++p;
  if (*p == ' ') ++p;

  castle = 0;
  if (*p == '-') {
    ++p;
  } else {
    while (*p && *p != ' ') {
      if (*p == 'K') castle |= CC_WK;
      else if (*p == 'Q') castle |= CC_WQ;
      else if (*p == 'k') castle |= CC_BK;
      else if (*p == 'q') castle |= CC_BQ;
      ++p;
    }
  }
  if (*p == ' ') ++p;

  epSq = -1;
  if (*p >= 'a' && *p <= 'h' && p[1] >= '1' && p[1] <= '8') {
    int ec = p[0] - 'a';
    int er = 8 - (p[1] - '0');
    epSq = (int8_t)(er * 8 + ec);
    p += 2;
  } else if (*p == '-') {
    ++p;
  }
  while (*p == ' ') ++p;

  halfmove = 0;
  while (*p >= '0' && *p <= '9') {
    halfmove = (uint16_t)(halfmove * 10 + (*p - '0'));
    ++p;
  }
  while (*p == ' ') ++p;

  fullmove = 0;
  while (*p >= '0' && *p <= '9') {
    fullmove = (uint16_t)(fullmove * 10 + (*p - '0'));
    ++p;
  }
  if (fullmove == 0) fullmove = 1;

  lastFrom = -1;
  lastTo = -1;
  status = ChessStatus::Playing;
  hashCount = 0;
  hashHistory[hashCount++] = positionHash();

  // Evaluate immediate terminal status
  ChessMove tmp[2];
  if (legalMoves(tmp, 2) == 0) {
    if (inCheck(side)) status = side > 0 ? ChessStatus::CheckmateBlackWon : ChessStatus::CheckmateWhiteWon;
    else status = ChessStatus::Stalemate;
  } else if (hasInsufficientMaterial()) {
    status = ChessStatus::DrawInsufficient;
  } else if (halfmove >= 100) {
    status = ChessStatus::Draw50Move;
  }
  return true;
}

int ChessGame::kingSquare(int8_t color) const { return findKingBoard(sq, color); }

bool ChessGame::isSquareAttacked(int s, int8_t byColor) const { return isAttackedBoard(sq, s, byColor); }

bool ChessGame::inCheck(int8_t color) const {
  int ks = findKingBoard(sq, color);
  if (ks < 0) return false;
  return isAttackedBoard(sq, ks, (int8_t)-color);
}

int ChessGame::legalMovesFrom(int fromSq, ChessMove *out, int maxOut) const {
  if (fromSq < 0 || fromSq >= 64 || !out || maxOut <= 0) return 0;
  int8_t p = sq[fromSq];
  if (p == 0 || pieceColor(p) != side) return 0;

  int count = 0;
  auto pushIfLegal = [&](int to, int8_t promo, uint8_t flags) {
    if (count >= maxOut) return;
    ChessMove m;
    m.from = (int8_t)fromSq;
    m.to = (int8_t)to;
    m.promo = promo;
    m.flags = flags;

    int8_t scratch[64];
    memcpy(scratch, sq, 64);
    applyOnBoard(scratch, m, side);
    int ks = findKingBoard(scratch, side);
    if (ks < 0 || isAttackedBoard(scratch, ks, (int8_t)-side)) return;
    out[count++] = m;
  };

  int r = fromSq >> 3;
  int c = fromSq & 7;
  int t = pieceType(p);

  if (t == 1) { // Pawn
    int dir = side > 0 ? -1 : 1;
    int startRow = side > 0 ? 6 : 1;
    int promoRow = side > 0 ? 0 : 7;
    int nr = r + dir;

    auto pushPawn = [&](int to, uint8_t flags) {
      if ((to >> 3) == promoRow) {
        pushIfLegal(to, 5, flags); // Queen
        pushIfLegal(to, 4, flags); // Rook
        pushIfLegal(to, 3, flags); // Bishop
        pushIfLegal(to, 2, flags); // Knight
      } else {
        pushIfLegal(to, 0, flags);
      }
    };

    if (nr >= 0 && nr < 8) {
      int fwd = nr * 8 + c;
      if (sq[fwd] == CP_NONE) {
        pushPawn(fwd, CMF_NONE);
        if (r == startRow) {
          int dbl = (r + 2 * dir) * 8 + c;
          if (sq[dbl] == CP_NONE) pushIfLegal(dbl, 0, CMF_DOUBLE_PUSH);
        }
      }
      for (int dc = -1; dc <= 1; dc += 2) {
        int nc = c + dc;
        if (nc < 0 || nc >= 8) continue;
        int cap = nr * 8 + nc;
        if (sq[cap] != CP_NONE && pieceColor(sq[cap]) == -side) {
          pushPawn(cap, CMF_CAPTURE);
        } else if (cap == epSq) {
          pushIfLegal(cap, 0, CMF_CAPTURE | CMF_EP);
        }
      }
    }
  } else if (t == 2) { // Knight
    static constexpr int8_t kD[8][2] = {{-2, -1}, {-2, 1}, {-1, -2}, {-1, 2}, {1, -2}, {1, 2}, {2, -1}, {2, 1}};
    for (int i = 0; i < 8; ++i) {
      int nr = r + kD[i][0], nc = c + kD[i][1];
      if (nr < 0 || nr >= 8 || nc < 0 || nc >= 8) continue;
      int to = nr * 8 + nc;
      if (pieceColor(sq[to]) != side) pushIfLegal(to, 0, sq[to] != 0 ? CMF_CAPTURE : CMF_NONE);
    }
  } else if (t == 3 || t == 4 || t == 5) { // Bishop, Rook, Queen
    static constexpr int8_t kDirs[8][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-1, -1}, {-1, 1}, {1, -1}, {1, 1}};
    int d0 = (t == 3) ? 4 : 0;
    int d1 = (t == 4) ? 4 : 8;
    for (int d = d0; d < d1; ++d) {
      int nr = r + kDirs[d][0], nc = c + kDirs[d][1];
      while (nr >= 0 && nr < 8 && nc >= 0 && nc < 8) {
        int to = nr * 8 + nc;
        int tc = pieceColor(sq[to]);
        if (tc == 0) {
          pushIfLegal(to, 0, CMF_NONE);
        } else {
          if (tc == -side) pushIfLegal(to, 0, CMF_CAPTURE);
          break;
        }
        nr += kDirs[d][0];
        nc += kDirs[d][1];
      }
    }
  } else if (t == 6) { // King
    for (int dr = -1; dr <= 1; ++dr) {
      for (int dc = -1; dc <= 1; ++dc) {
        if (dr == 0 && dc == 0) continue;
        int nr = r + dr, nc = c + dc;
        if (nr < 0 || nr >= 8 || nc < 0 || nc >= 8) continue;
        int to = nr * 8 + nc;
        if (pieceColor(sq[to]) != side) pushIfLegal(to, 0, sq[to] != 0 ? CMF_CAPTURE : CMF_NONE);
      }
    }
    // Castling (must not be in check, pass through check, or land in check)
    if (side > 0 && fromSq == 60 && !isAttackedBoard(sq, 60, -1)) {
      if ((castle & CC_WK) && sq[63] == CP_WR && sq[61] == 0 && sq[62] == 0 && !isAttackedBoard(sq, 61, -1) &&
          !isAttackedBoard(sq, 62, -1)) {
        pushIfLegal(62, 0, CMF_CASTLE_K);
      }
      if ((castle & CC_WQ) && sq[56] == CP_WR && sq[57] == 0 && sq[58] == 0 && sq[59] == 0 &&
          !isAttackedBoard(sq, 59, -1) && !isAttackedBoard(sq, 58, -1)) {
        pushIfLegal(58, 0, CMF_CASTLE_Q);
      }
    } else if (side < 0 && fromSq == 4 && !isAttackedBoard(sq, 4, 1)) {
      if ((castle & CC_BK) && sq[7] == CP_BR && sq[5] == 0 && sq[6] == 0 && !isAttackedBoard(sq, 5, 1) &&
          !isAttackedBoard(sq, 6, 1)) {
        pushIfLegal(6, 0, CMF_CASTLE_K);
      }
      if ((castle & CC_BQ) && sq[0] == CP_BR && sq[1] == 0 && sq[2] == 0 && sq[3] == 0 &&
          !isAttackedBoard(sq, 3, 1) && !isAttackedBoard(sq, 2, 1)) {
        pushIfLegal(2, 0, CMF_CASTLE_Q);
      }
    }
  }
  return count;
}

int ChessGame::legalMoves(ChessMove *out, int maxOut) const {
  int total = 0;
  for (int i = 0; i < 64 && total < maxOut; ++i) {
    if (pieceColor(sq[i]) == side) {
      total += legalMovesFrom(i, out + total, maxOut - total);
    }
  }
  return total;
}

bool ChessGame::isLegalMove(int from, int to, int8_t promo) const {
  if (isOver()) return false;
  ChessMove moves[32];
  int n = legalMovesFrom(from, moves, 32);
  for (int i = 0; i < n; ++i) {
    if (moves[i].to == to) {
      if (promo == 0 || moves[i].promo == promo) return true;
    }
  }
  return false;
}

bool ChessGame::needsPromotion(int from, int to) const {
  if (isOver()) return false;
  ChessMove moves[32];
  int n = legalMovesFrom(from, moves, 32);
  for (int i = 0; i < n; ++i)
    if (moves[i].to == to && moves[i].promo != 0) return true;
  return false;
}

uint64_t ChessGame::positionHash() const {
  uint64_t h = 0x517CC1B727220A95ULL;
  for (int i = 0; i < 64; ++i) {
    if (sq[i] != 0) h ^= splitmix64((uint64_t)(i * 16 + (sq[i] + 7)));
  }
  if (side < 0) h ^= 0xA24BAED4963EE407ULL;
  h ^= splitmix64(0x1000ULL + castle);
  if (epSq >= 0) h ^= splitmix64(0x2000ULL + (uint64_t)epSq);
  return h;
}

bool ChessGame::sideHasMatingMaterial(int8_t color) const {
  int minors = 0;
  for (int i = 0; i < 64; ++i) {
    if (pieceColor(sq[i]) != color) continue;
    int t = pieceType(sq[i]);
    if (t == 1 || t == 4 || t == 5) return true; // P, R, Q can mate
    if (t == 2 || t == 3) ++minors;
  }
  return minors >= 2; // 2+ minors (even 2 knights can helpmate on timeout; B+N / B+B can mate)
}

bool ChessGame::hasInsufficientMaterial() const {
  int wMinors = 0, bMinors = 0;
  int wBishopColor = -1, bBishopColor = -1;
  int wBishops = 0, bBishops = 0;
  for (int i = 0; i < 64; ++i) {
    int8_t p = sq[i];
    if (p == 0) continue;
    int t = pieceType(p);
    if (t == 1 || t == 4 || t == 5) return false; // P, R, Q
    if (t == 2 || t == 3) {
      int sqColor = ((i >> 3) + (i & 7)) & 1;
      if (p > 0) {
        ++wMinors;
        if (t == 3) {
          ++wBishops;
          wBishopColor = sqColor;
        }
      } else {
        ++bMinors;
        if (t == 3) {
          ++bBishops;
          bBishopColor = sqColor;
        }
      }
    }
  }
  int total = wMinors + bMinors;
  if (total <= 1) return true; // K vs K, K+N vs K, K+B vs K
  if (total == 2 && wBishops == 1 && bBishops == 1 && wBishopColor == bBishopColor) return true;
  return false;
}

bool ChessGame::makeMove(int from, int to, int8_t promo) {
  if (isOver()) return false;
  ChessMove moves[32];
  int n = legalMovesFrom(from, moves, 32);
  int chosen = -1;
  for (int i = 0; i < n; ++i) {
    if (moves[i].to != to) continue;
    if (moves[i].promo == 0) {
      chosen = i;
      break;
    }
    if (moves[i].promo == promo) {
      chosen = i;
      break;
    }
  }
  if (chosen < 0) return false; // STRICTLY BLOCK ILLEGAL MOVE

  const ChessMove &m = moves[chosen];
  int movedType = pieceType(sq[m.from]);
  bool irreversible = (movedType == 1) || ((m.flags & CMF_CAPTURE) != 0);

  applyOnBoard(sq, m, side);

  // Update castling rights
  if (m.from == 60 || m.to == 60) castle &= (uint8_t)~(CC_WK | CC_WQ);
  if (m.from == 63 || m.to == 63) castle &= (uint8_t)~CC_WK;
  if (m.from == 56 || m.to == 56) castle &= (uint8_t)~CC_WQ;
  if (m.from == 4 || m.to == 4) castle &= (uint8_t)~(CC_BK | CC_BQ);
  if (m.from == 7 || m.to == 7) castle &= (uint8_t)~CC_BK;
  if (m.from == 0 || m.to == 0) castle &= (uint8_t)~CC_BQ;

  epSq = (m.flags & CMF_DOUBLE_PUSH) ? (int8_t)((m.from + m.to) / 2) : -1;

  if (irreversible) {
    halfmove = 0;
    hashCount = 0;
  } else {
    ++halfmove;
  }
  if (side < 0) ++fullmove;

  lastFrom = m.from;
  lastTo = m.to;
  side = (int8_t)-side;

  uint64_t h = positionHash();
  if (hashCount < 256) hashHistory[hashCount++] = h;

  // Check terminal game states
  ChessMove reply[2];
  if (legalMoves(reply, 2) == 0) {
    if (inCheck(side)) status = side > 0 ? ChessStatus::CheckmateBlackWon : ChessStatus::CheckmateWhiteWon;
    else status = ChessStatus::Stalemate;
  } else if (hasInsufficientMaterial()) {
    status = ChessStatus::DrawInsufficient;
  } else if (halfmove >= 100) {
    status = ChessStatus::Draw50Move;
  } else {
    int reps = 0;
    for (int i = 0; i < hashCount; ++i)
      if (hashHistory[i] == h) ++reps;
    if (reps >= 3) status = ChessStatus::DrawRepetition;
  }
  return true;
}

void ChessGame::flagTimeout(int8_t timedOutSide) {
  if (isOver()) return;
  int8_t opponent = (int8_t)-timedOutSide;
  if (!sideHasMatingMaterial(opponent)) {
    status = ChessStatus::TimeoutDraw;
  } else {
    status = timedOutSide > 0 ? ChessStatus::TimeoutBlackWon : ChessStatus::TimeoutWhiteWon;
  }
}

void ChessGame::resign(int8_t resigningSide) {
  if (isOver()) return;
  status = resigningSide > 0 ? ChessStatus::ResignBlackWon : ChessStatus::ResignWhiteWon;
}

void ChessGame::agreeDraw() {
  if (isOver()) return;
  status = ChessStatus::DrawAgreed;
}

int ChessGame::materialBalance() const {
  static constexpr int kMat[7] = {0, 1, 3, 3, 5, 9, 0};
  int diff = 0;
  for (int i = 0; i < 64; ++i) {
    int8_t p = sq[i];
    if (p > 0) diff += kMat[p];
    else if (p < 0) diff -= kMat[-p];
  }
  return diff;
}

bool ChessGame::chooseAiMove(int targetElo, uint32_t rngSeed, ChessMove &out) const {
  if (isOver()) return false;

  SearchCtx *ctx = new (std::nothrow) SearchCtx();
  if (!ctx) {
    ChessMove one[1];
    if (legalMoves(one, 1) > 0) {
      out = one[0];
      return true;
    }
    return false;
  }

  ChessMove *moves = ctx->moves[0];
  int n = legalMoves(moves, 218);
  if (n == 0) {
    delete ctx;
    return false;
  }
  if (n == 1) {
    out = moves[0];
    delete ctx;
    return true;
  }

  // Calibrate search depth, quiescence, and evaluation noise to target Elo
  int depth = 1;
  int noiseAmp = 0; // centipawns (+/-)
  if (targetElo <= 250) {
    // 200 Elo: beginner, frequent blunders, mostly casual/random moves
    depth = 1;
    noiseAmp = 520;
    ctx->maxNodes = 400;
    ctx->useQuiescence = false;
  } else if (targetElo <= 600) {
    // 500 Elo: sees immediate free pieces/captures, misses 2-move tactics
    depth = 1;
    noiseAmp = 170;
    ctx->maxNodes = 800;
    ctx->useQuiescence = false;
  } else if (targetElo <= 850) {
    // 750 Elo: 2-ply lookahead with mild tactical inaccuracies
    depth = 2;
    noiseAmp = 65;
    ctx->maxNodes = 2500;
    ctx->useQuiescence = false;
  } else {
    // 1000 Elo: 3-ply alpha-beta + captures-only quiescence search
    depth = 3;
    noiseAmp = 8;
    ctx->maxNodes = 10000;
    ctx->useQuiescence = true;
  }

  int16_t *scores = ctx->scores[0];
  for (int i = 0; i < n; ++i) scores[i] = (int16_t)moveScore(*this, moves[i]);

  int bestScore = -30000;
  int bestIdx = 0;
  int alpha = -30000;
  constexpr int beta = 30000;

  for (int i = 0; i < n; ++i) {
    int hi = i;
    for (int j = i + 1; j < n; ++j)
      if (scores[j] > scores[hi]) hi = j;
    if (hi != i) {
      ChessMove tm = moves[i];
      moves[i] = moves[hi];
      moves[hi] = tm;
      int16_t ts = scores[i];
      scores[i] = scores[hi];
      scores[hi] = ts;
    }

    applyLight(*this, moves[i], ctx->pos[1]);
    // For noisy low-Elo bots, keep full window at root so non-best moves get fairly evaluated with noise.
    // For 1000 Elo (strict alpha-beta), never let fail-low cutoffs or jitter override a real better move / mate.
    bool fullWindow = (noiseAmp > 20);
    int val = -negamax(*ctx, 1, depth - 1, -beta, fullWindow ? 30000 : -alpha);
    int score = val;
    if (noiseAmp > 0 && val > -15000 && val < 15000 && (fullWindow || val > alpha)) {
      uint64_t r = splitmix64(rngSeed + (uint64_t)(i * 37 + moves[i].from * 13 + moves[i].to * 7));
      score += (int)(r % (uint64_t)(noiseAmp * 2 + 1)) - noiseAmp;
    }
    if (score > bestScore && (fullWindow || val > alpha || i == 0)) {
      bestScore = score;
      bestIdx = i;
    }
    if (!fullWindow && val > alpha) alpha = val;
    if (ctx->nodes >= ctx->maxNodes) break;
  }

  out = moves[bestIdx];
  delete ctx;
  return true;
}

} // namespace oslogic
