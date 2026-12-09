#include "GameView.h"

#include <new>
#include <stdio.h>
#include <string.h>

#include "AppKit.h"
#include "AudioService.h"
#include "Theme.h"
#include "Widgets.h"
#include "os_logic/boardgames.h"

namespace gamesui {
namespace {

using namespace oslogic;

// Helper for 2-option mode toggle bar (e.g. "vs AI" / "2P Local")
lv_obj_t *makeStatusRow(lv_obj_t *root, lv_coord_t y, lv_obj_t *&statusLbl, const char *modeTxt,
                        void (*onToggle)(void *), void *ud, lv_obj_t *&modeBtn) {
  lv_obj_t *row = Ui::plain(root);
  lv_obj_set_size(row, 304, 34);
  lv_obj_set_pos(row, 8, y);

  statusLbl = lv_label_create(row);
  lv_obj_add_style(statusLbl, Theme::text(), 0);
  lv_obj_set_style_text_font(statusLbl, Theme::font14(), 0);
  lv_obj_set_width(statusLbl, 210);
  lv_label_set_long_mode(statusLbl, LV_LABEL_LONG_DOT);
  lv_obj_align(statusLbl, LV_ALIGN_LEFT_MID, 2, 0);

  modeBtn = Ui::button(row, modeTxt, false, onToggle, ud);
  lv_obj_set_size(modeBtn, 86, 30);
  lv_obj_set_style_pad_all(modeBtn, 2, 0);
  lv_obj_set_style_radius(modeBtn, 8, 0);
  lv_obj_align(modeBtn, LV_ALIGN_RIGHT_MID, 0, 0);
  return row;
}

// ================================================================== 1. CHECKERS
class CheckersView : public GameView {
public:
  void mount(lv_obj_t *root, GameHost host) override {
    root_ = root;
    host_ = host;
    build();
  }
  void unmount() override {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    root_ = nullptr;
  }

private:
  lv_obj_t *root_ = nullptr;
  GameHost host_{};
  CheckersGame game_;
  bool vsAi_ = true;
  int selR_ = -1, selC_ = -1;
  bool legalTarget_[8][8] = {{false}};

  lv_obj_t *statusLbl_ = nullptr;
  lv_obj_t *modeBtn_ = nullptr;
  lv_obj_t *sq_[8][8] = {{nullptr}};
  lv_obj_t *piece_[8][8] = {{nullptr}};
  lv_obj_t *kingLbl_[8][8] = {{nullptr}};
  lv_timer_t *aiTimer_ = nullptr;

  struct CellCtx {
    CheckersView *self;
    int r, c;
  };
  CellCtx ctx_[8][8];

  void build() {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    lv_obj_clean(root_);
    game_.reset();
    selR_ = selC_ = -1;
    memset(legalTarget_, 0, sizeof(legalTarget_));

    makeGameBar(root_, "Checkers",
                [](void *ud) {
                  auto *s = static_cast<CheckersView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this, "New", [](void *ud) { static_cast<CheckersView *>(ud)->resetGame(); }, this);

    makeStatusRow(root_, 40, statusLbl_, vsAi_ ? "vs AI" : "2P Local",
                  [](void *ud) {
                    auto *s = static_cast<CheckersView *>(ud);
                    s->vsAi_ = !s->vsAi_;
                    Ui::setButtonText(s->modeBtn_, s->vsAi_ ? "vs AI" : "2P Local");
                    s->resetGame();
                  },
                  this, modeBtn_);

    constexpr int kSq = 38;
    lv_obj_t *board = Ui::plain(root_);
    lv_obj_set_size(board, kSq * 8, kSq * 8);
    lv_obj_set_pos(board, 8, 82);
    lv_obj_set_style_radius(board, 6, 0);
    lv_obj_set_style_clip_corner(board, true, 0);

    for (int r = 0; r < 8; ++r) {
      for (int c = 0; c < 8; ++c) {
        lv_obj_t *cell = lv_obj_create(board);
        lv_obj_remove_style_all(cell);
        lv_obj_set_size(cell, kSq, kSq);
        lv_obj_set_pos(cell, c * kSq, r * kSq);
        lv_obj_set_style_bg_opa(cell, LV_OPA_COVER, 0);
        lv_obj_add_flag(cell, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(cell, LV_OBJ_FLAG_SCROLLABLE);

        ctx_[r][c] = {this, r, c};
        lv_obj_add_event_cb(
            cell,
            [](lv_event_t *e) {
              auto *cx = static_cast<CellCtx *>(lv_event_get_user_data(e));
              cx->self->onTap(cx->r, cx->c);
            },
            LV_EVENT_CLICKED, &ctx_[r][c]);

        lv_obj_t *disc = lv_obj_create(cell);
        lv_obj_remove_style_all(disc);
        lv_obj_set_size(disc, 28, 28);
        lv_obj_set_style_radius(disc, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(disc, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(disc, 2, 0);
        lv_obj_center(disc);
        lv_obj_clear_flag(disc, LV_OBJ_FLAG_CLICKABLE);

        lv_obj_t *kl = lv_label_create(disc);
        lv_obj_set_style_text_font(kl, Theme::font12(), 0);
        lv_obj_set_style_text_color(kl, lv_color_hex(0xFFD95A), 0);
        lv_label_set_text(kl, "K");
        lv_obj_center(kl);

        sq_[r][c] = cell;
        piece_[r][c] = disc;
        kingLbl_[r][c] = kl;
      }
    }

    lv_obj_t *hint = Ui::label(root_, "Mandatory jumps active - Reach far row for King", Theme::small());
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -10);

    refresh();
  }

  void resetGame() {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    game_.reset();
    selR_ = selC_ = -1;
    memset(legalTarget_, 0, sizeof(legalTarget_));
    refresh();
  }

  void updateTargets() {
    memset(legalTarget_, 0, sizeof(legalTarget_));
    if (selR_ < 0 || game_.isOver()) return;
    CheckersMove mv[16];
    int n = game_.legalMovesFrom(selR_, selC_, mv, 16);
    for (int i = 0; i < n; ++i) legalTarget_[mv[i].toR][mv[i].toC] = true;
  }

  void onTap(int r, int c) {
    if (game_.isOver()) return;
    if (vsAi_ && game_.turn < 0) return;

    if (selR_ >= 0 && legalTarget_[r][c]) {
      if (game_.makeMove(selR_, selC_, r, c)) {
        AudioService::playTone(620, 30, 35);
        if (game_.chainR >= 0) {
          selR_ = game_.chainR;
          selC_ = game_.chainC;
        } else {
          selR_ = selC_ = -1;
        }
        updateTargets();
        refresh();
        if (game_.isOver()) AudioService::playSequence(SoundId::Success);
        else scheduleAi();
      }
      return;
    }

    int8_t p = game_.cell[r][c];
    if (p != 0 && (p > 0 ? 1 : -1) == game_.turn) {
      CheckersMove mv[16];
      if (game_.legalMovesFrom(r, c, mv, 16) > 0) {
        selR_ = r;
        selC_ = c;
        updateTargets();
        refresh();
      } else {
        AudioService::playTone(200, 35, 25);
      }
    }
  }

  void scheduleAi() {
    if (!vsAi_ || game_.isOver() || game_.turn > 0) return;
    if (aiTimer_) lv_timer_del(aiTimer_);
    aiTimer_ = lv_timer_create(
        [](lv_timer_t *t) {
          auto *s = static_cast<CheckersView *>(t->user_data);
          lv_timer_del(s->aiTimer_);
          s->aiTimer_ = nullptr;
          CheckersMove mv;
          if (s->game_.chooseAiMove(Kit::randBelow(0xFFFFFFFFu), mv)) {
            s->game_.makeMove(mv.fromR, mv.fromC, mv.toR, mv.toC);
            AudioService::playTone(480, 28, 30);
            s->refresh();
            if (s->game_.isOver()) AudioService::playSequence(SoundId::Success);
            else if (s->game_.turn < 0) s->scheduleAi(); // multi-jump chain
          }
        },
        320, this);
  }

  void refresh() {
    if (game_.winner == 1) lv_label_set_text(statusLbl_, "Red Wins!");
    else if (game_.winner == -1) lv_label_set_text(statusLbl_, vsAi_ ? "AI Wins!" : "Black Wins!");
    else if (game_.chainR >= 0) lv_label_set_text(statusLbl_, "Multi-jump! Jump again");
    else lv_label_set_text(statusLbl_, game_.turn > 0 ? "Red's turn" : (vsAi_ ? "AI thinking..." : "Black's turn"));

    for (int r = 0; r < 8; ++r) {
      for (int c = 0; c < 8; ++c) {
        bool dark = ((r + c) & 1) == 1;
        lv_color_t bg = dark ? lv_color_hex(0x6D4C3D) : lv_color_hex(0xE8D5B7);
        if (r == selR_ && c == selC_) bg = lv_color_hex(0xE6B838);
        else if (legalTarget_[r][c]) bg = lv_color_hex(0x5DA862);
        lv_obj_set_style_bg_color(sq_[r][c], bg, 0);

        int8_t p = game_.cell[r][c];
        if (p == 0) {
          lv_obj_add_flag(piece_[r][c], LV_OBJ_FLAG_HIDDEN);
        } else {
          lv_obj_clear_flag(piece_[r][c], LV_OBJ_FLAG_HIDDEN);
          lv_obj_set_style_bg_color(piece_[r][c], p > 0 ? lv_color_hex(0xD9383A) : lv_color_hex(0x1E2229), 0);
          lv_obj_set_style_border_color(piece_[r][c], p > 0 ? lv_color_hex(0xFF9E9E) : lv_color_hex(0x8892A0), 0);
          if (p == 2 || p == -2) lv_obj_clear_flag(kingLbl_[r][c], LV_OBJ_FLAG_HIDDEN);
          else lv_obj_add_flag(kingLbl_[r][c], LV_OBJ_FLAG_HIDDEN);
        }
      }
    }
  }
};

// ================================================================== 2. CONNECT FOUR
class Connect4View : public GameView {
public:
  void mount(lv_obj_t *root, GameHost host) override {
    root_ = root;
    host_ = host;
    build();
  }
  void unmount() override {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    root_ = nullptr;
  }

private:
  lv_obj_t *root_ = nullptr;
  GameHost host_{};
  Connect4Game game_;
  bool vsAi_ = true;
  lv_obj_t *statusLbl_ = nullptr;
  lv_obj_t *modeBtn_ = nullptr;
  lv_obj_t *disc_[6][7] = {{nullptr}};
  lv_timer_t *aiTimer_ = nullptr;

  struct ColCtx {
    Connect4View *self;
    int col;
  };
  ColCtx colCtx_[7];

  void build() {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    lv_obj_clean(root_);
    game_.reset();

    makeGameBar(root_, "Connect Four",
                [](void *ud) {
                  auto *s = static_cast<Connect4View *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this, "New", [](void *ud) { static_cast<Connect4View *>(ud)->resetGame(); }, this);

    makeStatusRow(root_, 42, statusLbl_, vsAi_ ? "vs AI" : "2P Local",
                  [](void *ud) {
                    auto *s = static_cast<Connect4View *>(ud);
                    s->vsAi_ = !s->vsAi_;
                    Ui::setButtonText(s->modeBtn_, s->vsAi_ ? "vs AI" : "2P Local");
                    s->resetGame();
                  },
                  this, modeBtn_);

    // 7 cols x 6 rows inside 301x266 blue board
    lv_obj_t *board = lv_obj_create(root_);
    lv_obj_remove_style_all(board);
    lv_obj_set_size(board, 304, 266);
    lv_obj_set_pos(board, 8, 92);
    lv_obj_set_style_bg_color(board, lv_color_hex(0x1E5BB8), 0);
    lv_obj_set_style_bg_opa(board, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(board, 14, 0);
    lv_obj_clear_flag(board, LV_OBJ_FLAG_SCROLLABLE);

    for (int c = 0; c < 7; ++c) {
      colCtx_[c] = {this, c};
      lv_obj_t *colStrip = lv_obj_create(board);
      lv_obj_remove_style_all(colStrip);
      lv_obj_set_size(colStrip, 42, 258);
      lv_obj_set_pos(colStrip, 5 + c * 42, 4);
      lv_obj_add_flag(colStrip, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_clear_flag(colStrip, LV_OBJ_FLAG_SCROLLABLE);
      lv_obj_add_event_cb(
          colStrip,
          [](lv_event_t *e) {
            auto *cx = static_cast<ColCtx *>(lv_event_get_user_data(e));
            cx->self->onDrop(cx->col);
          },
          LV_EVENT_CLICKED, &colCtx_[c]);

      for (int r = 0; r < 6; ++r) {
        lv_obj_t *d = lv_obj_create(colStrip);
        lv_obj_remove_style_all(d);
        lv_obj_set_size(d, 34, 34);
        lv_obj_set_pos(d, 4, 6 + r * 42);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(d, 0, 0);
        lv_obj_clear_flag(d, LV_OBJ_FLAG_CLICKABLE);
        disc_[r][c] = d;
      }
    }

    lv_obj_t *hint = Ui::label(root_, "Tap any column to drop your disc", Theme::small());
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -24);

    refresh();
  }

  void resetGame() {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    game_.reset();
    refresh();
  }

  void onDrop(int col) {
    if (game_.isOver() || (vsAi_ && game_.turn < 0)) return;
    if (game_.drop(col) < 0) return;
    AudioService::playTone(540, 30, 35);
    refresh();
    if (game_.isOver()) {
      AudioService::playSequence(SoundId::Success);
      return;
    }
    if (vsAi_ && game_.turn < 0) {
      aiTimer_ = lv_timer_create(
          [](lv_timer_t *t) {
            auto *s = static_cast<Connect4View *>(t->user_data);
            lv_timer_del(s->aiTimer_);
            s->aiTimer_ = nullptr;
            int col = s->game_.chooseAiCol(Kit::randBelow(0xFFFFFFFFu));
            if (col >= 0) s->game_.drop(col);
            AudioService::playTone(420, 30, 35);
            s->refresh();
            if (s->game_.isOver()) AudioService::playSequence(SoundId::Success);
          },
          260, this);
    }
  }

  void refresh() {
    if (game_.winner == 1) lv_label_set_text(statusLbl_, "Red Wins!");
    else if (game_.winner == -1) lv_label_set_text(statusLbl_, vsAi_ ? "AI Wins!" : "Yellow Wins!");
    else if (game_.winner == 2) lv_label_set_text(statusLbl_, "Draw - Board Full!");
    else lv_label_set_text(statusLbl_, game_.turn > 0 ? "Red's turn" : (vsAi_ ? "AI thinking..." : "Yellow's turn"));

    for (int r = 0; r < 6; ++r) {
      for (int c = 0; c < 7; ++c) {
        int8_t v = game_.cell[r][c];
        lv_color_t col = (v == 0) ? Theme::pal().bg : (v > 0 ? lv_color_hex(0xE03A3E) : lv_color_hex(0xF2C92E));
        lv_obj_set_style_bg_color(disc_[r][c], col, 0);
        bool isWin = false;
        for (int k = 0; k < 4; ++k)
          if (game_.winR[k] == r && game_.winC[k] == c) isWin = true;
        lv_obj_set_style_border_width(disc_[r][c], isWin ? 3 : 0, 0);
        lv_obj_set_style_border_color(disc_[r][c], lv_color_white(), 0);
      }
    }
  }
};

// ================================================================== 3. OTHELLO / REVERSI
class OthelloView : public GameView {
public:
  void mount(lv_obj_t *root, GameHost host) override {
    root_ = root;
    host_ = host;
    build();
  }
  void unmount() override {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    root_ = nullptr;
  }

private:
  lv_obj_t *root_ = nullptr;
  GameHost host_{};
  OthelloGame game_;
  bool vsAi_ = true;
  lv_obj_t *statusLbl_ = nullptr;
  lv_obj_t *scoreLbl_ = nullptr;
  lv_obj_t *modeBtn_ = nullptr;
  lv_obj_t *disc_[8][8] = {{nullptr}};
  lv_timer_t *aiTimer_ = nullptr;

  struct CellCtx {
    OthelloView *self;
    int r, c;
  };
  CellCtx ctx_[8][8];

  void build() {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    lv_obj_clean(root_);
    game_.reset();

    makeGameBar(root_, "Othello",
                [](void *ud) {
                  auto *s = static_cast<OthelloView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this, "New", [](void *ud) { static_cast<OthelloView *>(ud)->resetGame(); }, this);

    makeStatusRow(root_, 40, statusLbl_, vsAi_ ? "vs AI" : "2P Local",
                  [](void *ud) {
                    auto *s = static_cast<OthelloView *>(ud);
                    s->vsAi_ = !s->vsAi_;
                    Ui::setButtonText(s->modeBtn_, s->vsAi_ ? "vs AI" : "2P Local");
                    s->resetGame();
                  },
                  this, modeBtn_);

    constexpr int kSq = 38;
    lv_obj_t *board = lv_obj_create(root_);
    lv_obj_remove_style_all(board);
    lv_obj_set_size(board, kSq * 8, kSq * 8);
    lv_obj_set_pos(board, 8, 80);
    lv_obj_set_style_bg_color(board, lv_color_hex(0x1D7A46), 0);
    lv_obj_set_style_bg_opa(board, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(board, 8, 0);
    lv_obj_clear_flag(board, LV_OBJ_FLAG_SCROLLABLE);

    for (int r = 0; r < 8; ++r) {
      for (int c = 0; c < 8; ++c) {
        lv_obj_t *cell = lv_obj_create(board);
        lv_obj_remove_style_all(cell);
        lv_obj_set_size(cell, kSq, kSq);
        lv_obj_set_pos(cell, c * kSq, r * kSq);
        lv_obj_set_style_border_color(cell, lv_color_hex(0x135931), 0);
        lv_obj_set_style_border_width(cell, 1, 0);
        lv_obj_add_flag(cell, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(cell, LV_OBJ_FLAG_SCROLLABLE);
        ctx_[r][c] = {this, r, c};
        lv_obj_add_event_cb(
            cell,
            [](lv_event_t *e) {
              auto *cx = static_cast<CellCtx *>(lv_event_get_user_data(e));
              cx->self->onTap(cx->r, cx->c);
            },
            LV_EVENT_CLICKED, &ctx_[r][c]);

        lv_obj_t *d = lv_obj_create(cell);
        lv_obj_remove_style_all(d);
        lv_obj_center(d);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        lv_obj_clear_flag(d, LV_OBJ_FLAG_CLICKABLE);
        disc_[r][c] = d;
      }
    }

    scoreLbl_ = Ui::label(root_, "", Theme::text());
    lv_obj_align(scoreLbl_, LV_ALIGN_BOTTOM_MID, 0, -14);
    refresh();
  }

  void resetGame() {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    game_.reset();
    refresh();
  }

  void onTap(int r, int c) {
    if (game_.isOver() || (vsAi_ && game_.turn < 0)) return;
    if (!game_.play(r, c)) return;
    AudioService::playTone(620, 28, 35);
    refresh();
    if (game_.isOver()) AudioService::playSequence(SoundId::Success);
    else scheduleAi();
  }

  void scheduleAi() {
    if (!vsAi_ || game_.isOver() || game_.turn > 0) return;
    if (aiTimer_) lv_timer_del(aiTimer_);
    aiTimer_ = lv_timer_create(
        [](lv_timer_t *t) {
          auto *s = static_cast<OthelloView *>(t->user_data);
          lv_timer_del(s->aiTimer_);
          s->aiTimer_ = nullptr;
          int r = -1, c = -1;
          if (s->game_.chooseAiMove(r, c)) {
            s->game_.play(r, c);
            AudioService::playTone(460, 28, 30);
            s->refresh();
            if (s->game_.isOver()) AudioService::playSequence(SoundId::Success);
            else if (s->game_.turn < 0) s->scheduleAi();
          }
        },
        360, this);
  }

  void refresh() {
    int b = 0, w = 0;
    game_.counts(b, w);
    char sc[40];
    snprintf(sc, sizeof(sc), "Black: %d   |   White: %d", b, w);
    lv_label_set_text(scoreLbl_, sc);

    if (game_.isOver()) {
      lv_label_set_text(statusLbl_, game_.winner == 1 ? "Black Wins!" : (game_.winner == -1 ? "White Wins!" : "Draw!"));
    } else if (game_.lastPassed) {
      lv_label_set_text(statusLbl_, game_.turn > 0 ? "White passed - Black's turn" : "Black passed - White's turn");
    } else {
      lv_label_set_text(statusLbl_, game_.turn > 0 ? "Black's turn" : (vsAi_ ? "AI thinking..." : "White's turn"));
    }

    bool showHints = !game_.isOver() && (!vsAi_ || game_.turn > 0);
    for (int r = 0; r < 8; ++r) {
      for (int c = 0; c < 8; ++c) {
        int8_t v = game_.cell[r][c];
        lv_obj_t *d = disc_[r][c];
        if (v != 0) {
          lv_obj_clear_flag(d, LV_OBJ_FLAG_HIDDEN);
          lv_obj_set_size(d, 28, 28);
          lv_obj_set_style_bg_color(d, v > 0 ? lv_color_hex(0x181A20) : lv_color_hex(0xF5F6F8), 0);
          lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        } else if (showHints && game_.canPlay(r, c)) {
          lv_obj_clear_flag(d, LV_OBJ_FLAG_HIDDEN);
          lv_obj_set_size(d, 10, 10);
          lv_obj_set_style_bg_color(d, lv_color_hex(0xFFF37A), 0);
          lv_obj_set_style_bg_opa(d, LV_OPA_60, 0);
        } else {
          lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN);
        }
      }
    }
  }
};

// ================================================================== 4. MANCALA
class MancalaView : public GameView {
public:
  void mount(lv_obj_t *root, GameHost host) override {
    root_ = root;
    host_ = host;
    build();
  }
  void unmount() override {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    root_ = nullptr;
  }

private:
  lv_obj_t *root_ = nullptr;
  GameHost host_{};
  MancalaGame game_;
  bool vsAi_ = true;
  lv_obj_t *statusLbl_ = nullptr;
  lv_obj_t *modeBtn_ = nullptr;
  lv_obj_t *pitBtn_[14] = {nullptr};
  lv_obj_t *pitLbl_[14] = {nullptr};
  lv_timer_t *aiTimer_ = nullptr;

  struct PitCtx {
    MancalaView *self;
    int pit;
  };
  PitCtx ctx_[14];

  lv_obj_t *makePit(lv_obj_t *parent, int pit, lv_coord_t x, lv_coord_t y, lv_coord_t w, lv_coord_t h, bool isStore) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_style_radius(o, isStore ? 16 : LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(isStore ? 0x5A3921 : 0x6F472B), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(o, lv_color_hex(0x3D2514), 0);
    lv_obj_set_style_border_width(o, 2, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *l = lv_label_create(o);
    lv_obj_set_style_text_font(l, isStore ? Theme::font28() : Theme::font20(), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0xFFF3DC), 0);
    lv_obj_center(l);

    if (!isStore) {
      lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
      ctx_[pit] = {this, pit};
      lv_obj_add_event_cb(
          o,
          [](lv_event_t *e) {
            auto *cx = static_cast<PitCtx *>(lv_event_get_user_data(e));
            cx->self->onPitTap(cx->pit);
          },
          LV_EVENT_CLICKED, &ctx_[pit]);
    }
    pitBtn_[pit] = o;
    pitLbl_[pit] = l;
    return o;
  }

  void build() {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    lv_obj_clean(root_);
    game_.reset();

    makeGameBar(root_, "Mancala",
                [](void *ud) {
                  auto *s = static_cast<MancalaView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this, "New", [](void *ud) { static_cast<MancalaView *>(ud)->resetGame(); }, this);

    makeStatusRow(root_, 42, statusLbl_, vsAi_ ? "vs AI" : "2P Local",
                  [](void *ud) {
                    auto *s = static_cast<MancalaView *>(ud);
                    s->vsAi_ = !s->vsAi_;
                    Ui::setButtonText(s->modeBtn_, s->vsAi_ ? "vs AI" : "2P Local");
                    s->resetGame();
                  },
                  this, modeBtn_);

    // Vertical Mancala board fits 320x432 super nicely!
    // Top = P2 store (13), Bottom = P1 store (6)
    // Left column = P2 pits (12..7 top-to-bottom), Right column = P1 pits (5..0 top-to-bottom? Wait:
    // Counter-clockwise sowing: P1 goes UP on right side (0 at bottom -> 5 at top? No, bottom store is 6!
    // Let's lay it out so counter-clockwise is intuitive:
    // Top store = P2 (13), Bottom store = P1 (6)
    // Left col going DOWN: P1 pits 0,1,2,3,4,5 -> into Bottom store 6!
    // Right col going UP: P2 pits 7 (bottom) .. 12 (top) -> into Top store 13!
    // Opposite pits are horizontally across from each other: 0<->12, 1<->11, ..., 5<->7! PERFECT!
    lv_obj_t *board = lv_obj_create(root_);
    lv_obj_remove_style_all(board);
    lv_obj_set_size(board, 260, 336);
    lv_obj_set_pos(board, 30, 86);
    lv_obj_set_style_bg_color(board, lv_color_hex(0x9C6B3B), 0);
    lv_obj_set_style_bg_opa(board, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(board, 20, 0);
    lv_obj_clear_flag(board, LV_OBJ_FLAG_SCROLLABLE);

    // Top store: P2 (13)
    makePit(board, 13, 30, 10, 200, 42, true);
    // Bottom store: P1 (6)
    makePit(board, 6, 30, 284, 200, 42, true);

    for (int i = 0; i < 6; ++i) {
      lv_coord_t y = (lv_coord_t)(58 + i * 37);
      // Left col: P1 pits 0..5 going down towards store 6
      makePit(board, i, 26, y, 76, 33, false);
      // Right col: P2 pits 12..7 going down (so 7 is at bottom, 12 at top towards store 13)
      makePit(board, 12 - i, 158, y, 76, 33, false);
    }

    lv_obj_t *p1Tag = Ui::label(board, "P1\nv", Theme::small());
    lv_obj_set_style_text_color(p1Tag, lv_color_hex(0xFFF3DC), 0);
    lv_obj_set_pos(p1Tag, 114, 150);

    lv_obj_t *p2Tag = Ui::label(board, "^\nP2", Theme::small());
    lv_obj_set_style_text_color(p2Tag, lv_color_hex(0xFFF3DC), 0);
    lv_obj_set_pos(p2Tag, 134, 150);

    refresh();
  }

  void resetGame() {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    game_.reset();
    refresh();
  }

  void onPitTap(int pit) {
    if (game_.isOver() || (vsAi_ && game_.turn == 1)) return;
    if (!game_.sow(pit)) return;
    AudioService::playTone(game_.extraTurn ? 820 : 560, 35, 40);
    refresh();
    if (game_.isOver()) AudioService::playSequence(SoundId::Success);
    else scheduleAi();
  }

  void scheduleAi() {
    if (!vsAi_ || game_.isOver() || game_.turn == 0) return;
    if (aiTimer_) lv_timer_del(aiTimer_);
    aiTimer_ = lv_timer_create(
        [](lv_timer_t *t) {
          auto *s = static_cast<MancalaView *>(t->user_data);
          lv_timer_del(s->aiTimer_);
          s->aiTimer_ = nullptr;
          int pit = s->game_.chooseAiPit();
          if (pit >= 0) {
            s->game_.sow(pit);
            AudioService::playTone(460, 30, 30);
            s->refresh();
            if (s->game_.isOver()) AudioService::playSequence(SoundId::Success);
            else if (s->game_.turn == 1) s->scheduleAi();
          }
        },
        480, this);
  }

  void refresh() {
    if (game_.isOver()) {
      char buf[40];
      snprintf(buf, sizeof(buf), "%s (%u-%u)",
               game_.winner == 0 ? "P1 Wins!" : (game_.winner == 1 ? (vsAi_ ? "AI Wins!" : "P2 Wins!") : "Draw!"),
               (unsigned)game_.pits[6], (unsigned)game_.pits[13]);
      lv_label_set_text(statusLbl_, buf);
    } else if (game_.extraTurn) {
      lv_label_set_text(statusLbl_, game_.turn == 0 ? "P1 Extra Turn!" : (vsAi_ ? "AI Extra Turn!" : "P2 Extra Turn!"));
    } else {
      lv_label_set_text(statusLbl_, game_.turn == 0 ? "P1 (Left) - Sow!" : (vsAi_ ? "AI thinking..." : "P2 (Right) - Sow!"));
    }

    for (int i = 0; i < 14; ++i) {
      char n[8];
      snprintf(n, sizeof(n), "%u", (unsigned)game_.pits[i]);
      lv_label_set_text(pitLbl_[i], n);
      bool can = game_.canSow(i) && !(vsAi_ && game_.turn == 1);
      if (i != 6 && i != 13) {
        lv_obj_set_style_border_color(pitBtn_[i], can ? lv_color_hex(0xFFD95A) : lv_color_hex(0x3D2514), 0);
        lv_obj_set_style_border_width(pitBtn_[i], can ? 3 : 2, 0);
      }
    }
  }
};

// ================================================================== 5. GOMOKU (11x11)
class GomokuView : public GameView {
public:
  void mount(lv_obj_t *root, GameHost host) override {
    root_ = root;
    host_ = host;
    build();
  }
  void unmount() override {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    root_ = nullptr;
  }

private:
  lv_obj_t *root_ = nullptr;
  GameHost host_{};
  GomokuGame game_;
  bool vsAi_ = true;
  lv_obj_t *statusLbl_ = nullptr;
  lv_obj_t *modeBtn_ = nullptr;
  lv_obj_t *stone_[GomokuGame::kN][GomokuGame::kN] = {{nullptr}};
  lv_timer_t *aiTimer_ = nullptr;

  struct CellCtx {
    GomokuView *self;
    int r, c;
  };
  CellCtx ctx_[GomokuGame::kN][GomokuGame::kN];

  void build() {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    lv_obj_clean(root_);
    game_.reset();

    makeGameBar(root_, "Gomoku (5 in a Row)",
                [](void *ud) {
                  auto *s = static_cast<GomokuView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this, "New", [](void *ud) { static_cast<GomokuView *>(ud)->resetGame(); }, this);

    makeStatusRow(root_, 40, statusLbl_, vsAi_ ? "vs AI" : "2P Local",
                  [](void *ud) {
                    auto *s = static_cast<GomokuView *>(ud);
                    s->vsAi_ = !s->vsAi_;
                    Ui::setButtonText(s->modeBtn_, s->vsAi_ ? "vs AI" : "2P Local");
                    s->resetGame();
                  },
                  this, modeBtn_);

    constexpr int kSq = 27; // 11 * 27 = 297 px
    lv_obj_t *board = lv_obj_create(root_);
    lv_obj_remove_style_all(board);
    lv_obj_set_size(board, kSq * GomokuGame::kN, kSq * GomokuGame::kN);
    lv_obj_set_pos(board, (320 - kSq * GomokuGame::kN) / 2, 84);
    lv_obj_set_style_bg_color(board, lv_color_hex(0xDEB878), 0);
    lv_obj_set_style_bg_opa(board, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(board, 6, 0);
    lv_obj_clear_flag(board, LV_OBJ_FLAG_SCROLLABLE);

    for (int r = 0; r < GomokuGame::kN; ++r) {
      for (int c = 0; c < GomokuGame::kN; ++c) {
        lv_obj_t *cell = lv_obj_create(board);
        lv_obj_remove_style_all(cell);
        lv_obj_set_size(cell, kSq, kSq);
        lv_obj_set_pos(cell, c * kSq, r * kSq);
        lv_obj_set_style_border_color(cell, lv_color_hex(0x8C6B32), 0);
        lv_obj_set_style_border_width(cell, 1, 0);
        lv_obj_add_flag(cell, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(cell, LV_OBJ_FLAG_SCROLLABLE);

        ctx_[r][c] = {this, r, c};
        lv_obj_add_event_cb(
            cell,
            [](lv_event_t *e) {
              auto *cx = static_cast<CellCtx *>(lv_event_get_user_data(e));
              cx->self->onTap(cx->r, cx->c);
            },
            LV_EVENT_CLICKED, &ctx_[r][c]);

        lv_obj_t *st = lv_obj_create(cell);
        lv_obj_remove_style_all(st);
        lv_obj_set_size(st, 21, 21);
        lv_obj_set_style_radius(st, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(st, LV_OPA_COVER, 0);
        lv_obj_center(st);
        lv_obj_clear_flag(st, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(st, LV_OBJ_FLAG_HIDDEN);
        stone_[r][c] = st;
      }
    }

    lv_obj_t *hint = Ui::label(root_, "Connect 5 stones horizontally, vertically or diagonally", Theme::small());
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -14);
    refresh();
  }

  void resetGame() {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    game_.reset();
    refresh();
  }

  void onTap(int r, int c) {
    if (game_.isOver() || (vsAi_ && game_.turn < 0)) return;
    if (!game_.play(r, c)) return;
    AudioService::playTone(640, 25, 35);
    refresh();
    if (game_.isOver()) {
      AudioService::playSequence(SoundId::Success);
      return;
    }
    if (vsAi_ && game_.turn < 0) {
      aiTimer_ = lv_timer_create(
          [](lv_timer_t *t) {
            auto *s = static_cast<GomokuView *>(t->user_data);
            lv_timer_del(s->aiTimer_);
            s->aiTimer_ = nullptr;
            int ar = -1, ac = -1;
            if (s->game_.chooseAiMove(Kit::randBelow(0xFFFFFFFFu), ar, ac)) {
              s->game_.play(ar, ac);
              AudioService::playTone(480, 25, 30);
              s->refresh();
              if (s->game_.isOver()) AudioService::playSequence(SoundId::Success);
            }
          },
          220, this);
    }
  }

  void refresh() {
    if (game_.winner == 1) lv_label_set_text(statusLbl_, "Black Wins (5 in a row)!");
    else if (game_.winner == -1) lv_label_set_text(statusLbl_, vsAi_ ? "AI Wins!" : "White Wins!");
    else if (game_.winner == 2) lv_label_set_text(statusLbl_, "Draw!");
    else lv_label_set_text(statusLbl_, game_.turn > 0 ? "Black's turn" : (vsAi_ ? "AI thinking..." : "White's turn"));

    for (int r = 0; r < GomokuGame::kN; ++r) {
      for (int c = 0; c < GomokuGame::kN; ++c) {
        int8_t v = game_.cell[r][c];
        lv_obj_t *st = stone_[r][c];
        if (v == 0) {
          lv_obj_add_flag(st, LV_OBJ_FLAG_HIDDEN);
        } else {
          lv_obj_clear_flag(st, LV_OBJ_FLAG_HIDDEN);
          lv_obj_set_style_bg_color(st, v > 0 ? lv_color_hex(0x181A20) : lv_color_hex(0xFAFBFD), 0);
          bool isWin = false;
          for (int k = 0; k < 5; ++k)
            if (game_.winR[k] == r && game_.winC[k] == c) isWin = true;
          bool isLast = (r == game_.lastR && c == game_.lastC);
          if (isWin) {
            lv_obj_set_style_border_color(st, lv_color_hex(0x28C76F), 0);
            lv_obj_set_style_border_width(st, 3, 0);
          } else if (isLast) {
            lv_obj_set_style_border_color(st, lv_color_hex(0xE04646), 0);
            lv_obj_set_style_border_width(st, 2, 0);
          } else {
            lv_obj_set_style_border_width(st, 0, 0);
          }
        }
      }
    }
  }
};

// ================================================================== 6. TIC-TAC-TOE
class TicTacToeView : public GameView {
public:
  void mount(lv_obj_t *root, GameHost host) override {
    root_ = root;
    host_ = host;
    build();
  }
  void unmount() override {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    root_ = nullptr;
  }

private:
  lv_obj_t *root_ = nullptr;
  GameHost host_{};
  TicTacToeGame game_;
  int mode_ = 2; // 0=2P, 1=AI Easy, 2=AI Hard
  lv_obj_t *statusLbl_ = nullptr;
  lv_obj_t *modeBtn_ = nullptr;
  lv_obj_t *cells_[9] = {nullptr};
  lv_obj_t *lbls_[9] = {nullptr};
  lv_timer_t *aiTimer_ = nullptr;

  struct IdxCtx {
    TicTacToeView *self;
    int idx;
  };
  IdxCtx ctx_[9];

  const char *modeLabel() const { return mode_ == 0 ? "2P Local" : (mode_ == 1 ? "AI Easy" : "AI Hard"); }

  void build() {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    lv_obj_clean(root_);
    game_.reset();

    makeGameBar(root_, "Tic-Tac-Toe",
                [](void *ud) {
                  auto *s = static_cast<TicTacToeView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this, "New", [](void *ud) { static_cast<TicTacToeView *>(ud)->resetGame(); }, this);

    makeStatusRow(root_, 44, statusLbl_, modeLabel(),
                  [](void *ud) {
                    auto *s = static_cast<TicTacToeView *>(ud);
                    s->mode_ = (s->mode_ + 1) % 3;
                    Ui::setButtonText(s->modeBtn_, s->modeLabel());
                    s->resetGame();
                  },
                  this, modeBtn_);

    constexpr int kSz = 88, kGap = 8;
    constexpr int kBoard = kSz * 3 + kGap * 2; // 280
    lv_obj_t *board = Ui::plain(root_);
    lv_obj_set_size(board, kBoard, kBoard);
    lv_obj_set_pos(board, (320 - kBoard) / 2, 102);

    for (int i = 0; i < 9; ++i) {
      int r = i / 3, c = i % 3;
      lv_obj_t *b = lv_obj_create(board);
      lv_obj_remove_style_all(b);
      lv_obj_add_style(b, Theme::tile(), 0);
      lv_obj_set_style_radius(b, 14, 0);
      lv_obj_set_size(b, kSz, kSz);
      lv_obj_set_pos(b, c * (kSz + kGap), r * (kSz + kGap));
      lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
      ctx_[i] = {this, i};
      lv_obj_add_event_cb(
          b,
          [](lv_event_t *e) {
            auto *cx = static_cast<IdxCtx *>(lv_event_get_user_data(e));
            cx->self->onTap(cx->idx);
          },
          LV_EVENT_CLICKED, &ctx_[i]);

      lv_obj_t *l = lv_label_create(b);
      lv_obj_set_style_text_font(l, Theme::font48(), 0);
      lv_obj_center(l);
      cells_[i] = b;
      lbls_[i] = l;
    }

    refresh();
  }

  void resetGame() {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    game_.reset();
    refresh();
  }

  void onTap(int idx) {
    if (game_.isOver() || (mode_ > 0 && game_.turn < 0)) return;
    if (!game_.play(idx)) return;
    AudioService::playTone(640, 28, 35);
    refresh();
    if (game_.isOver()) {
      AudioService::playSequence(SoundId::Success);
      return;
    }
    if (mode_ > 0 && game_.turn < 0) {
      aiTimer_ = lv_timer_create(
          [](lv_timer_t *t) {
            auto *s = static_cast<TicTacToeView *>(t->user_data);
            lv_timer_del(s->aiTimer_);
            s->aiTimer_ = nullptr;
            int mv = s->game_.chooseAiMove(s->mode_ == 2, Kit::randBelow(0xFFFFFFFFu));
            if (mv >= 0) s->game_.play(mv);
            AudioService::playTone(460, 28, 30);
            s->refresh();
            if (s->game_.isOver()) AudioService::playSequence(SoundId::Success);
          },
          240, this);
    }
  }

  void refresh() {
    if (game_.winner == 1) lv_label_set_text(statusLbl_, "X Wins!");
    else if (game_.winner == -1) lv_label_set_text(statusLbl_, mode_ > 0 ? "AI (O) Wins!" : "O Wins!");
    else if (game_.winner == 2) lv_label_set_text(statusLbl_, "Draw!");
    else lv_label_set_text(statusLbl_, game_.turn > 0 ? "X's turn" : (mode_ > 0 ? "AI thinking..." : "O's turn"));

    for (int i = 0; i < 9; ++i) {
      int8_t v = game_.cell[i];
      lv_label_set_text(lbls_[i], v > 0 ? "X" : (v < 0 ? "O" : ""));
      lv_obj_set_style_text_color(lbls_[i], v > 0 ? Theme::pal().accent : lv_color_hex(0x4C8DF6), 0);
      bool win = (i == game_.winLine[0] || i == game_.winLine[1] || i == game_.winLine[2]);
      lv_obj_set_style_border_color(cells_[i], win ? Theme::pal().success : Theme::pal().tileBorder, 0);
      lv_obj_set_style_border_width(cells_[i], win ? 3 : (Theme::pal().hasBorder ? 1 : 0), 0);
    }
  }
};

} // namespace

GameView *createCheckersView() { return new (std::nothrow) CheckersView(); }
GameView *createConnect4View() { return new (std::nothrow) Connect4View(); }
GameView *createOthelloView() { return new (std::nothrow) OthelloView(); }
GameView *createMancalaView() { return new (std::nothrow) MancalaView(); }
GameView *createGomokuView() { return new (std::nothrow) GomokuView(); }
GameView *createTicTacToeView() { return new (std::nothrow) TicTacToeView(); }

} // namespace gamesui
