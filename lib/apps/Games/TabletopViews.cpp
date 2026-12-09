#include "GameView.h"

#include <esp_heap_caps.h>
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

// ================================================================== 1. DOTS & BOXES
class DotsBoxesView : public GameView {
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
    if (buf_) {
      heap_caps_free(buf_);
      buf_ = nullptr;
    }
    root_ = nullptr;
  }

private:
  static constexpr int kPad = 24;
  static constexpr int kStep = 60;
  static constexpr int kBoardPx = kPad * 2 + kStep * 4; // 288

  lv_obj_t *root_ = nullptr;
  GameHost host_{};
  DotsBoxesGame game_;
  bool vsAi_ = true;
  lv_obj_t *statusLbl_ = nullptr;
  lv_obj_t *scoreLbl_ = nullptr;
  lv_obj_t *modeBtn_ = nullptr;
  lv_obj_t *canvas_ = nullptr;
  lv_color_t *buf_ = nullptr;
  lv_timer_t *aiTimer_ = nullptr;

  void build() {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    if (buf_) {
      heap_caps_free(buf_);
      buf_ = nullptr;
    }
    lv_obj_clean(root_);
    game_.reset();

    makeGameBar(root_, "Dots & Boxes",
                [](void *ud) {
                  auto *s = static_cast<DotsBoxesView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this, "New", [](void *ud) { static_cast<DotsBoxesView *>(ud)->resetGame(); }, this);

    lv_obj_t *top = Ui::plain(root_);
    lv_obj_set_size(top, 304, 34);
    lv_obj_set_pos(top, 8, 40);
    statusLbl_ = Ui::label(top, "", Theme::text());
    lv_obj_align(statusLbl_, LV_ALIGN_LEFT_MID, 2, 0);
    modeBtn_ = Ui::button(top, vsAi_ ? "vs AI" : "2P Local", false,
                          [](void *ud) {
                            auto *s = static_cast<DotsBoxesView *>(ud);
                            s->vsAi_ = !s->vsAi_;
                            Ui::setButtonText(s->modeBtn_, s->vsAi_ ? "vs AI" : "2P Local");
                            s->resetGame();
                          },
                          this);
    lv_obj_set_size(modeBtn_, 86, 30);
    lv_obj_set_style_pad_all(modeBtn_, 2, 0);
    lv_obj_align(modeBtn_, LV_ALIGN_RIGHT_MID, 0, 0);

    buf_ = static_cast<lv_color_t *>(heap_caps_malloc((size_t)kBoardPx * kBoardPx * sizeof(lv_color_t), MALLOC_CAP_SPIRAM));
    canvas_ = lv_canvas_create(root_);
    if (buf_) lv_canvas_set_buffer(canvas_, buf_, kBoardPx, kBoardPx, LV_IMG_CF_TRUE_COLOR);
    lv_obj_set_size(canvas_, kBoardPx, kBoardPx);
    lv_obj_set_pos(canvas_, (320 - kBoardPx) / 2, 82);
    lv_obj_add_flag(canvas_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        canvas_, [](lv_event_t *e) { static_cast<DotsBoxesView *>(lv_event_get_user_data(e))->onTap(); },
        LV_EVENT_CLICKED, this);

    scoreLbl_ = Ui::label(root_, "", Theme::text());
    lv_obj_align(scoreLbl_, LV_ALIGN_BOTTOM_MID, 0, -16);
    draw();
  }

  void resetGame() {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    game_.reset();
    draw();
  }

  void draw() {
    if (!canvas_ || !buf_) return;
    lv_canvas_fill_bg(canvas_, Theme::pal().tile, LV_OPA_COVER);

    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    rd.bg_opa = LV_OPA_COVER;

    // Claimed boxes
    for (int r = 0; r < 4; ++r) {
      for (int c = 0; c < 4; ++c) {
        if (!game_.box[r][c]) continue;
        rd.bg_color = game_.box[r][c] == 1 ? lv_color_hex(0xD94848) : lv_color_hex(0x3B82F6);
        rd.radius = 6;
        lv_canvas_draw_rect(canvas_, kPad + c * kStep + 8, kPad + r * kStep + 8, kStep - 16, kStep - 16, &rd);
      }
    }

    // Horizontal edges
    for (int r = 0; r <= 4; ++r) {
      for (int c = 0; c < 4; ++c) {
        uint8_t v = game_.hEdge[r][c];
        rd.bg_color = v == 0 ? lv_color_hex(0x4A505E) : (v == 1 ? lv_color_hex(0xFF6B6B) : lv_color_hex(0x60A5FA));
        rd.radius = 3;
        int th = v ? 6 : 2;
        lv_canvas_draw_rect(canvas_, kPad + c * kStep + 6, kPad + r * kStep - th / 2, kStep - 12, th, &rd);
      }
    }

    // Vertical edges
    for (int r = 0; r < 4; ++r) {
      for (int c = 0; c <= 4; ++c) {
        uint8_t v = game_.vEdge[r][c];
        rd.bg_color = v == 0 ? lv_color_hex(0x4A505E) : (v == 1 ? lv_color_hex(0xFF6B6B) : lv_color_hex(0x60A5FA));
        rd.radius = 3;
        int th = v ? 6 : 2;
        lv_canvas_draw_rect(canvas_, kPad + c * kStep - th / 2, kPad + r * kStep + 6, th, kStep - 12, &rd);
      }
    }

    // 5x5 Dots
    rd.bg_color = Theme::pal().text;
    rd.radius = LV_RADIUS_CIRCLE;
    for (int r = 0; r <= 4; ++r)
      for (int c = 0; c <= 4; ++c)
        lv_canvas_draw_rect(canvas_, kPad + c * kStep - 5, kPad + r * kStep - 5, 11, 11, &rd);

    lv_obj_invalidate(canvas_);

    char sc[40];
    snprintf(sc, sizeof(sc), "Red: %u   |   %s: %u", (unsigned)game_.score[0], vsAi_ ? "AI" : "Blue",
             (unsigned)game_.score[1]);
    lv_label_set_text(scoreLbl_, sc);

    if (game_.winner == 1) lv_label_set_text(statusLbl_, "Red Wins!");
    else if (game_.winner == 2) lv_label_set_text(statusLbl_, vsAi_ ? "AI Wins!" : "Blue Wins!");
    else if (game_.winner == 3) lv_label_set_text(statusLbl_, "Draw!");
    else lv_label_set_text(statusLbl_, game_.turn == 1 ? "Red's turn" : (vsAi_ ? "AI thinking..." : "Blue's turn"));
  }

  void onTap() {
    if (game_.isOver() || (vsAi_ && game_.turn == 2)) return;
    lv_indev_t *in = lv_indev_get_act();
    if (!in) return;
    lv_point_t pt;
    lv_indev_get_point(in, &pt);
    lv_area_t area;
    lv_obj_get_coords(canvas_, &area);
    int lx = pt.x - area.x1;
    int ly = pt.y - area.y1;

    // Find nearest unclaimed edge center
    bool bestH = true;
    int bestR = -1, bestC = -1, bestD2 = 28 * 28;
    for (int r = 0; r <= 4; ++r) {
      for (int c = 0; c < 4; ++c) {
        if (game_.hEdge[r][c]) continue;
        int ex = kPad + c * kStep + kStep / 2;
        int ey = kPad + r * kStep;
        int d2 = (lx - ex) * (lx - ex) + (ly - ey) * (ly - ey);
        if (d2 < bestD2) {
          bestD2 = d2;
          bestH = true;
          bestR = r;
          bestC = c;
        }
      }
    }
    for (int r = 0; r < 4; ++r) {
      for (int c = 0; c <= 4; ++c) {
        if (game_.vEdge[r][c]) continue;
        int ex = kPad + c * kStep;
        int ey = kPad + r * kStep + kStep / 2;
        int d2 = (lx - ex) * (lx - ex) + (ly - ey) * (ly - ey);
        if (d2 < bestD2) {
          bestD2 = d2;
          bestH = false;
          bestR = r;
          bestC = c;
        }
      }
    }
    if (bestR < 0) return;
    int gained = game_.claimEdge(bestH, bestR, bestC);
    if (gained < 0) return;
    AudioService::playTone(gained > 0 ? 780 : 540, 28, 35);
    draw();
    if (game_.isOver()) AudioService::playSequence(SoundId::Success);
    else scheduleAi();
  }

  void scheduleAi() {
    if (!vsAi_ || game_.isOver() || game_.turn == 1) return;
    if (aiTimer_) lv_timer_del(aiTimer_);
    aiTimer_ = lv_timer_create(
        [](lv_timer_t *t) {
          auto *s = static_cast<DotsBoxesView *>(t->user_data);
          lv_timer_del(s->aiTimer_);
          s->aiTimer_ = nullptr;
          bool h = true;
          int r = 0, c = 0;
          if (s->game_.chooseAiEdge(Kit::randBelow(0xFFFFFFFFu), h, r, c)) {
            int g = s->game_.claimEdge(h, r, c);
            AudioService::playTone(g > 0 ? 440 : 380, 25, 28);
            s->draw();
            if (s->game_.isOver()) AudioService::playSequence(SoundId::Success);
            else if (s->game_.turn == 2) s->scheduleAi();
          }
        },
        320, this);
  }
};

// ================================================================== 2. NINE MEN'S MORRIS
class MorrisView : public GameView {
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
    if (buf_) {
      heap_caps_free(buf_);
      buf_ = nullptr;
    }
    root_ = nullptr;
  }

private:
  static constexpr int kBoardPx = 288;
  static constexpr int kPad = 24;
  static constexpr int kStep = 40; // 6 * 40 + 48 = 288

  lv_obj_t *root_ = nullptr;
  GameHost host_{};
  MorrisGame game_;
  bool vsAi_ = true;
  int selNode_ = -1;
  lv_obj_t *statusLbl_ = nullptr;
  lv_obj_t *subLbl_ = nullptr;
  lv_obj_t *modeBtn_ = nullptr;
  lv_obj_t *canvas_ = nullptr;
  lv_color_t *buf_ = nullptr;
  lv_timer_t *aiTimer_ = nullptr;

  void build() {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    if (buf_) {
      heap_caps_free(buf_);
      buf_ = nullptr;
    }
    lv_obj_clean(root_);
    game_.reset();
    selNode_ = -1;

    makeGameBar(root_, "Nine Men's Morris",
                [](void *ud) {
                  auto *s = static_cast<MorrisView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this, "New", [](void *ud) { static_cast<MorrisView *>(ud)->resetGame(); }, this);

    lv_obj_t *top = Ui::plain(root_);
    lv_obj_set_size(top, 304, 34);
    lv_obj_set_pos(top, 8, 40);
    statusLbl_ = Ui::label(top, "", Theme::text());
    lv_obj_align(statusLbl_, LV_ALIGN_LEFT_MID, 2, 0);
    modeBtn_ = Ui::button(top, vsAi_ ? "vs AI" : "2P Local", false,
                          [](void *ud) {
                            auto *s = static_cast<MorrisView *>(ud);
                            s->vsAi_ = !s->vsAi_;
                            Ui::setButtonText(s->modeBtn_, s->vsAi_ ? "vs AI" : "2P Local");
                            s->resetGame();
                          },
                          this);
    lv_obj_set_size(modeBtn_, 86, 30);
    lv_obj_set_style_pad_all(modeBtn_, 2, 0);
    lv_obj_align(modeBtn_, LV_ALIGN_RIGHT_MID, 0, 0);

    buf_ = static_cast<lv_color_t *>(heap_caps_malloc((size_t)kBoardPx * kBoardPx * sizeof(lv_color_t), MALLOC_CAP_SPIRAM));
    canvas_ = lv_canvas_create(root_);
    if (buf_) lv_canvas_set_buffer(canvas_, buf_, kBoardPx, kBoardPx, LV_IMG_CF_TRUE_COLOR);
    lv_obj_set_size(canvas_, kBoardPx, kBoardPx);
    lv_obj_set_pos(canvas_, (320 - kBoardPx) / 2, 82);
    lv_obj_add_flag(canvas_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        canvas_, [](lv_event_t *e) { static_cast<MorrisView *>(lv_event_get_user_data(e))->onTap(); },
        LV_EVENT_CLICKED, this);

    subLbl_ = Ui::label(root_, "", Theme::small());
    lv_obj_align(subLbl_, LV_ALIGN_BOTTOM_MID, 0, -14);
    draw();
  }

  void resetGame() {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    game_.reset();
    selNode_ = -1;
    draw();
  }

  void nodePx(int pos, int &x, int &y) const {
    int r = 0, c = 0;
    MorrisGame::nodeGridCoord(pos, r, c);
    x = kPad + c * kStep;
    y = kPad + r * kStep;
  }

  void draw() {
    if (!canvas_ || !buf_) return;
    lv_canvas_fill_bg(canvas_, lv_color_hex(0xD8B480), LV_OPA_COVER);

    lv_draw_line_dsc_t ld;
    lv_draw_line_dsc_init(&ld);
    ld.color = lv_color_hex(0x4E3620);
    ld.width = 3;

    auto line = [&](int a, int b) {
      int x1, y1, x2, y2;
      nodePx(a, x1, y1);
      nodePx(b, x2, y2);
      lv_point_t p[2] = {{(lv_coord_t)x1, (lv_coord_t)y1}, {(lv_coord_t)x2, (lv_coord_t)y2}};
      lv_canvas_draw_line(canvas_, p, 2, &ld);
    };
    for (int ring = 0; ring < 3; ++ring) {
      int o = ring * 8;
      line(o + 0, o + 2);
      line(o + 2, o + 4);
      line(o + 4, o + 6);
      line(o + 6, o + 0);
    }
    line(1, 17);
    line(3, 19);
    line(5, 21);
    line(7, 23);

    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    rd.bg_opa = LV_OPA_COVER;
    rd.radius = LV_RADIUS_CIRCLE;
    for (int i = 0; i < 24; ++i) {
      int x, y;
      nodePx(i, x, y);
      int8_t v = game_.node[i];
      if (v == 0) {
        bool validDest = (selNode_ >= 0 && (game_.canFly(game_.turn) || MorrisGame::areAdjacent(selNode_, i)));
        rd.bg_color = validDest ? lv_color_hex(0x4ADE80) : lv_color_hex(0x5A4028);
        rd.border_width = 0;
        int rad = validDest ? 8 : 5;
        lv_canvas_draw_rect(canvas_, x - rad, y - rad, rad * 2 + 1, rad * 2 + 1, &rd);
      } else {
        bool removable = game_.mustRemove && game_.canRemove(i);
        rd.bg_color = v > 0 ? lv_color_hex(0xFAFBFD) : lv_color_hex(0x1C1F26);
        rd.border_color = (i == selNode_) ? lv_color_hex(0xFFD93D)
                                          : (removable ? lv_color_hex(0xEF4444) : lv_color_hex(0x6B7280));
        rd.border_width = (i == selNode_ || removable) ? 3 : 2;
        rd.border_opa = LV_OPA_COVER;
        lv_canvas_draw_rect(canvas_, x - 12, y - 12, 25, 25, &rd);
      }
    }
    lv_obj_invalidate(canvas_);

    if (game_.winner == 1) lv_label_set_text(statusLbl_, "White Wins!");
    else if (game_.winner == -1) lv_label_set_text(statusLbl_, vsAi_ ? "AI Wins!" : "Black Wins!");
    else if (game_.mustRemove) lv_label_set_text(statusLbl_, "MILL! Tap enemy piece to remove");
    else {
      int idx = game_.turn > 0 ? 0 : 1;
      const char *who = game_.turn > 0 ? "White" : (vsAi_ ? "AI" : "Black");
      char buf[40];
      if (game_.toPlace[idx] > 0) snprintf(buf, sizeof(buf), "%s: Place (%d left)", who, (int)game_.toPlace[idx]);
      else snprintf(buf, sizeof(buf), "%s: %s", who, game_.canFly(game_.turn) ? "Fly anywhere" : "Slide piece");
      lv_label_set_text(statusLbl_, buf);
    }
    char sub[48];
    snprintf(sub, sizeof(sub), "White on board: %d  |  Black: %d", game_.countPieces(1), game_.countPieces(-1));
    lv_label_set_text(subLbl_, sub);
  }

  void onTap() {
    if (game_.isOver() || (vsAi_ && game_.turn < 0)) return;
    lv_indev_t *in = lv_indev_get_act();
    if (!in) return;
    lv_point_t pt;
    lv_indev_get_point(in, &pt);
    lv_area_t area;
    lv_obj_get_coords(canvas_, &area);
    int lx = pt.x - area.x1;
    int ly = pt.y - area.y1;

    int hit = -1, bestD2 = 22 * 22;
    for (int i = 0; i < 24; ++i) {
      int x, y;
      nodePx(i, x, y);
      int d2 = (lx - x) * (lx - x) + (ly - y) * (ly - y);
      if (d2 < bestD2) {
        bestD2 = d2;
        hit = i;
      }
    }
    if (hit < 0) return;

    bool acted = false;
    if (game_.mustRemove) {
      acted = game_.removePiece(hit);
    } else if (game_.toPlace[game_.turn > 0 ? 0 : 1] > 0) {
      acted = game_.place(hit);
    } else {
      if (game_.node[hit] == game_.turn) {
        selNode_ = hit;
        draw();
        return;
      }
      if (selNode_ >= 0 && game_.node[hit] == 0) {
        acted = game_.slide(selNode_, hit);
        if (acted) selNode_ = -1;
      }
    }
    if (acted) {
      AudioService::playTone(game_.mustRemove ? 820 : 560, 30, 35);
      draw();
      if (game_.isOver()) AudioService::playSequence(SoundId::Success);
      else scheduleAi();
    }
  }

  void scheduleAi() {
    if (!vsAi_ || game_.isOver() || game_.turn > 0) return;
    if (aiTimer_) lv_timer_del(aiTimer_);
    aiTimer_ = lv_timer_create(
        [](lv_timer_t *t) {
          auto *s = static_cast<MorrisView *>(t->user_data);
          lv_timer_del(s->aiTimer_);
          s->aiTimer_ = nullptr;
          if (s->game_.stepAi(Kit::randBelow(0xFFFFFFFFu))) {
            AudioService::playTone(460, 28, 30);
            s->draw();
            if (s->game_.isOver()) AudioService::playSequence(SoundId::Success);
            else if (s->game_.turn < 0) s->scheduleAi(); // AI formed mill -> remove
          }
        },
        420, this);
  }
};

// ================================================================== 3. SNAKES & LADDERS
class SnakesLaddersView : public GameView {
public:
  void mount(lv_obj_t *root, GameHost host) override {
    root_ = root;
    host_ = host;
    build();
  }
  void unmount() override {
    if (botTimer_) {
      lv_timer_del(botTimer_);
      botTimer_ = nullptr;
    }
    if (buf_) {
      heap_caps_free(buf_);
      buf_ = nullptr;
    }
    root_ = nullptr;
  }

private:
  static constexpr int kCell = 29;
  static constexpr int kBoardPx = kCell * 10; // 290

  lv_obj_t *root_ = nullptr;
  GameHost host_{};
  SnakesLaddersGame game_;
  bool vsBot_ = true;
  lv_obj_t *canvas_ = nullptr;
  lv_color_t *buf_ = nullptr;
  lv_obj_t *statusLbl_ = nullptr;
  lv_obj_t *diceBtn_ = nullptr;
  lv_obj_t *modeBtn_ = nullptr;
  lv_timer_t *botTimer_ = nullptr;

  void build() {
    if (botTimer_) {
      lv_timer_del(botTimer_);
      botTimer_ = nullptr;
    }
    if (buf_) {
      heap_caps_free(buf_);
      buf_ = nullptr;
    }
    lv_obj_clean(root_);
    bool bots[4] = {false, vsBot_, false, false};
    game_.reset(2, bots, Kit::randBelow(0xFFFFFFFFu));

    makeGameBar(root_, "Snakes & Ladders",
                [](void *ud) {
                  auto *s = static_cast<SnakesLaddersView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this, "New", [](void *ud) { static_cast<SnakesLaddersView *>(ud)->resetGame(); }, this);

    buf_ = static_cast<lv_color_t *>(heap_caps_malloc((size_t)kBoardPx * kBoardPx * sizeof(lv_color_t), MALLOC_CAP_SPIRAM));
    canvas_ = lv_canvas_create(root_);
    if (buf_) lv_canvas_set_buffer(canvas_, buf_, kBoardPx, kBoardPx, LV_IMG_CF_TRUE_COLOR);
    lv_obj_set_size(canvas_, kBoardPx, kBoardPx);
    lv_obj_set_pos(canvas_, (320 - kBoardPx) / 2, 42);

    statusLbl_ = Ui::labelWrap(root_, "", Theme::small());
    lv_obj_set_width(statusLbl_, 196);
    lv_obj_set_pos(statusLbl_, 12, 340);

    modeBtn_ = Ui::button(root_, vsBot_ ? "1P vs Bot" : "2P Local", false,
                          [](void *ud) {
                            auto *s = static_cast<SnakesLaddersView *>(ud);
                            s->vsBot_ = !s->vsBot_;
                            Ui::setButtonText(s->modeBtn_, s->vsBot_ ? "1P vs Bot" : "2P Local");
                            s->resetGame();
                          },
                          this);
    lv_obj_set_size(modeBtn_, 98, 34);
    lv_obj_set_pos(modeBtn_, 12, 386);

    diceBtn_ = Ui::button(root_, "ROLL DIE", true,
                          [](void *ud) { static_cast<SnakesLaddersView *>(ud)->onRoll(); }, this);
    lv_obj_set_size(diceBtn_, 102, 74);
    lv_obj_set_pos(diceBtn_, 208, 346);

    draw();
  }

  void resetGame() {
    if (botTimer_) {
      lv_timer_del(botTimer_);
      botTimer_ = nullptr;
    }
    bool bots[4] = {false, vsBot_, false, false};
    game_.reset(2, bots, Kit::randBelow(0xFFFFFFFFu));
    draw();
  }

  void draw() {
    if (!canvas_ || !buf_) return;
    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    rd.bg_opa = LV_OPA_COVER;
    rd.border_color = lv_color_hex(0xCBD5E1);
    rd.border_width = 1;
    rd.border_opa = LV_OPA_COVER;

    lv_draw_label_dsc_t ld;
    lv_draw_label_dsc_init(&ld);
    ld.font = Theme::font12();
    ld.color = lv_color_hex(0x334155);

    for (int cell = 1; cell <= 100; ++cell) {
      int r, c;
      SnakesLaddersGame::cellToRowCol(cell, r, c);
      rd.bg_color = ((r + c) & 1) ? lv_color_hex(0xF8FAFC) : lv_color_hex(0xE2E8F0);
      if (cell == 100) rd.bg_color = lv_color_hex(0xFDE047);
      lv_canvas_draw_rect(canvas_, c * kCell, r * kCell, kCell, kCell, &rd);
      if (cell == 1 || cell == 100 || (cell % 10 == 0)) {
        char n[4];
        snprintf(n, sizeof(n), "%d", cell);
        lv_canvas_draw_text(canvas_, c * kCell + 2, r * kCell + 2, kCell - 2, &ld, n);
      }
    }

    // Draw ladders (green) and snakes (red)
    lv_draw_line_dsc_t lineDsc;
    lv_draw_line_dsc_init(&lineDsc);
    lineDsc.round_start = 1;
    lineDsc.round_end = 1;
    for (int i = 0; i < SnakesLaddersGame::kJumpCount; ++i) {
      int r1, c1, r2, c2;
      SnakesLaddersGame::cellToRowCol(SnakesLaddersGame::kJumps[i].from, r1, c1);
      SnakesLaddersGame::cellToRowCol(SnakesLaddersGame::kJumps[i].to, r2, c2);
      bool ladder = SnakesLaddersGame::kJumps[i].to > SnakesLaddersGame::kJumps[i].from;
      lineDsc.color = ladder ? lv_color_hex(0x16A34A) : lv_color_hex(0xDC2626);
      lineDsc.width = ladder ? 4 : 3;
      lv_point_t pts[2] = {
          {(lv_coord_t)(c1 * kCell + kCell / 2), (lv_coord_t)(r1 * kCell + kCell / 2)},
          {(lv_coord_t)(c2 * kCell + kCell / 2), (lv_coord_t)(r2 * kCell + kCell / 2)},
      };
      lv_canvas_draw_line(canvas_, pts, 2, &lineDsc);
    }

    // Draw player tokens
    static constexpr uint32_t kPCol[4] = {0x2563EB, 0xEA580C, 0x9333EA, 0x059669};
    rd.radius = LV_RADIUS_CIRCLE;
    rd.border_color = lv_color_white();
    rd.border_width = 2;
    for (int p = 0; p < game_.playerCount; ++p) {
      int r, c;
      SnakesLaddersGame::cellToRowCol(game_.pos[p], r, c);
      int cx = c * kCell + kCell / 2 + (p == 0 ? -5 : 5);
      int cy = r * kCell + kCell / 2;
      rd.bg_color = lv_color_hex(kPCol[p]);
      lv_canvas_draw_rect(canvas_, cx - 7, cy - 7, 15, 15, &rd);
    }
    lv_obj_invalidate(canvas_);

    lv_label_set_text(statusLbl_, game_.lastAction);
    char db[20];
    if (game_.isOver()) strlcpy(db, "WIN!", sizeof(db));
    else if (game_.lastDice > 0) snprintf(db, sizeof(db), "ROLL\n(%d)", (int)game_.lastDice);
    else strlcpy(db, "ROLL", sizeof(db));
    Ui::setButtonText(diceBtn_, db);
  }

  void onRoll() {
    if (game_.isOver() || game_.isBot[game_.turn]) return;
    int d = game_.rollAndMove();
    AudioService::playTone(400 + (uint16_t)(d * 50), 35, 40);
    draw();
    if (game_.isOver()) {
      AudioService::playSequence(SoundId::Success);
      return;
    }
    scheduleBot();
  }

  void scheduleBot() {
    if (game_.isOver() || !game_.isBot[game_.turn]) return;
    if (botTimer_) lv_timer_del(botTimer_);
    botTimer_ = lv_timer_create(
        [](lv_timer_t *t) {
          auto *s = static_cast<SnakesLaddersView *>(t->user_data);
          lv_timer_del(s->botTimer_);
          s->botTimer_ = nullptr;
          int d = s->game_.rollAndMove();
          AudioService::playTone(350 + (uint16_t)(d * 40), 28, 30);
          s->draw();
          if (s->game_.isOver()) AudioService::playSequence(SoundId::Success);
          else if (s->game_.isBot[s->game_.turn]) s->scheduleBot();
        },
        620, this);
  }
};

// ================================================================== 4. BATTLESHIP (8x8)
class BattleshipView : public GameView {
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
  BattleshipGame game_;
  bool showEnemy_ = true;
  bool waitingAi_ = false;
  lv_obj_t *statusLbl_ = nullptr;
  lv_obj_t *tabBtn_ = nullptr;
  lv_obj_t *cells_[8][8] = {{nullptr}};
  lv_obj_t *marks_[8][8] = {{nullptr}};
  lv_timer_t *aiTimer_ = nullptr;

  struct CellCtx {
    BattleshipView *self;
    int r, c;
  };
  CellCtx ctx_[8][8];

  void build() {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    lv_obj_clean(root_);
    game_.reset(Kit::randBelow(0xFFFFFFFFu));
    showEnemy_ = true;
    waitingAi_ = false;

    makeGameBar(root_, "Battleship",
                [](void *ud) {
                  auto *s = static_cast<BattleshipView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this, "New", [](void *ud) { static_cast<BattleshipView *>(ud)->resetGame(); }, this);

    lv_obj_t *top = Ui::plain(root_);
    lv_obj_set_size(top, 304, 34);
    lv_obj_set_pos(top, 8, 40);
    statusLbl_ = Ui::label(top, "Tap radar to fire!", Theme::small());
    lv_obj_set_width(statusLbl_, 192);
    lv_obj_align(statusLbl_, LV_ALIGN_LEFT_MID, 2, 0);

    tabBtn_ = Ui::button(top, "My Fleet", false,
                         [](void *ud) {
                           auto *s = static_cast<BattleshipView *>(ud);
                           s->showEnemy_ = !s->showEnemy_;
                           Ui::setButtonText(s->tabBtn_, s->showEnemy_ ? "My Fleet" : "Attack");
                           s->refresh();
                         },
                         this);
    lv_obj_set_size(tabBtn_, 98, 30);
    lv_obj_set_style_pad_all(tabBtn_, 2, 0);
    lv_obj_align(tabBtn_, LV_ALIGN_RIGHT_MID, 0, 0);

    constexpr int kSq = 36; // 8 * 36 = 288
    lv_obj_t *board = lv_obj_create(root_);
    lv_obj_remove_style_all(board);
    lv_obj_set_size(board, kSq * 8, kSq * 8);
    lv_obj_set_pos(board, (320 - kSq * 8) / 2, 84);
    lv_obj_set_style_radius(board, 8, 0);
    lv_obj_set_style_clip_corner(board, true, 0);
    lv_obj_clear_flag(board, LV_OBJ_FLAG_SCROLLABLE);

    for (int r = 0; r < 8; ++r) {
      for (int c = 0; c < 8; ++c) {
        lv_obj_t *cell = lv_obj_create(board);
        lv_obj_remove_style_all(cell);
        lv_obj_set_size(cell, kSq, kSq);
        lv_obj_set_pos(cell, c * kSq, r * kSq);
        lv_obj_set_style_bg_opa(cell, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(cell, lv_color_hex(0x0E3B5C), 0);
        lv_obj_set_style_border_width(cell, 1, 0);
        lv_obj_add_flag(cell, LV_OBJ_FLAG_CLICKABLE);
        ctx_[r][c] = {this, r, c};
        lv_obj_add_event_cb(
            cell,
            [](lv_event_t *e) {
              auto *cx = static_cast<CellCtx *>(lv_event_get_user_data(e));
              cx->self->onTap(cx->r, cx->c);
            },
            LV_EVENT_CLICKED, &ctx_[r][c]);

        lv_obj_t *m = lv_label_create(cell);
        lv_obj_set_style_text_font(m, Theme::font16(), 0);
        lv_obj_center(m);
        cells_[r][c] = cell;
        marks_[r][c] = m;
      }
    }

    lv_obj_t *hint = Ui::label(root_, "5 Ships: 4, 3, 3, 2, 2 - Sink enemy fleet!", Theme::small());
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -14);
    refresh();
  }

  void resetGame() {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    game_.reset(Kit::randBelow(0xFFFFFFFFu));
    showEnemy_ = true;
    waitingAi_ = false;
    Ui::setButtonText(tabBtn_, "My Fleet");
    lv_label_set_text(statusLbl_, "Tap radar to fire!");
    refresh();
  }

  void onTap(int r, int c) {
    if (game_.isOver() || waitingAi_ || !showEnemy_) return;
    int res = game_.playerFire(r, c);
    if (res < 0) return;
    if (res == 2) {
      AudioService::playTone(880, 70, 50);
      lv_label_set_text(statusLbl_, "HIT & SUNK enemy ship!");
    } else if (res == 1) {
      AudioService::playTone(660, 45, 45);
      lv_label_set_text(statusLbl_, "Direct HIT!");
    } else {
      AudioService::playTone(280, 35, 30);
      lv_label_set_text(statusLbl_, "Splash - Miss");
    }
    refresh();
    if (game_.isOver()) {
      AudioService::playSequence(SoundId::Success);
      lv_label_set_text(statusLbl_, "VICTORY! Enemy fleet sunk!");
      return;
    }
    waitingAi_ = true;
    aiTimer_ = lv_timer_create(
        [](lv_timer_t *t) {
          auto *s = static_cast<BattleshipView *>(t->user_data);
          lv_timer_del(s->aiTimer_);
          s->aiTimer_ = nullptr;
          int er = 0, ec = 0;
          int ar = s->game_.enemyFire(er, ec);
          s->waitingAi_ = false;
          if (s->game_.isOver()) {
            AudioService::playSequence(SoundId::Error);
            lv_label_set_text(s->statusLbl_, "DEFEAT! Your fleet sank!");
          } else {
            char msg[48];
            snprintf(msg, sizeof(msg), "CPU %s! Enemy: %d | You: %d", ar == 2 ? "SUNK" : (ar == 1 ? "HIT" : "miss"),
                     s->game_.shipsRemaining(true), s->game_.shipsRemaining(false));
            lv_label_set_text(s->statusLbl_, msg);
          }
          s->refresh();
        },
        340, this);
  }

  void refresh() {
    for (int r = 0; r < 8; ++r) {
      for (int c = 0; c < 8; ++c) {
        uint8_t shot = showEnemy_ ? game_.shotsOnEnemy[r][c] : game_.shotsOnPlayer[r][c];
        uint8_t ship = showEnemy_ ? game_.enemyShip[r][c] : game_.playerShip[r][c];
        lv_color_t bg = lv_color_hex(showEnemy_ ? 0x124E78 : 0x163A59);
        if (!showEnemy_ && ship > 0) bg = lv_color_hex(0x64748B);
        if (shot == 2) {
          bool sunk = game_.isShipSunk(showEnemy_, ship);
          bg = sunk ? lv_color_hex(0x991B1B) : lv_color_hex(0xDC2626);
        } else if (shot == 1) {
          bg = lv_color_hex(0x1E3A5F);
        }
        lv_obj_set_style_bg_color(cells_[r][c], bg, 0);
        if (shot == 2) {
          lv_label_set_text(marks_[r][c], "X");
          lv_obj_set_style_text_color(marks_[r][c], lv_color_white(), 0);
        } else if (shot == 1) {
          lv_label_set_text(marks_[r][c], "o");
          lv_obj_set_style_text_color(marks_[r][c], lv_color_hex(0x93C5FD), 0);
        } else {
          lv_label_set_text(marks_[r][c], "");
        }
      }
    }
  }
};

// ================================================================== 5. MINESWEEPER
class MinesweeperView : public GameView {
public:
  void mount(lv_obj_t *root, GameHost host) override {
    root_ = root;
    host_ = host;
    build();
  }
  void unmount() override { root_ = nullptr; }

private:
  lv_obj_t *root_ = nullptr;
  GameHost host_{};
  MinesweeperGame game_;
  bool flagMode_ = false;
  int diff_ = 1; // 0=8x8(8), 1=9x9(12), 2=10x10(16)
  lv_obj_t *statusLbl_ = nullptr;
  lv_obj_t *flagBtn_ = nullptr;
  lv_obj_t *diffBtn_ = nullptr;
  lv_obj_t *cells_[10][10] = {{nullptr}};
  lv_obj_t *lbls_[10][10] = {{nullptr}};

  struct CellCtx {
    MinesweeperView *self;
    int r, c;
  };
  CellCtx ctx_[10][10];

  void build() {
    lv_obj_clean(root_);
    int n = diff_ == 0 ? 8 : (diff_ == 1 ? 9 : 10);
    int mines = diff_ == 0 ? 8 : (diff_ == 1 ? 12 : 16);
    game_.reset(n, n, mines, Kit::randBelow(0xFFFFFFFFu));
    flagMode_ = false;

    makeGameBar(root_, "Minesweeper",
                [](void *ud) {
                  auto *s = static_cast<MinesweeperView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this, "New", [](void *ud) { static_cast<MinesweeperView *>(ud)->build(); }, this);

    lv_obj_t *top = Ui::plain(root_);
    lv_obj_set_size(top, 304, 34);
    lv_obj_set_pos(top, 8, 40);
    statusLbl_ = Ui::label(top, "", Theme::text());
    lv_obj_align(statusLbl_, LV_ALIGN_LEFT_MID, 2, 0);

    diffBtn_ = Ui::button(top, diff_ == 0 ? "8x8" : (diff_ == 1 ? "9x9" : "10x10"), false,
                          [](void *ud) {
                            auto *s = static_cast<MinesweeperView *>(ud);
                            s->diff_ = (s->diff_ + 1) % 3;
                            s->build();
                          },
                          this);
    lv_obj_set_size(diffBtn_, 64, 30);
    lv_obj_set_style_pad_all(diffBtn_, 2, 0);
    lv_obj_align(diffBtn_, LV_ALIGN_RIGHT_MID, -94, 0);

    flagBtn_ = Ui::button(top, "Mode: Dig", false,
                          [](void *ud) {
                            auto *s = static_cast<MinesweeperView *>(ud);
                            s->flagMode_ = !s->flagMode_;
                            Ui::setButtonText(s->flagBtn_, s->flagMode_ ? "Mode: Flag" : "Mode: Dig");
                            Ui::styleAsAccent(s->flagBtn_, s->flagMode_);
                          },
                          this);
    lv_obj_set_size(flagBtn_, 88, 30);
    lv_obj_set_style_pad_all(flagBtn_, 2, 0);
    lv_obj_align(flagBtn_, LV_ALIGN_RIGHT_MID, 0, 0);

    int sq = 300 / n;
    int boardPx = sq * n;
    lv_obj_t *board = Ui::plain(root_);
    lv_obj_set_size(board, boardPx, boardPx);
    lv_obj_set_pos(board, (320 - boardPx) / 2, 82);

    for (int r = 0; r < n; ++r) {
      for (int c = 0; c < n; ++c) {
        lv_obj_t *b = lv_obj_create(board);
        lv_obj_remove_style_all(b);
        lv_obj_set_size(b, sq - 2, sq - 2);
        lv_obj_set_pos(b, c * sq + 1, r * sq + 1);
        lv_obj_set_style_radius(b, 4, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        ctx_[r][c] = {this, r, c};
        lv_obj_add_event_cb(
            b,
            [](lv_event_t *e) {
              auto *cx = static_cast<CellCtx *>(lv_event_get_user_data(e));
              cx->self->onTap(cx->r, cx->c);
            },
            LV_EVENT_CLICKED, &ctx_[r][c]);
        lv_obj_t *l = lv_label_create(b);
        lv_obj_set_style_text_font(l, Theme::font14(), 0);
        lv_obj_center(l);
        cells_[r][c] = b;
        lbls_[r][c] = l;
      }
    }

    lv_obj_t *hint = Ui::label(root_, "Tap revealed numbers to chord-clear neighbors", Theme::small());
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -12);
    refresh();
  }

  void onTap(int r, int c) {
    if (game_.isOver()) return;
    if (game_.state[r][c] == 1) {
      if (game_.chord(r, c)) AudioService::playTone(620, 25, 30);
    } else if (flagMode_) {
      game_.toggleFlag(r, c);
      AudioService::playTone(460, 20, 25);
    } else {
      game_.reveal(r, c);
      AudioService::playTone(game_.status < 0 ? 180 : 600, 30, 35);
    }
    refresh();
    if (game_.status == 1) AudioService::playSequence(SoundId::Success);
    else if (game_.status == -1) AudioService::playSequence(SoundId::Error);
  }

  void refresh() {
    char st[32];
    if (game_.status == 1) strlcpy(st, "Cleared! You Win!", sizeof(st));
    else if (game_.status == -1) strlcpy(st, "BOOM! Game Over", sizeof(st));
    else snprintf(st, sizeof(st), "Mines: %d", (int)game_.mineCount - game_.flagsPlaced());
    lv_label_set_text(statusLbl_, st);

    static constexpr uint32_t kNumCol[9] = {0x94A3B8, 0x3B82F6, 0x22C55E, 0xEF4444, 0x8B5CF6,
                                            0xB91C1C, 0x06B6D4, 0xF59E0B, 0xE2E8F0};
    for (int r = 0; r < game_.rows; ++r) {
      for (int c = 0; c < game_.cols; ++c) {
        uint8_t s = game_.state[r][c];
        bool showMine = (game_.status == -1 && game_.mine[r][c]);
        if (showMine) {
          lv_obj_set_style_bg_color(cells_[r][c], s == 1 ? lv_color_hex(0xDC2626) : lv_color_hex(0x7F1D1D), 0);
          lv_label_set_text(lbls_[r][c], "*");
          lv_obj_set_style_text_color(lbls_[r][c], lv_color_white(), 0);
        } else if (s == 1) {
          lv_obj_set_style_bg_color(cells_[r][c], lv_color_mix(Theme::pal().bg, Theme::pal().tile, 128), 0);
          uint8_t a = game_.adj[r][c];
          if (a > 0) {
            char n[4];
            snprintf(n, sizeof(n), "%u", (unsigned)a);
            lv_label_set_text(lbls_[r][c], n);
            lv_obj_set_style_text_color(lbls_[r][c], lv_color_hex(kNumCol[a]), 0);
          } else {
            lv_label_set_text(lbls_[r][c], "");
          }
        } else if (s == 2) {
          lv_obj_set_style_bg_color(cells_[r][c], lv_color_hex(0xB45309), 0);
          lv_label_set_text(lbls_[r][c], "F");
          lv_obj_set_style_text_color(lbls_[r][c], lv_color_white(), 0);
        } else {
          lv_obj_set_style_bg_color(cells_[r][c], Theme::pal().tile, 0);
          lv_label_set_text(lbls_[r][c], "");
        }
      }
    }
  }
};

// ================================================================== 6. MEMORY MATCH
class MemoryView : public GameView {
public:
  void mount(lv_obj_t *root, GameHost host) override {
    root_ = root;
    host_ = host;
    build();
  }
  void unmount() override {
    if (hideTimer_) {
      lv_timer_del(hideTimer_);
      hideTimer_ = nullptr;
    }
    root_ = nullptr;
  }

private:
  lv_obj_t *root_ = nullptr;
  GameHost host_{};
  MemoryGame game_;
  bool twoP_ = false;
  lv_obj_t *statusLbl_ = nullptr;
  lv_obj_t *modeBtn_ = nullptr;
  lv_obj_t *cards_[20] = {nullptr};
  lv_obj_t *lbls_[20] = {nullptr};
  lv_timer_t *hideTimer_ = nullptr;

  struct IdxCtx {
    MemoryView *self;
    int idx;
  };
  IdxCtx ctx_[20];

  void build() {
    if (hideTimer_) {
      lv_timer_del(hideTimer_);
      hideTimer_ = nullptr;
    }
    lv_obj_clean(root_);
    game_.reset(16, twoP_, Kit::randBelow(0xFFFFFFFFu));

    makeGameBar(root_, "Memory Match",
                [](void *ud) {
                  auto *s = static_cast<MemoryView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this, "New", [](void *ud) { static_cast<MemoryView *>(ud)->resetGame(); }, this);

    lv_obj_t *top = Ui::plain(root_);
    lv_obj_set_size(top, 304, 34);
    lv_obj_set_pos(top, 8, 42);
    statusLbl_ = Ui::label(top, "", Theme::text());
    lv_obj_align(statusLbl_, LV_ALIGN_LEFT_MID, 2, 0);

    modeBtn_ = Ui::button(top, twoP_ ? "2P Mode" : "1P Solo", false,
                          [](void *ud) {
                            auto *s = static_cast<MemoryView *>(ud);
                            s->twoP_ = !s->twoP_;
                            Ui::setButtonText(s->modeBtn_, s->twoP_ ? "2P Mode" : "1P Solo");
                            s->resetGame();
                          },
                          this);
    lv_obj_set_size(modeBtn_, 88, 30);
    lv_obj_set_style_pad_all(modeBtn_, 2, 0);
    lv_obj_align(modeBtn_, LV_ALIGN_RIGHT_MID, 0, 0);

    constexpr int kSz = 66, kGap = 8;
    constexpr int kBoard = kSz * 4 + kGap * 3; // 288
    lv_obj_t *board = Ui::plain(root_);
    lv_obj_set_size(board, kBoard, kBoard);
    lv_obj_set_pos(board, (320 - kBoard) / 2, 92);

    for (int i = 0; i < 16; ++i) {
      int r = i / 4, c = i % 4;
      lv_obj_t *b = lv_obj_create(board);
      lv_obj_remove_style_all(b);
      lv_obj_set_size(b, kSz, kSz);
      lv_obj_set_pos(b, c * (kSz + kGap), r * (kSz + kGap));
      lv_obj_set_style_radius(b, 12, 0);
      lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
      lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
      ctx_[i] = {this, i};
      lv_obj_add_event_cb(
          b,
          [](lv_event_t *e) {
            auto *cx = static_cast<IdxCtx *>(lv_event_get_user_data(e));
            cx->self->onFlip(cx->idx);
          },
          LV_EVENT_CLICKED, &ctx_[i]);
      lv_obj_t *l = lv_label_create(b);
      lv_obj_set_style_text_font(l, Theme::font20(), 0);
      lv_obj_center(l);
      cards_[i] = b;
      lbls_[i] = l;
    }
    refresh();
  }

  void resetGame() {
    if (hideTimer_) {
      lv_timer_del(hideTimer_);
      hideTimer_ = nullptr;
    }
    game_.reset(16, twoP_, Kit::randBelow(0xFFFFFFFFu));
    refresh();
  }

  void onFlip(int idx) {
    if (hideTimer_ || game_.isOver()) return;
    int res = game_.flip(idx);
    if (res == 0) return;
    if (res == 2) AudioService::playTone(780, 45, 45);
    else AudioService::playTone(480, 25, 30);
    refresh();
    if (game_.isOver()) {
      AudioService::playSequence(SoundId::Success);
      return;
    }
    if (res == -1) {
      hideTimer_ = lv_timer_create(
          [](lv_timer_t *t) {
            auto *s = static_cast<MemoryView *>(t->user_data);
            lv_timer_del(s->hideTimer_);
            s->hideTimer_ = nullptr;
            s->game_.resolveMismatch();
            s->refresh();
          },
          650, this);
    }
  }

  void refresh() {
    static constexpr const char *kSyms[10] = {"A", "B", "C", "D", "E", "F", "G", "H", "I", "J"};
    static constexpr uint32_t kCols[10] = {0xE04646, 0xE69524, 0x2EA043, 0x2F81F7, 0x9E6BF0,
                                           0xDB61A2, 0x1FB6C9, 0xD4B106, 0xF97316, 0x10B981};
    char st[48];
    if (game_.isOver()) {
      if (twoP_) {
        snprintf(st, sizeof(st), "%s (%u-%u)",
                 game_.score[0] > game_.score[1] ? "P1 Wins!" : (game_.score[1] > game_.score[0] ? "P2 Wins!" : "Draw!"),
                 (unsigned)game_.score[0], (unsigned)game_.score[1]);
      } else {
        snprintf(st, sizeof(st), "Cleared in %u moves!", (unsigned)game_.moves);
      }
    } else if (twoP_) {
      snprintf(st, sizeof(st), "P%d's turn | P1:%u P2:%u", game_.turn + 1, (unsigned)game_.score[0],
               (unsigned)game_.score[1]);
    } else {
      snprintf(st, sizeof(st), "Pairs: %u/8 | Moves: %u", (unsigned)game_.score[0], (unsigned)game_.moves);
    }
    lv_label_set_text(statusLbl_, st);

    for (int i = 0; i < 16; ++i) {
      bool faceUp = game_.matched[i] || i == game_.pick1 || i == game_.pick2;
      if (faceUp) {
        uint8_t s = game_.symbol[i] % 10;
        lv_obj_set_style_bg_color(cards_[i], lv_color_hex(kCols[s]), 0);
        lv_obj_set_style_bg_opa(cards_[i], game_.matched[i] ? LV_OPA_70 : LV_OPA_COVER, 0);
        lv_label_set_text(lbls_[i], kSyms[s]);
        lv_obj_set_style_text_color(lbls_[i], lv_color_white(), 0);
      } else {
        lv_obj_set_style_bg_color(cards_[i], Theme::pal().tile, 0);
        lv_obj_set_style_bg_opa(cards_[i], LV_OPA_COVER, 0);
        lv_label_set_text(lbls_[i], "?");
        lv_obj_set_style_text_color(lbls_[i], Theme::pal().muted, 0);
      }
    }
  }
};

} // namespace

GameView *createDotsBoxesView() { return new (std::nothrow) DotsBoxesView(); }
GameView *createMorrisView() { return new (std::nothrow) MorrisView(); }
GameView *createSnakesLaddersView() { return new (std::nothrow) SnakesLaddersView(); }
GameView *createBattleshipView() { return new (std::nothrow) BattleshipView(); }
GameView *createMinesweeperView() { return new (std::nothrow) MinesweeperView(); }
GameView *createMemoryView() { return new (std::nothrow) MemoryView(); }

} // namespace gamesui
