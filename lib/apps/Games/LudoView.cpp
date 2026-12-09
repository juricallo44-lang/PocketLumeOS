#include "GameView.h"

#include <esp_heap_caps.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>

#include "AppKit.h"
#include "AudioService.h"
#include "Theme.h"
#include "Widgets.h"
#include "os_logic/ludo.h"

namespace gamesui {
namespace {

using oslogic::LudoCoord;
using oslogic::LudoGame;

constexpr int kCellPx = 20;
constexpr int kBoardPx = kCellPx * 15; // 300

lv_color_t ludoColor(int p) {
  static constexpr uint32_t kCols[4] = {0xD9383A, 0x2AA14F, 0xE6B012, 0x2B72D6};
  return lv_color_hex(kCols[p & 3]);
}

lv_color_t ludoLight(int p) {
  static constexpr uint32_t kCols[4] = {0xF7D4D4, 0xD2F0DB, 0xFAF0CA, 0xD4E4FA};
  return lv_color_hex(kCols[p & 3]);
}

class LudoView : public GameView {
public:
  void mount(lv_obj_t *root, GameHost host) override {
    root_ = root;
    host_ = host;
    showSetup();
  }

  void unmount() override {
    stopBotTimer();
    freeCanvas();
    root_ = nullptr;
  }

  void onPause() override {
    if (botTimer_) lv_timer_pause(botTimer_);
  }

  void onResume() override {
    if (botTimer_) lv_timer_resume(botTimer_);
  }

  bool onBack() override {
    if (inGame_) {
      showSetup();
      return true;
    }
    return false;
  }

private:
  lv_obj_t *root_ = nullptr;
  GameHost host_{};

  int preset_ = 1; // 0=1v1 Bot, 1=1v3 Bots, 2=2P Local, 3=3P Local, 4=4P Local
  bool inGame_ = false;
  LudoGame game_;

  lv_obj_t *presetBtns_[5] = {nullptr};
  lv_obj_t *canvas_ = nullptr;
  lv_color_t *canvasBuf_ = nullptr;
  lv_obj_t *statusLbl_ = nullptr;
  lv_obj_t *diceBtn_ = nullptr;
  lv_obj_t *diceLbl_ = nullptr;
  lv_obj_t *tokBtns_[4] = {nullptr};
  lv_timer_t *botTimer_ = nullptr;

  struct IdxCtx {
    LudoView *self;
    int idx;
  };
  IdxCtx presetCtx_[5];
  IdxCtx tokCtx_[4];

  void stopBotTimer() {
    if (botTimer_) {
      lv_timer_del(botTimer_);
      botTimer_ = nullptr;
    }
  }

  void freeCanvas() {
    if (canvasBuf_) {
      heap_caps_free(canvasBuf_);
      canvasBuf_ = nullptr;
    }
    canvas_ = nullptr;
  }

  void showSetup() {
    stopBotTimer();
    freeCanvas();
    inGame_ = false;
    Ui::closeAllModals();
    lv_obj_clean(root_);

    makeGameBar(root_, "Ludo",
                [](void *ud) {
                  auto *s = static_cast<LudoView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this);

    lv_obj_t *body = Ui::column(root_, 8);
    lv_obj_set_size(body, 320, 432 - 36);
    lv_obj_set_pos(body, 0, 36);
    lv_obj_set_style_pad_all(body, 12, 0);

    Ui::sectionTitle(body, "MATCH SETUP");
    const char *names[5] = {
        "1 Player vs 1 Bot (Red vs Yellow)",
        "1 Player vs 3 Bots (Full 4-Color)",
        "2 Players Pass & Play",
        "3 Players Pass & Play",
        "4 Players Pass & Play",
    };
    for (int i = 0; i < 5; ++i) {
      presetCtx_[i] = {this, i};
      presetBtns_[i] = Ui::button(body, names[i], i == preset_,
                                  [](void *ud) {
                                    auto *c = static_cast<IdxCtx *>(ud);
                                    c->self->preset_ = c->idx;
                                    for (int k = 0; k < 5; ++k)
                                      if (c->self->presetBtns_[k])
                                        Ui::styleAsAccent(c->self->presetBtns_[k], c->self->preset_ == k);
                                  },
                                  &presetCtx_[i]);
      lv_obj_set_width(presetBtns_[i], lv_pct(100));
      lv_obj_set_height(presetBtns_[i], 40);
    }

    lv_obj_t *start = Ui::button(body, "Start Ludo", true,
                                 [](void *ud) { static_cast<LudoView *>(ud)->startGame(); }, this);
    lv_obj_set_width(start, lv_pct(100));
    lv_obj_set_height(start, 44);
  }

  void startGame() {
    stopBotTimer();
    freeCanvas();
    Ui::closeAllModals();
    lv_obj_clean(root_);

    int players = 4;
    bool bots[4] = {false, false, false, false};
    if (preset_ == 0) {
      players = 2;
      bots[2] = true;
    } else if (preset_ == 1) {
      players = 4;
      bots[1] = bots[2] = bots[3] = true;
    } else if (preset_ == 2) {
      players = 2;
    } else if (preset_ == 3) {
      players = 3;
    } else {
      players = 4;
    }
    game_.reset(players, bots, Kit::randBelow(0xFFFFFFFFu));
    inGame_ = true;

    makeGameBar(root_, "Ludo",
                [](void *ud) { static_cast<LudoView *>(ud)->showSetup(); }, this, "New",
                [](void *ud) { static_cast<LudoView *>(ud)->startGame(); }, this);

    // 300x300 Canvas board (y=39..339)
    canvasBuf_ = static_cast<lv_color_t *>(
        heap_caps_malloc((size_t)kBoardPx * kBoardPx * sizeof(lv_color_t), MALLOC_CAP_SPIRAM));
    canvas_ = lv_canvas_create(root_);
    if (canvasBuf_) {
      lv_canvas_set_buffer(canvas_, canvasBuf_, kBoardPx, kBoardPx, LV_IMG_CF_TRUE_COLOR);
    }
    lv_obj_set_size(canvas_, kBoardPx, kBoardPx);
    lv_obj_set_pos(canvas_, 10, 39);
    lv_obj_add_flag(canvas_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        canvas_, [](lv_event_t *e) { static_cast<LudoView *>(lv_event_get_user_data(e))->onBoardTap(); },
        LV_EVENT_CLICKED, this);

    // Bottom panel (y=344..428)
    statusLbl_ = lv_label_create(root_);
    lv_obj_add_style(statusLbl_, Theme::small(), 0);
    lv_obj_set_width(statusLbl_, 214);
    lv_label_set_long_mode(statusLbl_, LV_LABEL_LONG_WRAP);
    lv_obj_set_pos(statusLbl_, 10, 344);

    lv_obj_t *tokRow = Ui::row(root_, 6);
    lv_obj_set_size(tokRow, 214, 38);
    lv_obj_set_pos(tokRow, 10, 384);
    for (int t = 0; t < 4; ++t) {
      tokCtx_[t] = {this, t};
      char tl[8];
      snprintf(tl, sizeof(tl), "#%d", t + 1);
      tokBtns_[t] = Ui::button(tokRow, tl, false,
                               [](void *ud) {
                                 auto *c = static_cast<IdxCtx *>(ud);
                                 c->self->tryMoveToken(c->idx);
                               },
                               &tokCtx_[t]);
      lv_obj_set_flex_grow(tokBtns_[t], 1);
      lv_obj_set_height(tokBtns_[t], 36);
      lv_obj_set_style_pad_hor(tokBtns_[t], 2, 0);
    }

    // Big Dice button (right)
    diceBtn_ = lv_obj_create(root_);
    lv_obj_remove_style_all(diceBtn_);
    lv_obj_set_size(diceBtn_, 78, 76);
    lv_obj_set_pos(diceBtn_, 232, 346);
    lv_obj_set_style_radius(diceBtn_, 14, 0);
    lv_obj_set_style_bg_opa(diceBtn_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(diceBtn_, lv_color_white(), 0);
    lv_obj_set_style_border_width(diceBtn_, 2, 0);
    lv_obj_add_flag(diceBtn_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(diceBtn_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(
        diceBtn_, [](lv_event_t *e) { static_cast<LudoView *>(lv_event_get_user_data(e))->onDiceTap(); },
        LV_EVENT_CLICKED, this);

    diceLbl_ = lv_label_create(diceBtn_);
    lv_obj_set_style_text_font(diceLbl_, Theme::font20(), 0);
    lv_obj_set_style_text_color(diceLbl_, lv_color_white(), 0);
    lv_obj_set_style_text_align(diceLbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(diceLbl_);

    renderAll();
    scheduleBotIfNeeded();
  }

  void drawRect(int x, int y, int w, int h, lv_color_t bg, lv_color_t border, int bw = 1, int rad = 0) {
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = bg;
    d.bg_opa = LV_OPA_COVER;
    d.border_color = border;
    d.border_width = bw;
    d.border_opa = bw > 0 ? LV_OPA_COVER : LV_OPA_TRANSP;
    d.radius = rad;
    lv_canvas_draw_rect(canvas_, x, y, w, h, &d);
  }

  void drawBoard() {
    if (!canvas_ || !canvasBuf_) return;
    lv_canvas_fill_bg(canvas_, lv_color_hex(0xF5F6F8), LV_OPA_COVER);

    // 4 colored yards (6x6 cells = 120x120 px)
    constexpr int kYardOrigin[4][2] = {{0, 0}, {0, 9}, {9, 9}, {9, 0}};
    for (int p = 0; p < 4; ++p) {
      int x = kYardOrigin[p][1] * kCellPx;
      int y = kYardOrigin[p][0] * kCellPx;
      drawRect(x, y, 6 * kCellPx, 6 * kCellPx, ludoColor(p), lv_color_hex(0x22262E), 1);
      drawRect(x + 14, y + 14, 6 * kCellPx - 28, 6 * kCellPx - 28, lv_color_white(), lv_color_hex(0x22262E), 1, 10);
      // 4 yard spots
      for (int t = 0; t < 4; ++t) {
        LudoCoord c = LudoGame::tokenCoord(p, t, -1);
        drawRect(c.c * kCellPx + 2, c.r * kCellPx + 2, kCellPx - 4, kCellPx - 4, ludoLight(p), ludoColor(p), 1,
                 LV_RADIUS_CIRCLE);
      }
    }

    // 52 outer track cells
    for (int g = 0; g < 52; ++g) {
      LudoCoord c = LudoGame::trackCoord(g);
      lv_color_t bg = lv_color_white();
      if (g == 0) bg = ludoColor(0);
      else if (g == 13) bg = ludoColor(1);
      else if (g == 26) bg = ludoColor(2);
      else if (g == 39) bg = ludoColor(3);
      else if (LudoGame::isSafeGlobal(g)) bg = lv_color_hex(0xFCE8A6);
      drawRect(c.c * kCellPx, c.r * kCellPx, kCellPx, kCellPx, bg, lv_color_hex(0xAEB4BE), 1);
      if (LudoGame::isSafeGlobal(g)) {
        drawRect(c.c * kCellPx + 6, c.r * kCellPx + 6, 8, 8, lv_color_hex(0xF5B400), lv_color_hex(0x7A5400), 1,
                 LV_RADIUS_CIRCLE);
      }
    }

    // 4 colored home stretches
    for (int p = 0; p < 4; ++p) {
      for (int rel = 51; rel <= 55; ++rel) {
        LudoCoord c = LudoGame::tokenCoord(p, 0, rel);
        drawRect(c.c * kCellPx, c.r * kCellPx, kCellPx, kCellPx, ludoColor(p), lv_color_hex(0xAEB4BE), 1);
      }
    }

    // Center 3x3 Home (60x60 at (120,120)) with 4 colored triangles
    lv_point_t tri[3];
    lv_draw_rect_dsc_t pd;
    lv_draw_rect_dsc_init(&pd);
    pd.bg_opa = LV_OPA_COVER;
    // Left (Red)
    pd.bg_color = ludoColor(0);
    tri[0] = {120, 120}; tri[1] = {120, 180}; tri[2] = {150, 150};
    lv_canvas_draw_polygon(canvas_, tri, 3, &pd);
    // Top (Green)
    pd.bg_color = ludoColor(1);
    tri[0] = {120, 120}; tri[1] = {180, 120}; tri[2] = {150, 150};
    lv_canvas_draw_polygon(canvas_, tri, 3, &pd);
    // Right (Yellow)
    pd.bg_color = ludoColor(2);
    tri[0] = {180, 120}; tri[1] = {180, 180}; tri[2] = {150, 150};
    lv_canvas_draw_polygon(canvas_, tri, 3, &pd);
    // Bottom (Blue)
    pd.bg_color = ludoColor(3);
    tri[0] = {120, 180}; tri[1] = {180, 180}; tri[2] = {150, 150};
    lv_canvas_draw_polygon(canvas_, tri, 3, &pd);

    // Draw tokens (offset slightly when multiple share a cell)
    for (int p = 0; p < 4; ++p) {
      if (!game_.active[p]) continue;
      for (int t = 0; t < 4; ++t) {
        LudoCoord c = LudoGame::tokenCoord(p, t, game_.pos[p][t]);
        int cx = c.c * kCellPx + kCellPx / 2;
        int cy = c.r * kCellPx + kCellPx / 2;
        // Small offset for tokens sharing the exact same cell
        int dupIdx = 0;
        for (int op = 0; op <= p; ++op) {
          if (!game_.active[op]) continue;
          int maxT = (op == p) ? t : 4;
          for (int ot = 0; ot < maxT; ++ot) {
            LudoCoord oc = LudoGame::tokenCoord(op, ot, game_.pos[op][ot]);
            if (oc.r == c.r && oc.c == c.c) ++dupIdx;
          }
        }
        static constexpr int8_t kOff[4][2] = {{0, 0}, {-3, -3}, {3, -3}, {0, 3}};
        cx += kOff[dupIdx & 3][0];
        cy += kOff[dupIdx & 3][1];

        bool movable = !game_.isOver() && !game_.isBot[game_.turn] && game_.canMoveToken(p, t);
        if (movable) {
          drawRect(cx - 10, cy - 10, 20, 20, lv_color_hex(0xFFF37A), lv_color_hex(0x1B1D22), 2, LV_RADIUS_CIRCLE);
        }
        drawRect(cx - 7, cy - 7, 14, 14, ludoColor(p), lv_color_white(), 2, LV_RADIUS_CIRCLE);

        // Tiny number label inside token
        lv_draw_label_dsc_t ld;
        lv_draw_label_dsc_init(&ld);
        ld.color = lv_color_white();
        ld.font = Theme::font12();
        ld.align = LV_TEXT_ALIGN_CENTER;
        char num[2] = {(char)('1' + t), '\0'};
        lv_canvas_draw_text(canvas_, cx - 6, cy - 6, 12, &ld, num);
      }
    }
    lv_obj_invalidate(canvas_);
  }

  void renderAll() {
    drawBoard();
    lv_label_set_text(statusLbl_, game_.lastAction);
    lv_obj_set_style_bg_color(diceBtn_, ludoColor(game_.turn), 0);
    if (game_.isOver()) {
      lv_label_set_text(diceLbl_, "WIN");
    } else if (game_.dice == 0) {
      lv_label_set_text(diceLbl_, game_.isBot[game_.turn] ? "..." : "ROLL");
    } else {
      char d[16];
      snprintf(d, sizeof(d), "[ %d ]", (int)game_.dice);
      lv_label_set_text(diceLbl_, d);
    }
    bool humanTurn = !game_.isOver() && !game_.isBot[game_.turn];
    for (int t = 0; t < 4; ++t) {
      bool can = humanTurn && game_.canMoveToken(game_.turn, t);
      Ui::styleAsAccent(tokBtns_[t], can);
      if (can) lv_obj_clear_state(tokBtns_[t], LV_STATE_DISABLED);
      else lv_obj_add_state(tokBtns_[t], LV_STATE_DISABLED);
    }
  }

  void onDiceTap() {
    if (game_.isOver() || game_.isBot[game_.turn] || !game_.needsRoll()) return;
    int d = game_.rollDice();
    AudioService::playTone(400 + (uint16_t)(d * 60), 40, 45);
    // Auto-move if only 1 legal token exists? Even better: let player tap or auto-move when 1 move!
    int moves[4];
    int cnt = game_.legalTokens(game_.turn, moves);
    if (cnt == 1 && !game_.isBot[game_.turn]) {
      renderAll();
      // Give brief visual feedback then still allow tap or immediate move: let's let player tap token # or board!
    } else {
      renderAll();
    }
    scheduleBotIfNeeded();
  }

  void onBoardTap() {
    if (game_.isOver() || game_.isBot[game_.turn] || game_.needsRoll()) return;
    lv_indev_t *in = lv_indev_get_act();
    if (!in) return;
    lv_point_t pt;
    lv_indev_get_point(in, &pt);
    lv_area_t area;
    lv_obj_get_coords(canvas_, &area);
    int lx = pt.x - area.x1;
    int ly = pt.y - area.y1;

    int bestTok = -1;
    int bestDist = 30 * 30;
    int p = game_.turn;
    for (int t = 0; t < 4; ++t) {
      if (!game_.canMoveToken(p, t)) continue;
      LudoCoord c = LudoGame::tokenCoord(p, t, game_.pos[p][t]);
      int cx = c.c * kCellPx + kCellPx / 2;
      int cy = c.r * kCellPx + kCellPx / 2;
      int dx = lx - cx, dy = ly - cy;
      int d2 = dx * dx + dy * dy;
      if (d2 < bestDist) {
        bestDist = d2;
        bestTok = t;
      }
    }
    if (bestTok >= 0) tryMoveToken(bestTok);
  }

  void tryMoveToken(int tokIdx) {
    if (game_.isOver() || game_.isBot[game_.turn]) return;
    if (!game_.moveToken(tokIdx)) return;
    AudioService::playTone(680, 35, 40);
    afterStep();
  }

  void afterStep() {
    renderAll();
    if (game_.isOver()) {
      stopBotTimer();
      AudioService::playSequence(SoundId::Success);
      Ui::choice("Ludo Winner!", game_.lastAction, "Play Again", "Setup",
                 [](void *ud, int ans) {
                   auto *s = static_cast<LudoView *>(ud);
                   if (ans == 1) s->startGame();
                   else if (ans == 0) s->showSetup();
                 },
                 this);
      return;
    }
    scheduleBotIfNeeded();
  }

  void scheduleBotIfNeeded() {
    stopBotTimer();
    if (game_.isOver() || !game_.isBot[game_.turn]) return;
    botTimer_ = lv_timer_create(
        [](lv_timer_t *t) {
          auto *s = static_cast<LudoView *>(t->user_data);
          lv_timer_del(s->botTimer_);
          s->botTimer_ = nullptr;
          if (s->game_.isOver() || !s->game_.isBot[s->game_.turn]) return;
          if (s->game_.needsRoll()) {
            int d = s->game_.rollDice();
            AudioService::playTone(380 + (uint16_t)(d * 40), 25, 25);
            s->renderAll();
            s->scheduleBotIfNeeded();
          } else {
            int tok = s->game_.chooseBotToken();
            if (tok >= 0) s->game_.moveToken(tok);
            AudioService::playTone(580, 25, 25);
            s->afterStep();
          }
        },
        450, this);
  }
};

} // namespace

GameView *createLudoView() { return new (std::nothrow) LudoView(); }

} // namespace gamesui
