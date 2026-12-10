#include "os_logic/boardgames.h"

#include <stdio.h>
#include <string.h>

namespace oslogic {

namespace {
inline uint32_t xorshift32(uint32_t &s) {
  uint32_t x = s ? s : 0x9E3779B9u;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  s = x;
  return x;
}
} // namespace

// ================================================================== 1. Checkers
void CheckersGame::reset() {
  memset(cell, 0, sizeof(cell));
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 8; ++c)
      if (((r + c) & 1) == 1) cell[r][c] = -1; // Black at top
  for (int r = 5; r < 8; ++r)
    for (int c = 0; c < 8; ++c)
      if (((r + c) & 1) == 1) cell[r][c] = 1; // Red at bottom
  turn = 1;
  chainR = chainC = -1;
  winner = 0;
}

namespace {
void checkersCollectJumpsFrom(const CheckersGame &g, int r, int c, CheckersMove *out, int &n, int maxOut) {
  int8_t p = g.cell[r][c];
  if (p == 0) return;
  int side = p > 0 ? 1 : -1;
  bool king = (p == 2 || p == -2);
  int drs[4];
  int drCount = 0;
  if (king || side > 0) drs[drCount++] = -1;
  if (king || side < 0) drs[drCount++] = 1;
  for (int i = 0; i < drCount; ++i) {
    int dr = drs[i];
    for (int dc = -1; dc <= 1; dc += 2) {
      int mr = r + dr, mc = c + dc;
      int tr = r + 2 * dr, tc = c + 2 * dc;
      if (tr < 0 || tr >= 8 || tc < 0 || tc >= 8) continue;
      int8_t mid = g.cell[mr][mc];
      if (mid != 0 && ((mid > 0 ? 1 : -1) == -side) && g.cell[tr][tc] == 0) {
        if (n < maxOut) out[n++] = {(int8_t)r, (int8_t)c, (int8_t)tr, (int8_t)tc, (int8_t)mr, (int8_t)mc};
      }
    }
  }
}

void checkersCollectStepsFrom(const CheckersGame &g, int r, int c, CheckersMove *out, int &n, int maxOut) {
  int8_t p = g.cell[r][c];
  if (p == 0) return;
  int side = p > 0 ? 1 : -1;
  bool king = (p == 2 || p == -2);
  int drs[4];
  int drCount = 0;
  if (king || side > 0) drs[drCount++] = -1;
  if (king || side < 0) drs[drCount++] = 1;
  for (int i = 0; i < drCount; ++i) {
    int dr = drs[i];
    for (int dc = -1; dc <= 1; dc += 2) {
      int tr = r + dr, tc = c + dc;
      if (tr < 0 || tr >= 8 || tc < 0 || tc >= 8) continue;
      if (g.cell[tr][tc] == 0 && n < maxOut) {
        out[n++] = {(int8_t)r, (int8_t)c, (int8_t)tr, (int8_t)tc, -1, -1};
      }
    }
  }
}

int checkersEval(const CheckersGame &g) {
  int s = 0;
  for (int r = 0; r < 8; ++r) {
    for (int c = 0; c < 8; ++c) {
      int8_t p = g.cell[r][c];
      if (p == 1) s += 100 + (7 - r) * 5;
      else if (p == 2) s += 175;
      else if (p == -1) s -= 100 + r * 5;
      else if (p == -2) s -= 175;
    }
  }
  return g.turn > 0 ? s : -s;
}

int checkersMinimax(const CheckersGame &g, int depth, int alpha, int beta) {
  if (g.winner != 0) return (g.winner == g.turn) ? (10000 + depth) : (-10000 - depth);
  if (depth <= 0) return checkersEval(g);
  CheckersMove moves[48];
  int n = g.legalMoves(moves, 48);
  if (n == 0) return -10000 - depth;
  int best = -20000;
  for (int i = 0; i < n; ++i) {
    CheckersGame nxt = g;
    nxt.makeMove(moves[i].fromR, moves[i].fromC, moves[i].toR, moves[i].toC);
    int val = (nxt.turn == g.turn) ? checkersMinimax(nxt, depth - 1, alpha, beta)
                                   : -checkersMinimax(nxt, depth - 1, -beta, -alpha);
    if (val > best) best = val;
    if (val > alpha) alpha = val;
    if (alpha >= beta) break;
  }
  return best;
}
} // namespace

int CheckersGame::legalMoves(CheckersMove *out, int maxOut) const {
  if (isOver() || !out || maxOut <= 0) return 0;
  int n = 0;
  if (chainR >= 0 && chainC >= 0) {
    checkersCollectJumpsFrom(*this, chainR, chainC, out, n, maxOut);
    return n;
  }
  // Mandatory jumps first
  for (int r = 0; r < 8; ++r)
    for (int c = 0; c < 8; ++c)
      if (cell[r][c] != 0 && (cell[r][c] > 0 ? 1 : -1) == turn)
        checkersCollectJumpsFrom(*this, r, c, out, n, maxOut);
  if (n > 0) return n;
  for (int r = 0; r < 8; ++r)
    for (int c = 0; c < 8; ++c)
      if (cell[r][c] != 0 && (cell[r][c] > 0 ? 1 : -1) == turn)
        checkersCollectStepsFrom(*this, r, c, out, n, maxOut);
  return n;
}

int CheckersGame::legalMovesFrom(int r, int c, CheckersMove *out, int maxOut) const {
  CheckersMove all[48];
  int total = legalMoves(all, 48);
  int n = 0;
  for (int i = 0; i < total && n < maxOut; ++i) {
    if (all[i].fromR == r && all[i].fromC == c) out[n++] = all[i];
  }
  return n;
}

bool CheckersGame::makeMove(int fr, int fc, int tr, int tc) {
  CheckersMove moves[48];
  int n = legalMoves(moves, 48);
  int chosen = -1;
  for (int i = 0; i < n; ++i) {
    if (moves[i].fromR == fr && moves[i].fromC == fc && moves[i].toR == tr && moves[i].toC == tc) {
      chosen = i;
      break;
    }
  }
  if (chosen < 0) return false;
  const CheckersMove &m = moves[chosen];
  int8_t p = cell[m.fromR][m.fromC];
  cell[m.fromR][m.fromC] = 0;
  bool jumped = (m.capR >= 0);
  if (jumped) cell[m.capR][m.capC] = 0;

  bool crowned = false;
  if (p == 1 && m.toR == 0) {
    p = 2;
    crowned = true;
  } else if (p == -1 && m.toR == 7) {
    p = -2;
    crowned = true;
  }
  cell[m.toR][m.toC] = p;

  if (jumped && !crowned) {
    CheckersMove more[8];
    int mn = 0;
    checkersCollectJumpsFrom(*this, m.toR, m.toC, more, mn, 8);
    if (mn > 0) {
      chainR = m.toR;
      chainC = m.toC;
      return true; // Same player continues multi-jump
    }
  }
  chainR = chainC = -1;
  turn = (int8_t)-turn;

  CheckersMove reply[2];
  if (legalMoves(reply, 2) == 0) winner = (int8_t)-turn;
  return true;
}

bool CheckersGame::chooseAiMove(uint32_t rngSeed, CheckersMove &out) const {
  CheckersMove moves[48];
  int n = legalMoves(moves, 48);
  if (n == 0) return false;
  uint32_t rng = rngSeed ? rngSeed : 1u;
  int best = -30000;
  int bestIdx = 0;
  for (int i = 0; i < n; ++i) {
    CheckersGame nxt = *this;
    nxt.makeMove(moves[i].fromR, moves[i].fromC, moves[i].toR, moves[i].toC);
    int val = (nxt.turn == turn) ? checkersMinimax(nxt, 3, -30000, 30000) : -checkersMinimax(nxt, 3, -30000, 30000);
    if (val > best || (val == best && (xorshift32(rng) & 1u))) {
      best = val;
      bestIdx = i;
    }
  }
  out = moves[bestIdx];
  return true;
}

// ================================================================== 2. Connect Four
void Connect4Game::reset() {
  memset(cell, 0, sizeof(cell));
  turn = 1;
  winner = 0;
  for (int i = 0; i < 4; ++i) winR[i] = winC[i] = -1;
}

namespace {
bool c4CheckWin(const Connect4Game &g, int8_t player, int8_t wr[4], int8_t wc[4]) {
  static constexpr int8_t kD[4][2] = {{0, 1}, {1, 0}, {1, 1}, {1, -1}};
  for (int r = 0; r < 6; ++r) {
    for (int c = 0; c < 7; ++c) {
      if (g.cell[r][c] != player) continue;
      for (int d = 0; d < 4; ++d) {
        int r3 = r + 3 * kD[d][0], c3 = c + 3 * kD[d][1];
        if (r3 < 0 || r3 >= 6 || c3 < 0 || c3 >= 7) continue;
        bool ok = true;
        for (int k = 1; k < 4; ++k) {
          if (g.cell[r + k * kD[d][0]][c + k * kD[d][1]] != player) {
            ok = false;
            break;
          }
        }
        if (ok) {
          if (wr && wc) {
            for (int k = 0; k < 4; ++k) {
              wr[k] = (int8_t)(r + k * kD[d][0]);
              wc[k] = (int8_t)(c + k * kD[d][1]);
            }
          }
          return true;
        }
      }
    }
  }
  return false;
}

int c4ScoreWindow(int own, int opp) {
  if (own == 4) return 1000;
  if (own == 3 && opp == 0) return 12;
  if (own == 2 && opp == 0) return 3;
  if (opp == 3 && own == 0) return -15;
  if (opp == 2 && own == 0) return -3;
  return 0;
}

int c4Eval(const Connect4Game &g, int8_t me) {
  int sc = 0;
  for (int r = 0; r < 6; ++r)
    if (g.cell[r][3] == me) sc += 4;
  static constexpr int8_t kD[4][2] = {{0, 1}, {1, 0}, {1, 1}, {1, -1}};
  for (int r = 0; r < 6; ++r) {
    for (int c = 0; c < 7; ++c) {
      for (int d = 0; d < 4; ++d) {
        int r3 = r + 3 * kD[d][0], c3 = c + 3 * kD[d][1];
        if (r3 < 0 || r3 >= 6 || c3 < 0 || c3 >= 7) continue;
        int own = 0, opp = 0;
        for (int k = 0; k < 4; ++k) {
          int8_t v = g.cell[r + k * kD[d][0]][c + k * kD[d][1]];
          if (v == me) ++own;
          else if (v == -me) ++opp;
        }
        sc += c4ScoreWindow(own, opp);
      }
    }
  }
  return sc;
}

int c4Negamax(const Connect4Game &g, int depth, int alpha, int beta) {
  if (g.winner == 2) return 0;
  if (g.winner != 0) return (g.winner == g.turn) ? (10000 + depth) : (-10000 - depth);
  if (depth <= 0) return c4Eval(g, g.turn);
  static constexpr int kOrder[7] = {3, 2, 4, 1, 5, 0, 6};
  int best = -20000;
  for (int i = 0; i < 7; ++i) {
    int col = kOrder[i];
    if (!g.canDrop(col)) continue;
    Connect4Game nxt = g;
    nxt.drop(col);
    int v = (nxt.winner != 0)
                ? (nxt.winner == 2 ? 0 : (nxt.winner == g.turn ? (10000 + depth - 1) : (-10000 - depth + 1)))
                : -c4Negamax(nxt, depth - 1, -beta, -alpha);
    if (v > best) best = v;
    if (v > alpha) alpha = v;
    if (alpha >= beta) break;
  }
  return best;
}
} // namespace

int Connect4Game::drop(int col) {
  if (!canDrop(col)) return -1;
  int row = -1;
  for (int r = 5; r >= 0; --r) {
    if (cell[r][col] == 0) {
      row = r;
      break;
    }
  }
  if (row < 0) return -1;
  cell[row][col] = turn;
  if (c4CheckWin(*this, turn, winR, winC)) {
    winner = turn;
  } else {
    bool full = true;
    for (int c = 0; c < 7; ++c)
      if (cell[0][c] == 0) full = false;
    if (full) winner = 2;
    else turn = (int8_t)-turn;
  }
  return row;
}

int Connect4Game::chooseAiCol(uint32_t rngSeed) const {
  if (isOver()) return -1;
  static constexpr int kOrder[7] = {3, 2, 4, 1, 5, 0, 6};
  uint32_t rng = rngSeed ? rngSeed : 1u;
  int bestCol = -1;
  int bestVal = -30000;
  for (int i = 0; i < 7; ++i) {
    int col = kOrder[i];
    if (!canDrop(col)) continue;
    Connect4Game nxt = *this;
    nxt.drop(col);
    int v = (nxt.winner != 0)
                ? (nxt.winner == 2 ? 0 : (nxt.winner == turn ? 10005 : -10005))
                : -c4Negamax(nxt, 4, -30000, 30000);
    if (bestCol < 0 || v > bestVal || (v == bestVal && (xorshift32(rng) & 1u))) {
      bestVal = v;
      bestCol = col;
    }
  }
  return bestCol;
}

// ================================================================== 3. Othello
void OthelloGame::reset() {
  memset(cell, 0, sizeof(cell));
  cell[3][3] = -1;
  cell[3][4] = 1;
  cell[4][3] = 1;
  cell[4][4] = -1;
  turn = 1;
  over = false;
  winner = 0;
  lastPassed = false;
}

int OthelloGame::countFlips(int r, int c, int8_t player) const {
  if (r < 0 || r >= 8 || c < 0 || c >= 8 || cell[r][c] != 0) return 0;
  int total = 0;
  for (int dr = -1; dr <= 1; ++dr) {
    for (int dc = -1; dc <= 1; ++dc) {
      if (dr == 0 && dc == 0) continue;
      int nr = r + dr, nc = c + dc;
      int line = 0;
      while (nr >= 0 && nr < 8 && nc >= 0 && nc < 8 && cell[nr][nc] == -player) {
        ++line;
        nr += dr;
        nc += dc;
      }
      if (line > 0 && nr >= 0 && nr < 8 && nc >= 0 && nc < 8 && cell[nr][nc] == player) total += line;
    }
  }
  return total;
}

bool OthelloGame::hasAnyMove(int8_t player) const {
  for (int r = 0; r < 8; ++r)
    for (int c = 0; c < 8; ++c)
      if (countFlips(r, c, player) > 0) return true;
  return false;
}

void OthelloGame::counts(int &blackOut, int &whiteOut) const {
  blackOut = whiteOut = 0;
  for (int r = 0; r < 8; ++r)
    for (int c = 0; c < 8; ++c) {
      if (cell[r][c] > 0) ++blackOut;
      else if (cell[r][c] < 0) ++whiteOut;
    }
}

bool OthelloGame::play(int r, int c) {
  if (!canPlay(r, c)) return false;
  cell[r][c] = turn;
  for (int dr = -1; dr <= 1; ++dr) {
    for (int dc = -1; dc <= 1; ++dc) {
      if (dr == 0 && dc == 0) continue;
      int nr = r + dr, nc = c + dc;
      int line = 0;
      while (nr >= 0 && nr < 8 && nc >= 0 && nc < 8 && cell[nr][nc] == -turn) {
        ++line;
        nr += dr;
        nc += dc;
      }
      if (line > 0 && nr >= 0 && nr < 8 && nc >= 0 && nc < 8 && cell[nr][nc] == turn) {
        int fr = r + dr, fc = c + dc;
        for (int k = 0; k < line; ++k) {
          cell[fr][fc] = turn;
          fr += dr;
          fc += dc;
        }
      }
    }
  }
  lastPassed = false;
  if (hasAnyMove((int8_t)-turn)) {
    turn = (int8_t)-turn;
  } else if (hasAnyMove(turn)) {
    lastPassed = true; // opponent had no legal move, keep turn
  } else {
    over = true;
    int b = 0, w = 0;
    counts(b, w);
    winner = b > w ? 1 : (w > b ? -1 : 2);
  }
  return true;
}

bool OthelloGame::chooseAiMove(int &outR, int &outC) const {
  static constexpr int8_t kW[8][8] = {
      {100, -20, 10,  5,  5, 10, -20, 100},
      {-20, -40, -2, -2, -2, -2, -40, -20},
      { 10,  -2,  5,  1,  1,  5,  -2,  10},
      {  5,  -2,  1,  1,  1,  1,  -2,   5},
      {  5,  -2,  1,  1,  1,  1,  -2,   5},
      { 10,  -2,  5,  1,  1,  5,  -2,  10},
      {-20, -40, -2, -2, -2, -2, -40, -20},
      {100, -20, 10,  5,  5, 10, -20, 100},
  };
  int best = -10000;
  bool found = false;
  for (int r = 0; r < 8; ++r) {
    for (int c = 0; c < 8; ++c) {
      int flips = countFlips(r, c, turn);
      if (flips <= 0) continue;
      int sc = kW[r][c] * 3 + flips * 2;
      if (!found || sc > best) {
        best = sc;
        outR = r;
        outC = c;
        found = true;
      }
    }
  }
  return found;
}

// ================================================================== 4. Mancala
void MancalaGame::reset() {
  for (int i = 0; i < 14; ++i) pits[i] = (i == 6 || i == 13) ? 0 : 4;
  turn = 0;
  over = false;
  winner = -1;
  extraTurn = false;
}

bool MancalaGame::canSow(int pit) const {
  if (over) return false;
  if (turn == 0) return pit >= 0 && pit <= 5 && pits[pit] > 0;
  return pit >= 7 && pit <= 12 && pits[pit] > 0;
}

bool MancalaGame::sow(int pit) {
  if (!canSow(pit)) return false;
  int seeds = pits[pit];
  pits[pit] = 0;
  int ownStore = (turn == 0) ? 6 : 13;
  int oppStore = (turn == 0) ? 13 : 6;

  int idx = pit;
  while (seeds > 0) {
    idx = (idx + 1) % 14;
    if (idx == oppStore) continue;
    ++pits[idx];
    --seeds;
  }

  extraTurn = (idx == ownStore);
  // Capture opposite pit if last seed landed in own empty pit (now has 1 seed)
  bool inOwnSide = (turn == 0) ? (idx >= 0 && idx <= 5) : (idx >= 7 && idx <= 12);
  if (inOwnSide && pits[idx] == 1) {
    int opp = 12 - idx;
    if (pits[opp] > 0) {
      pits[ownStore] = (uint8_t)(pits[ownStore] + pits[opp] + 1);
      pits[opp] = 0;
      pits[idx] = 0;
    }
  }

  // Check if either side is empty
  int sum0 = 0, sum1 = 0;
  for (int i = 0; i < 6; ++i) sum0 += pits[i];
  for (int i = 7; i < 13; ++i) sum1 += pits[i];
  if (sum0 == 0 || sum1 == 0) {
    for (int i = 0; i < 6; ++i) {
      pits[6] = (uint8_t)(pits[6] + pits[i]);
      pits[i] = 0;
    }
    for (int i = 7; i < 13; ++i) {
      pits[13] = (uint8_t)(pits[13] + pits[i]);
      pits[i] = 0;
    }
    over = true;
    winner = pits[6] > pits[13] ? 0 : (pits[13] > pits[6] ? 1 : 2);
    extraTurn = false;
  } else if (!extraTurn) {
    turn = (int8_t)(1 - turn);
  }
  return true;
}

namespace {
int mancalaSearch(const MancalaGame &g, int depth, int alpha, int beta) {
  if (g.over || depth <= 0) {
    int diff = (int)g.pits[6] - (int)g.pits[13];
    return g.turn == 0 ? diff : -diff;
  }
  int lo = g.turn == 0 ? 0 : 7;
  int hi = lo + 6;
  int best = -1000;
  for (int p = lo; p < hi; ++p) {
    if (!g.canSow(p)) continue;
    MancalaGame nxt = g;
    nxt.sow(p);
    int v = (nxt.turn == g.turn) ? mancalaSearch(nxt, depth - 1, alpha, beta)
                                 : -mancalaSearch(nxt, depth - 1, -beta, -alpha);
    if (v > best) best = v;
    if (v > alpha) alpha = v;
    if (alpha >= beta) break;
  }
  return best;
}
} // namespace

int MancalaGame::chooseAiPit() const {
  if (over) return -1;
  int lo = turn == 0 ? 0 : 7;
  int bestPit = -1;
  int bestVal = -10000;
  for (int p = lo; p < lo + 6; ++p) {
    if (!canSow(p)) continue;
    MancalaGame nxt = *this;
    nxt.sow(p);
    int v = (nxt.turn == turn) ? mancalaSearch(nxt, 4, -1000, 1000) : -mancalaSearch(nxt, 4, -1000, 1000);
    if (bestPit < 0 || v > bestVal) {
      bestVal = v;
      bestPit = p;
    }
  }
  return bestPit;
}

// ================================================================== 5. Gomoku
void GomokuGame::reset() {
  memset(cell, 0, sizeof(cell));
  turn = 1;
  winner = 0;
  lastR = lastC = -1;
  for (int i = 0; i < 5; ++i) winR[i] = winC[i] = -1;
}

bool GomokuGame::play(int r, int c) {
  if (isOver() || r < 0 || r >= kN || c < 0 || c >= kN || cell[r][c] != 0) return false;
  cell[r][c] = turn;
  lastR = (int8_t)r;
  lastC = (int8_t)c;

  static constexpr int8_t kD[4][2] = {{0, 1}, {1, 0}, {1, 1}, {1, -1}};
  for (int d = 0; d < 4; ++d) {
    int dr = kD[d][0], dc = kD[d][1];
    int neg = 0, pos = 0;
    while (r - (neg + 1) * dr >= 0 && r - (neg + 1) * dr < kN && c - (neg + 1) * dc >= 0 &&
           c - (neg + 1) * dc < kN && cell[r - (neg + 1) * dr][c - (neg + 1) * dc] == turn) {
      ++neg;
    }
    while (r + (pos + 1) * dr >= 0 && r + (pos + 1) * dr < kN && c + (pos + 1) * dc >= 0 &&
           c + (pos + 1) * dc < kN && cell[r + (pos + 1) * dr][c + (pos + 1) * dc] == turn) {
      ++pos;
    }
    if (1 + neg + pos >= 5) {
      winner = turn;
      int sr = r - neg * dr, sc = c - neg * dc;
      for (int k = 0; k < 5; ++k) {
        winR[k] = (int8_t)(sr + k * dr);
        winC[k] = (int8_t)(sc + k * dc);
      }
      return true;
    }
  }

  bool emptyLeft = false;
  for (int i = 0; i < kN && !emptyLeft; ++i)
    for (int j = 0; j < kN; ++j)
      if (cell[i][j] == 0) emptyLeft = true;
  if (!emptyLeft) winner = 2;
  else turn = (int8_t)-turn;
  return true;
}

namespace {
int gomokuLineScore(const GomokuGame &g, int r, int c, int8_t who) {
  static constexpr int8_t kD[4][2] = {{0, 1}, {1, 0}, {1, 1}, {1, -1}};
  int score = 0;
  for (int d = 0; d < 4; ++d) {
    int dr = kD[d][0], dc = kD[d][1];
    int cnt = 1;
    int open = 0;
    int nr = r + dr, nc = c + dc;
    while (nr >= 0 && nr < GomokuGame::kN && nc >= 0 && nc < GomokuGame::kN && g.cell[nr][nc] == who) {
      ++cnt;
      nr += dr;
      nc += dc;
    }
    if (nr >= 0 && nr < GomokuGame::kN && nc >= 0 && nc < GomokuGame::kN && g.cell[nr][nc] == 0) ++open;

    nr = r - dr;
    nc = c - dc;
    while (nr >= 0 && nr < GomokuGame::kN && nc >= 0 && nc < GomokuGame::kN && g.cell[nr][nc] == who) {
      ++cnt;
      nr -= dr;
      nc -= dc;
    }
    if (nr >= 0 && nr < GomokuGame::kN && nc >= 0 && nc < GomokuGame::kN && g.cell[nr][nc] == 0) ++open;

    if (cnt >= 5) score += 100000;
    else if (cnt == 4 && open == 2) score += 12000;
    else if (cnt == 4 && open == 1) score += 2500;
    else if (cnt == 3 && open == 2) score += 1500;
    else if (cnt == 3 && open == 1) score += 250;
    else if (cnt == 2 && open == 2) score += 120;
    else if (cnt == 2 && open == 1) score += 20;
  }
  return score;
}
} // namespace

bool GomokuGame::chooseAiMove(uint32_t rngSeed, int &outR, int &outC) const {
  if (isOver()) return false;
  uint32_t rng = rngSeed ? rngSeed : 1u;
  int best = -1;
  bool found = false;
  for (int r = 0; r < kN; ++r) {
    for (int c = 0; c < kN; ++c) {
      if (cell[r][c] != 0) continue;
      int atk = gomokuLineScore(*this, r, c, turn);
      int def = gomokuLineScore(*this, r, c, (int8_t)-turn);
      int center = 10 - (r > 5 ? r - 5 : 5 - r) - (c > 5 ? c - 5 : 5 - c);
      int sc = atk * 11 / 10 + def + center;
      if (!found || sc > best || (sc == best && (xorshift32(rng) & 1u))) {
        best = sc;
        outR = r;
        outC = c;
        found = true;
      }
    }
  }
  return found;
}

// ================================================================== 6. Tic-Tac-Toe
void TicTacToeGame::reset() {
  memset(cell, 0, sizeof(cell));
  turn = 1;
  winner = 0;
  winLine[0] = winLine[1] = winLine[2] = -1;
}

namespace {
constexpr int8_t kTttLines[8][3] = {
    {0, 1, 2}, {3, 4, 5}, {6, 7, 8}, {0, 3, 6}, {1, 4, 7}, {2, 5, 8}, {0, 4, 8}, {2, 4, 6},
};

int tttMinimax(const TicTacToeGame &g, int depth) {
  if (g.winner == 2) return 0;
  if (g.winner != 0) return g.winner == g.turn ? (20 - depth) : (depth - 20);
  int best = -100;
  for (int i = 0; i < 9; ++i) {
    if (g.cell[i] != 0) continue;
    TicTacToeGame nxt = g;
    nxt.play(i);
    int v = (nxt.winner != 0)
                ? (nxt.winner == 2 ? 0 : (nxt.winner == g.turn ? (20 - depth) : (depth - 20)))
                : -tttMinimax(nxt, depth + 1);
    if (v > best) best = v;
  }
  return best;
}
} // namespace

bool TicTacToeGame::play(int idx) {
  if (isOver() || idx < 0 || idx >= 9 || cell[idx] != 0) return false;
  cell[idx] = turn;
  for (int l = 0; l < 8; ++l) {
    int a = kTttLines[l][0], b = kTttLines[l][1], c = kTttLines[l][2];
    if (cell[a] == turn && cell[b] == turn && cell[c] == turn) {
      winner = turn;
      winLine[0] = (int8_t)a;
      winLine[1] = (int8_t)b;
      winLine[2] = (int8_t)c;
      return true;
    }
  }
  bool full = true;
  for (int i = 0; i < 9; ++i)
    if (cell[i] == 0) full = false;
  if (full) winner = 2;
  else turn = (int8_t)-turn;
  return true;
}

int TicTacToeGame::chooseAiMove(bool unbeatable, uint32_t rngSeed) const {
  if (isOver()) return -1;
  uint32_t rng = rngSeed ? rngSeed : 1u;
  if (!unbeatable) {
    int empty[9], n = 0;
    for (int i = 0; i < 9; ++i)
      if (cell[i] == 0) empty[n++] = i;
    return n > 0 ? empty[xorshift32(rng) % (uint32_t)n] : -1;
  }
  int best = -100;
  int bestIdx = -1;
  for (int i = 0; i < 9; ++i) {
    if (cell[i] != 0) continue;
    TicTacToeGame nxt = *this;
    nxt.play(i);
    int v = (nxt.winner != 0)
                ? (nxt.winner == 2 ? 0 : (nxt.winner == turn ? 21 : -21))
                : -tttMinimax(nxt, 1);
    if (bestIdx < 0 || v > best || (v == best && (xorshift32(rng) & 1u))) {
      best = v;
      bestIdx = i;
    }
  }
  return bestIdx;
}

// ================================================================== 7. Dots & Boxes
void DotsBoxesGame::reset() {
  memset(hEdge, 0, sizeof(hEdge));
  memset(vEdge, 0, sizeof(vEdge));
  memset(box, 0, sizeof(box));
  turn = 1;
  score[0] = score[1] = 0;
  winner = 0;
}

int DotsBoxesGame::claimEdge(bool horiz, int r, int c) {
  if (isOver()) return -1;
  if (horiz) {
    if (r < 0 || r > kBoxes || c < 0 || c >= kBoxes || hEdge[r][c] != 0) return -1;
    hEdge[r][c] = (uint8_t)turn;
  } else {
    if (r < 0 || r >= kBoxes || c < 0 || c > kBoxes || vEdge[r][c] != 0) return -1;
    vEdge[r][c] = (uint8_t)turn;
  }

  int gained = 0;
  for (int br = 0; br < kBoxes; ++br) {
    for (int bc = 0; bc < kBoxes; ++bc) {
      if (box[br][bc] != 0) continue;
      if (hEdge[br][bc] && hEdge[br + 1][bc] && vEdge[br][bc] && vEdge[br][bc + 1]) {
        box[br][bc] = (uint8_t)turn;
        ++score[turn - 1];
        ++gained;
      }
    }
  }

  if (score[0] + score[1] >= kBoxes * kBoxes) {
    winner = score[0] > score[1] ? 1 : (score[1] > score[0] ? 2 : 3);
  } else if (gained == 0) {
    turn = (int8_t)(3 - turn);
  }
  return gained;
}

bool DotsBoxesGame::chooseAiEdge(uint32_t rngSeed, bool &outHoriz, int &outR, int &outC) const {
  if (isOver()) return false;
  uint32_t rng = rngSeed ? rngSeed : 1u;

  auto boxSides = [&](int br, int bc) {
    int s = 0;
    if (hEdge[br][bc]) ++s;
    if (hEdge[br + 1][bc]) ++s;
    if (vEdge[br][bc]) ++s;
    if (vEdge[br][bc + 1]) ++s;
    return s;
  };

  int bestPriority = -100;
  bool found = false;

  auto evalEdge = [&](bool h, int r, int c) {
    int completes = 0;
    int givesThird = 0;
    if (h) {
      if (r > 0) {
        int s = boxSides(r - 1, c);
        if (s == 3) ++completes;
        else if (s == 2) ++givesThird;
      }
      if (r < kBoxes) {
        int s = boxSides(r, c);
        if (s == 3) ++completes;
        else if (s == 2) ++givesThird;
      }
    } else {
      if (c > 0) {
        int s = boxSides(r, c - 1);
        if (s == 3) ++completes;
        else if (s == 2) ++givesThird;
      }
      if (c < kBoxes) {
        int s = boxSides(r, c);
        if (s == 3) ++completes;
        else if (s == 2) ++givesThird;
      }
    }
    int prio = completes > 0 ? (100 + completes * 10) : (givesThird == 0 ? 50 : (10 - givesThird * 5));
    if (!found || prio > bestPriority || (prio == bestPriority && (xorshift32(rng) & 1u))) {
      bestPriority = prio;
      outHoriz = h;
      outR = r;
      outC = c;
      found = true;
    }
  };

  for (int r = 0; r <= kBoxes; ++r)
    for (int c = 0; c < kBoxes; ++c)
      if (!hEdge[r][c]) evalEdge(true, r, c);
  for (int r = 0; r < kBoxes; ++r)
    for (int c = 0; c <= kBoxes; ++c)
      if (!vEdge[r][c]) evalEdge(false, r, c);
  return found;
}

// ================================================================== 8. Nine Men's Morris
namespace {
// 24 nodes: outer 0..7, mid 8..15, inner 16..23 (0=TL,1=T,2=TR,3=R,4=BR,5=B,6=BL,7=L)
constexpr int8_t kMorrisCoords[24][2] = {
    // Outer ring (0..7)
    {0, 0}, {0, 3}, {0, 6}, {3, 6}, {6, 6}, {6, 3}, {6, 0}, {3, 0},
    // Middle ring (8..15)
    {1, 1}, {1, 3}, {1, 5}, {3, 5}, {5, 5}, {5, 3}, {5, 1}, {3, 1},
    // Inner ring (16..23)
    {2, 2}, {2, 3}, {2, 4}, {3, 4}, {4, 4}, {4, 3}, {4, 2}, {3, 2},
};

constexpr int8_t kMorrisMills[16][3] = {
    {0, 1, 2},   {2, 3, 4},   {4, 5, 6},   {6, 7, 0},
    {8, 9, 10},  {10, 11, 12},{12, 13, 14},{14, 15, 8},
    {16, 17, 18},{18, 19, 20},{20, 21, 22},{22, 23, 16},
    {1, 9, 17},  {3, 11, 19}, {5, 13, 21}, {7, 15, 23},
};
} // namespace

void MorrisGame::nodeGridCoord(int pos, int &outR, int &outC) {
  if (pos < 0 || pos >= 24) {
    outR = outC = 3;
    return;
  }
  outR = kMorrisCoords[pos][0];
  outC = kMorrisCoords[pos][1];
}

bool MorrisGame::areAdjacent(int a, int b) {
  if (a < 0 || a >= 24 || b < 0 || b >= 24 || a == b) return false;
  int ra = a / 8, rb = b / 8;
  int ia = a % 8, ib = b % 8;
  if (ra == rb) {
    int diff = (ia - ib + 8) % 8;
    return diff == 1 || diff == 7;
  }
  if (ia == ib && (ia % 2 == 1)) {
    int dr = ra - rb;
    return dr == 1 || dr == -1;
  }
  return false;
}

void MorrisGame::reset() {
  memset(node, 0, sizeof(node));
  toPlace[0] = toPlace[1] = 9;
  turn = 1;
  mustRemove = false;
  winner = 0;
}

int MorrisGame::countPieces(int8_t player) const {
  int n = 0;
  for (int i = 0; i < 24; ++i)
    if (node[i] == player) ++n;
  return n;
}

bool MorrisGame::isInMill(int pos, int8_t player) const {
  for (int m = 0; m < 16; ++m) {
    if (kMorrisMills[m][0] == pos || kMorrisMills[m][1] == pos || kMorrisMills[m][2] == pos) {
      if (node[kMorrisMills[m][0]] == player && node[kMorrisMills[m][1]] == player &&
          node[kMorrisMills[m][2]] == player) {
        return true;
      }
    }
  }
  return false;
}

bool MorrisGame::canRemove(int pos) const {
  if (!mustRemove || pos < 0 || pos >= 24 || node[pos] != -turn) return false;
  if (!isInMill(pos, (int8_t)-turn)) return true;
  // Allowed to remove from a mill only if ALL opponent pieces are in mills
  for (int i = 0; i < 24; ++i) {
    if (node[i] == -turn && !isInMill(i, (int8_t)-turn)) return false;
  }
  return true;
}

bool MorrisGame::hasAnyMove(int8_t player) const {
  if (toPlace[player > 0 ? 0 : 1] > 0) return true;
  if (countPieces(player) < 3) return false;
  if (canFly(player)) {
    for (int i = 0; i < 24; ++i)
      if (node[i] == 0) return true;
    return false;
  }
  for (int i = 0; i < 24; ++i) {
    if (node[i] != player) continue;
    for (int j = 0; j < 24; ++j)
      if (node[j] == 0 && areAdjacent(i, j)) return true;
  }
  return false;
}

bool MorrisGame::place(int pos) {
  int idx = turn > 0 ? 0 : 1;
  if (isOver() || mustRemove || toPlace[idx] <= 0) return false;
  if (pos < 0 || pos >= 24 || node[pos] != 0) return false;
  node[pos] = turn;
  --toPlace[idx];
  if (isInMill(pos, turn)) {
    mustRemove = true;
    return true;
  }
  turn = (int8_t)-turn;
  if (!hasAnyMove(turn)) winner = (int8_t)-turn;
  return true;
}

bool MorrisGame::slide(int from, int to) {
  int idx = turn > 0 ? 0 : 1;
  if (isOver() || mustRemove || toPlace[idx] > 0) return false;
  if (from < 0 || from >= 24 || to < 0 || to >= 24) return false;
  if (node[from] != turn || node[to] != 0) return false;
  if (!canFly(turn) && !areAdjacent(from, to)) return false;
  node[from] = 0;
  node[to] = turn;
  if (isInMill(to, turn)) {
    mustRemove = true;
    return true;
  }
  turn = (int8_t)-turn;
  if (!hasAnyMove(turn)) winner = (int8_t)-turn;
  return true;
}

bool MorrisGame::removePiece(int pos) {
  if (!canRemove(pos)) return false;
  node[pos] = 0;
  mustRemove = false;
  int8_t opp = (int8_t)-turn;
  int oppIdx = opp > 0 ? 0 : 1;
  if (toPlace[oppIdx] == 0 && (countPieces(opp) < 3 || !hasAnyMove(opp))) {
    winner = turn;
  } else {
    turn = opp;
  }
  return true;
}

bool MorrisGame::stepAi(uint32_t rngSeed) {
  if (isOver()) return false;
  uint32_t rng = rngSeed ? rngSeed : 1u;
  if (mustRemove) {
    int best = -1;
    for (int i = 0; i < 24; ++i) {
      if (!canRemove(i)) continue;
      if (best < 0 || (xorshift32(rng) & 1u)) best = i;
    }
    return best >= 0 && removePiece(best);
  }
  int idx = turn > 0 ? 0 : 1;
  if (toPlace[idx] > 0) {
    // Prefer forming a mill, blocking opponent mill, or high-degree intersections
    int bestPos = -1, bestSc = -1000;
    for (int i = 0; i < 24; ++i) {
      if (node[i] != 0) continue;
      int sc = ((i % 2 == 1) ? 12 : 4);
      MorrisGame test = *this;
      test.node[i] = turn;
      if (test.isInMill(i, turn)) sc += 200;
      test.node[i] = (int8_t)-turn;
      if (test.isInMill(i, (int8_t)-turn)) sc += 150;
      if (bestPos < 0 || sc > bestSc || (sc == bestSc && (xorshift32(rng) & 1u))) {
        bestSc = sc;
        bestPos = i;
      }
    }
    return bestPos >= 0 && place(bestPos);
  }
  bool fly = canFly(turn);
  int bestF = -1, bestT = -1, bestSc = -1000;
  for (int f = 0; f < 24; ++f) {
    if (node[f] != turn) continue;
    for (int t = 0; t < 24; ++t) {
      if (node[t] != 0) continue;
      if (!fly && !areAdjacent(f, t)) continue;
      MorrisGame test = *this;
      test.node[f] = 0;
      test.node[t] = turn;
      int sc = (t % 2 == 1) ? 10 : 4;
      if (test.isInMill(t, turn)) sc += 200;
      if (bestF < 0 || sc > bestSc || (sc == bestSc && (xorshift32(rng) & 1u))) {
        bestSc = sc;
        bestF = f;
        bestT = t;
      }
    }
  }
  return bestF >= 0 && slide(bestF, bestT);
}

// ================================================================== 9. Snakes & Ladders
const SnakeLadderJump SnakesLaddersGame::kJumps[kJumpCount] = {
    // 8 Ladders (from < to)
    {4, 25},  {13, 46}, {33, 49}, {42, 63}, {50, 69}, {62, 81}, {74, 92}, {85, 97},
    // 8 Snakes (from > to)
    {27, 5},  {40, 3},  {43, 18}, {54, 31}, {66, 45}, {76, 58}, {89, 53}, {99, 41},
};

void SnakesLaddersGame::reset(int players, const bool bots[4], uint32_t seed) {
  if (players < 2) players = 2;
  if (players > 4) players = 4;
  playerCount = (int8_t)players;
  rng = seed ? seed : 0x77112233u;
  for (int i = 0; i < 4; ++i) {
    pos[i] = 1;
    isBot[i] = (i < players && bots) ? bots[i] : (i > 0);
  }
  turn = 0;
  lastDice = 0;
  winner = -1;
  snprintf(lastAction, sizeof(lastAction), "Player 1's turn - Roll!");
}

int SnakesLaddersGame::rollAndMove(int forcedDice) {
  if (isOver()) return 0;
  int d = (forcedDice >= 1 && forcedDice <= 6) ? forcedDice : (int)(xorshift32(rng) % 6) + 1;
  lastDice = (int8_t)d;
  int p = turn;
  int next = (int)pos[p] + d;
  if (next > 100) next = 100 - (next - 100); // bounce back from 100

  const char *note = "";
  for (int i = 0; i < kJumpCount; ++i) {
    if (kJumps[i].from == next) {
      note = (kJumps[i].to > next) ? " - Ladder!" : " - Snake!";
      next = kJumps[i].to;
      break;
    }
  }
  pos[p] = (uint8_t)next;
  if (next == 100) {
    winner = (int8_t)p;
    snprintf(lastAction, sizeof(lastAction), "P%d rolled %d -> 100 and WINS!", p + 1, d);
    return d;
  }
  if (d == 6) {
    snprintf(lastAction, sizeof(lastAction), "P%d rolled 6 -> %d%s Bonus!", p + 1, next, note);
  } else {
    snprintf(lastAction, sizeof(lastAction), "P%d rolled %d -> %d%s", p + 1, d, next, note);
    turn = (int8_t)((turn + 1) % playerCount);
  }
  return d;
}

void SnakesLaddersGame::cellToRowCol(int cell1to100, int &outR, int &outC) {
  if (cell1to100 < 1) cell1to100 = 1;
  if (cell1to100 > 100) cell1to100 = 100;
  int idx = cell1to100 - 1;
  int rowFromBottom = idx / 10;
  int col = idx % 10;
  if (rowFromBottom & 1) col = 9 - col; // boustrophedon (zig-zag)
  outR = 9 - rowFromBottom;
  outC = col;
}

// ================================================================== 10. Battleship
constexpr uint8_t BattleshipGame::kShipLens[kShipCount];

uint32_t BattleshipGame::nextRand() { return xorshift32(rng); }

void BattleshipGame::placeRandomFleet(uint8_t grid[kN][kN]) {
  memset(grid, 0, kN * kN);
  for (int s = 0; s < kShipCount; ++s) {
    int len = kShipLens[s];
    bool placed = false;
    for (int tries = 0; tries < 200 && !placed; ++tries) {
      bool horiz = (nextRand() & 1u) != 0;
      int r = (int)(nextRand() % (uint32_t)(horiz ? kN : (kN - len + 1)));
      int c = (int)(nextRand() % (uint32_t)(horiz ? (kN - len + 1) : kN));
      bool ok = true;
      for (int k = 0; k < len; ++k) {
        int rr = r + (horiz ? 0 : k);
        int cc = c + (horiz ? k : 0);
        if (grid[rr][cc] != 0) {
          ok = false;
          break;
        }
      }
      if (ok) {
        for (int k = 0; k < len; ++k) {
          int rr = r + (horiz ? 0 : k);
          int cc = c + (horiz ? k : 0);
          grid[rr][cc] = (uint8_t)(s + 1);
        }
        placed = true;
      }
    }
  }
}

void BattleshipGame::reset(uint32_t seed) {
  rng = seed ? seed : 0xCAFEBABEu;
  memset(shotsOnEnemy, 0, sizeof(shotsOnEnemy));
  memset(shotsOnPlayer, 0, sizeof(shotsOnPlayer));
  winner = 0;
  placeRandomFleet(playerShip);
  placeRandomFleet(enemyShip);
}

void BattleshipGame::randomizePlayerFleet(uint32_t seed) {
  if (seed) rng = seed;
  placeRandomFleet(playerShip);
}

bool BattleshipGame::isShipSunk(bool enemy, uint8_t shipId) const {
  if (shipId == 0) return false;
  const uint8_t(&ships)[kN][kN] = enemy ? enemyShip : playerShip;
  const uint8_t(&shots)[kN][kN] = enemy ? shotsOnEnemy : shotsOnPlayer;
  bool seen = false;
  for (int r = 0; r < kN; ++r) {
    for (int c = 0; c < kN; ++c) {
      if (ships[r][c] == shipId) {
        seen = true;
        if (shots[r][c] != 2) return false;
      }
    }
  }
  return seen;
}

int BattleshipGame::shipsRemaining(bool enemy) const {
  int rem = 0;
  for (uint8_t s = 1; s <= kShipCount; ++s)
    if (!isShipSunk(enemy, s)) ++rem;
  return rem;
}

int BattleshipGame::playerFire(int r, int c) {
  if (isOver() || r < 0 || r >= kN || c < 0 || c >= kN || shotsOnEnemy[r][c] != 0) return -1;
  uint8_t sid = enemyShip[r][c];
  if (sid == 0) {
    shotsOnEnemy[r][c] = 1;
    return 0;
  }
  shotsOnEnemy[r][c] = 2;
  bool sunk = isShipSunk(true, sid);
  if (shipsRemaining(true) == 0) winner = 1;
  return sunk ? 2 : 1;
}

int BattleshipGame::enemyFire(int &outR, int &outC) {
  if (isOver()) return -1;
  // Hunt-and-target: look for cells adjacent to an unsunk hit
  static constexpr int8_t kD[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
  int candR[64], candC[64], candN = 0;
  for (int r = 0; r < kN; ++r) {
    for (int c = 0; c < kN; ++c) {
      if (shotsOnPlayer[r][c] == 2 && !isShipSunk(false, playerShip[r][c])) {
        for (int d = 0; d < 4; ++d) {
          int nr = r + kD[d][0], nc = c + kD[d][1];
          if (nr >= 0 && nr < kN && nc >= 0 && nc < kN && shotsOnPlayer[nr][nc] == 0) {
            candR[candN] = nr;
            candC[candN] = nc;
            ++candN;
          }
        }
      }
    }
  }
  if (candN == 0) {
    // Checkerboard search first, then any unshot cell
    for (int pass = 0; pass < 2 && candN == 0; ++pass) {
      for (int r = 0; r < kN; ++r) {
        for (int c = 0; c < kN; ++c) {
          if (shotsOnPlayer[r][c] == 0 && (pass == 1 || ((r + c) & 1) == 0)) {
            candR[candN] = r;
            candC[candN] = c;
            ++candN;
          }
        }
      }
    }
  }
  if (candN == 0) return -1;
  int pick = (int)(nextRand() % (uint32_t)candN);
  outR = candR[pick];
  outC = candC[pick];
  uint8_t sid = playerShip[outR][outC];
  if (sid == 0) {
    shotsOnPlayer[outR][outC] = 1;
    return 0;
  }
  shotsOnPlayer[outR][outC] = 2;
  bool sunk = isShipSunk(false, sid);
  if (shipsRemaining(false) == 0) winner = -1;
  return sunk ? 2 : 1;
}

// ================================================================== 11. Minesweeper
void MinesweeperGame::reset(int r, int c, int mines, uint32_t seed) {
  rows = (int8_t)(r < 5 ? 5 : (r > kMaxN ? kMaxN : r));
  cols = (int8_t)(c < 5 ? 5 : (c > kMaxN ? kMaxN : c));
  int maxM = rows * cols - 9;
  if (maxM < 1) maxM = 1;
  mineCount = (int8_t)(mines < 1 ? 1 : (mines > maxM ? maxM : mines));
  minesPlaced = false;
  status = 0;
  rng = seed ? seed : 0x31415926u;
  memset(mine, 0, sizeof(mine));
  memset(adj, 0, sizeof(adj));
  memset(state, 0, sizeof(state));
}

void MinesweeperGame::placeMinesAvoiding(int safeR, int safeC) {
  int placed = 0;
  int tries = 0;
  while (placed < mineCount && tries < 2000) {
    ++tries;
    int r = (int)(xorshift32(rng) % (uint32_t)rows);
    int c = (int)(xorshift32(rng) % (uint32_t)cols);
    if (mine[r][c]) continue;
    int dr = r - safeR, dc = c - safeC;
    if (dr >= -1 && dr <= 1 && dc >= -1 && dc <= 1) continue;
    mine[r][c] = 1;
    ++placed;
  }
  for (int r = 0; r < rows; ++r) {
    for (int c = 0; c < cols; ++c) {
      uint8_t cnt = 0;
      for (int dr = -1; dr <= 1; ++dr)
        for (int dc = -1; dc <= 1; ++dc) {
          int nr = r + dr, nc = c + dc;
          if (nr >= 0 && nr < rows && nc >= 0 && nc < cols && mine[nr][nc]) ++cnt;
        }
      adj[r][c] = cnt;
    }
  }
  minesPlaced = true;
}

void MinesweeperGame::checkWin() {
  for (int r = 0; r < rows; ++r)
    for (int c = 0; c < cols; ++c)
      if (!mine[r][c] && state[r][c] != 1) return;
  status = 1;
}

bool MinesweeperGame::reveal(int r, int c) {
  if (isOver() || r < 0 || r >= rows || c < 0 || c >= cols) return false;
  if (state[r][c] != 0) return false;
  if (!minesPlaced) placeMinesAvoiding(r, c);
  if (mine[r][c]) {
    state[r][c] = 1;
    status = -1;
    return true;
  }
  // BFS flood-fill for zero cells
  int8_t qR[128], qC[128];
  int head = 0, tail = 0;
  state[r][c] = 1;
  qR[tail] = (int8_t)r;
  qC[tail] = (int8_t)c;
  ++tail;
  while (head < tail) {
    int cr = qR[head], cc = qC[head];
    ++head;
    if (adj[cr][cc] != 0) continue;
    for (int dr = -1; dr <= 1; ++dr) {
      for (int dc = -1; dc <= 1; ++dc) {
        int nr = cr + dr, nc = cc + dc;
        if (nr < 0 || nr >= rows || nc < 0 || nc >= cols) continue;
        if (state[nr][nc] == 0 && !mine[nr][nc] && tail < 128) {
          state[nr][nc] = 1;
          qR[tail] = (int8_t)nr;
          qC[tail] = (int8_t)nc;
          ++tail;
        }
      }
    }
  }
  checkWin();
  return true;
}

void MinesweeperGame::toggleFlag(int r, int c) {
  if (isOver() || r < 0 || r >= rows || c < 0 || c >= cols) return;
  if (state[r][c] == 0) state[r][c] = 2;
  else if (state[r][c] == 2) state[r][c] = 0;
}

bool MinesweeperGame::chord(int r, int c) {
  if (isOver() || r < 0 || r >= rows || c < 0 || c >= cols) return false;
  if (state[r][c] != 1 || adj[r][c] == 0) return false;
  int fl = 0;
  for (int dr = -1; dr <= 1; ++dr)
    for (int dc = -1; dc <= 1; ++dc) {
      int nr = r + dr, nc = c + dc;
      if (nr >= 0 && nr < rows && nc >= 0 && nc < cols && state[nr][nc] == 2) ++fl;
    }
  if (fl != adj[r][c]) return false;
  bool changed = false;
  for (int dr = -1; dr <= 1; ++dr)
    for (int dc = -1; dc <= 1; ++dc) {
      int nr = r + dr, nc = c + dc;
      if (nr >= 0 && nr < rows && nc >= 0 && nc < cols && state[nr][nc] == 0) {
        if (reveal(nr, nc)) changed = true;
      }
    }
  return changed;
}

int MinesweeperGame::flagsPlaced() const {
  int f = 0;
  for (int r = 0; r < rows; ++r)
    for (int c = 0; c < cols; ++c)
      if (state[r][c] == 2) ++f;
  return f;
}

// ================================================================== 12. Memory Match
void MemoryGame::reset(int cardCount, bool is2P, uint32_t seed) {
  total = (int8_t)((cardCount >= 20) ? 20 : 16);
  twoPlayer = is2P;
  turn = 0;
  moves = 0;
  score[0] = score[1] = 0;
  pick1 = pick2 = -1;
  over = false;
  memset(matched, 0, sizeof(matched));
  for (int i = 0; i < total; ++i) symbol[i] = (uint8_t)(i / 2);
  uint32_t rng = seed ? seed : 0xABCD1234u;
  for (int i = total - 1; i > 0; --i) {
    int j = (int)(xorshift32(rng) % (uint32_t)(i + 1));
    uint8_t t = symbol[i];
    symbol[i] = symbol[j];
    symbol[j] = t;
  }
}

int MemoryGame::flip(int idx) {
  if (over || idx < 0 || idx >= total || matched[idx]) return 0;
  if (pick1 == idx || pick2 >= 0) return 0;
  if (pick1 < 0) {
    pick1 = (int8_t)idx;
    return 1;
  }
  pick2 = (int8_t)idx;
  ++moves;
  if (symbol[pick1] == symbol[pick2]) {
    matched[pick1] = matched[pick2] = 1;
    ++score[turn];
    pick1 = pick2 = -1;
    bool all = true;
    for (int i = 0; i < total; ++i)
      if (!matched[i]) all = false;
    if (all) over = true;
    return 2;
  }
  return -1; // mismatch: UI shows both briefly then calls resolveMismatch()
}

void MemoryGame::resolveMismatch() {
  if (pick1 >= 0 && pick2 >= 0) {
    pick1 = pick2 = -1;
    if (twoPlayer) turn = (int8_t)(1 - turn);
  }
}

// ================================================================== 13. Peg Solitaire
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

// ================================================================== 14. Lights Out
void LightsOutGame::reset(uint8_t lvl, uint32_t seed) {
  memset(cell, 0, sizeof(cell));
  level = lvl < 1 ? 1 : lvl;
  rng = seed ? seed : 0x10101010u;
  int presses = 4 + (level > 12 ? 12 : level);
  for (int i = 0; i < presses; ++i) {
    int r = (int)(xorshift32(rng) % 5);
    int c = (int)(xorshift32(rng) % 5);
    press(r, c);
  }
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

// ================================================================== 15. Mastermind
void MastermindGame::reset(uint32_t seed) {
  uint32_t rng = seed ? seed : 0x5EC4E711u;
  for (int i = 0; i < kCols; ++i) secret[i] = (uint8_t)(xorshift32(rng) % kColors);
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
