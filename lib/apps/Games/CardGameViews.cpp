#include "GameView.h"

#include <new>
#include <stdio.h>
#include <string.h>

#include "AppKit.h"
#include "AudioService.h"
#include "Theme.h"
#include "Widgets.h"
#include "os_logic/cardgames.h"

namespace gamesui {
namespace {

using namespace oslogic;

// Shared playing card widget builder (white face, red/black text, clean rounded corners)
lv_obj_t *makePlayingCardObj(lv_obj_t *parent, const PlayingCard &c, bool faceDown, lv_coord_t w, lv_coord_t h) {
  lv_obj_t *card = lv_obj_create(parent);
  lv_obj_remove_style_all(card);
  lv_obj_set_size(card, w, h);
  lv_obj_set_style_radius(card, 8, 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(card, 2, 0);
  lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

  if (faceDown) {
    lv_obj_set_style_bg_color(card, lv_color_hex(0x1E40AF), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0xDBEAFE), 0);
    lv_obj_t *l = lv_label_create(card);
    lv_obj_set_style_text_font(l, Theme::font14(), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0x93C5FD), 0);
    lv_label_set_text(l, "##");
    lv_obj_center(l);
    return card;
  }

  lv_obj_set_style_bg_color(card, lv_color_hex(0xFAFBFD), 0);
  lv_obj_set_style_border_color(card, c.isRed() ? lv_color_hex(0xDC2626) : lv_color_hex(0x1E293B), 0);

  char txt[6];
  formatCard(c, txt);
  lv_obj_t *l = lv_label_create(card);
  lv_obj_set_style_text_font(l, w >= 52 ? Theme::font16() : Theme::font12(), 0);
  lv_obj_set_style_text_color(l, c.isRed() ? lv_color_hex(0xDC2626) : lv_color_hex(0x0F172A), 0);
  lv_label_set_text(l, txt);
  lv_obj_center(l);
  return card;
}

// ================================================================== 1. BLACKJACK (21)
class BlackjackView : public GameView {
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
  BlackjackGame game_;
  lv_obj_t *chipsLbl_ = nullptr;
  lv_obj_t *dealerLbl_ = nullptr;
  lv_obj_t *dealerRow_ = nullptr;
  lv_obj_t *playerLbl_ = nullptr;
  lv_obj_t *playerRow_ = nullptr;
  lv_obj_t *resultLbl_ = nullptr;
  lv_obj_t *actRow_ = nullptr;

  void build() {
    lv_obj_clean(root_);
    game_.init(Kit::randBelow(0xFFFFFFFFu));

    makeGameBar(root_, "Blackjack 21",
                [](void *ud) {
                  auto *s = static_cast<BlackjackView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this, "Reset", [](void *ud) { static_cast<BlackjackView *>(ud)->build(); }, this);

    // Green felt table container
    lv_obj_t *felt = lv_obj_create(root_);
    lv_obj_remove_style_all(felt);
    lv_obj_set_size(felt, 304, 330);
    lv_obj_set_pos(felt, 8, 42);
    lv_obj_set_style_bg_color(felt, lv_color_hex(0x14532D), 0);
    lv_obj_set_style_bg_opa(felt, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(felt, 14, 0);
    lv_obj_clear_flag(felt, LV_OBJ_FLAG_SCROLLABLE);

    chipsLbl_ = lv_label_create(felt);
    lv_obj_set_style_text_font(chipsLbl_, Theme::font14(), 0);
    lv_obj_set_style_text_color(chipsLbl_, lv_color_hex(0xFDE047), 0);
    lv_obj_set_pos(chipsLbl_, 12, 8);

    dealerLbl_ = lv_label_create(felt);
    lv_obj_set_style_text_font(dealerLbl_, Theme::font14(), 0);
    lv_obj_set_style_text_color(dealerLbl_, lv_color_white(), 0);
    lv_obj_set_pos(dealerLbl_, 12, 34);

    dealerRow_ = Ui::row(felt, 6);
    lv_obj_set_size(dealerRow_, 284, 82);
    lv_obj_set_pos(dealerRow_, 10, 56);

    playerLbl_ = lv_label_create(felt);
    lv_obj_set_style_text_font(playerLbl_, Theme::font14(), 0);
    lv_obj_set_style_text_color(playerLbl_, lv_color_white(), 0);
    lv_obj_set_pos(playerLbl_, 12, 152);

    playerRow_ = Ui::row(felt, 6);
    lv_obj_set_size(playerRow_, 284, 82);
    lv_obj_set_pos(playerRow_, 10, 174);

    resultLbl_ = lv_label_create(felt);
    lv_obj_set_style_text_font(resultLbl_, Theme::font14(), 0);
    lv_obj_set_style_text_color(resultLbl_, lv_color_hex(0xFEF08A), 0);
    lv_obj_set_width(resultLbl_, 280);
    lv_obj_set_style_text_align(resultLbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(resultLbl_, LV_LABEL_LONG_WRAP);
    lv_obj_set_pos(resultLbl_, 12, 272);

    actRow_ = Ui::row(root_, 8);
    lv_obj_set_size(actRow_, 304, 48);
    lv_obj_set_pos(actRow_, 8, 378);

    refresh();
  }

  void refresh() {
    char buf[48];
    snprintf(buf, sizeof(buf), "Chips: $%ld   |   Bet: $%ld", (long)game_.chips, (long)game_.bet);
    lv_label_set_text(chipsLbl_, buf);

    lv_obj_clean(dealerRow_);
    bool hideHole = (game_.phase == BlackjackPhase::PlayerTurn);
    for (int i = 0; i < game_.dealerCount; ++i) {
      makePlayingCardObj(dealerRow_, game_.dealer[i], hideHole && i == 1, 52, 74);
    }
    if (game_.dealerCount == 0) lv_label_set_text(dealerLbl_, "Dealer");
    else if (hideHole) {
      snprintf(buf, sizeof(buf), "Dealer (%d + ?)", BlackjackGame::handValue(game_.dealer, 1));
      lv_label_set_text(dealerLbl_, buf);
    } else {
      snprintf(buf, sizeof(buf), "Dealer (%d)", BlackjackGame::handValue(game_.dealer, game_.dealerCount));
      lv_label_set_text(dealerLbl_, buf);
    }

    lv_obj_clean(playerRow_);
    for (int i = 0; i < game_.playerCount; ++i) {
      makePlayingCardObj(playerRow_, game_.player[i], false, 52, 74);
    }
    if (game_.playerCount == 0) lv_label_set_text(playerLbl_, "You");
    else {
      snprintf(buf, sizeof(buf), "You (%d)", BlackjackGame::handValue(game_.player, game_.playerCount));
      lv_label_set_text(playerLbl_, buf);
    }
    lv_label_set_text(resultLbl_, game_.result);

    lv_obj_clean(actRow_);
    if (game_.phase == BlackjackPhase::PlayerTurn) {
      lv_obj_t *h = Ui::button(actRow_, "Hit", true,
                               [](void *ud) {
                                 auto *s = static_cast<BlackjackView *>(ud);
                                 s->game_.hit();
                                 AudioService::playTone(620, 28, 35);
                                 s->refresh();
                               },
                               this);
      lv_obj_t *st = Ui::button(actRow_, "Stand", false,
                                [](void *ud) {
                                  auto *s = static_cast<BlackjackView *>(ud);
                                  s->game_.stand();
                                  AudioService::playTone(480, 35, 35);
                                  s->refresh();
                                },
                                this);
      lv_obj_set_flex_grow(h, 1);
      lv_obj_set_flex_grow(st, 1);
      lv_obj_set_height(h, 44);
      lv_obj_set_height(st, 44);
      if (game_.playerCount == 2 && game_.chips >= game_.bet) {
        lv_obj_t *db = Ui::button(actRow_, "2x", false,
                                  [](void *ud) {
                                    auto *s = static_cast<BlackjackView *>(ud);
                                    s->game_.doubleDown();
                                    AudioService::playTone(760, 40, 40);
                                    s->refresh();
                                  },
                                  this);
        lv_obj_set_size(db, 64, 44);
      }
    } else {
      lv_obj_t *bm = Ui::button(actRow_, "-25", false,
                                [](void *ud) {
                                  auto *s = static_cast<BlackjackView *>(ud);
                                  s->game_.setBet(s->game_.bet - 25);
                                  s->refresh();
                                },
                                this);
      lv_obj_t *bp = Ui::button(actRow_, "+25", false,
                                [](void *ud) {
                                  auto *s = static_cast<BlackjackView *>(ud);
                                  s->game_.setBet(s->game_.bet + 25);
                                  s->refresh();
                                },
                                this);
      lv_obj_t *dl = Ui::button(actRow_, "Deal", true,
                                [](void *ud) {
                                  auto *s = static_cast<BlackjackView *>(ud);
                                  s->game_.deal();
                                  AudioService::playTone(540, 30, 35);
                                  s->refresh();
                                },
                                this);
      lv_obj_set_size(bm, 64, 44);
      lv_obj_set_size(bp, 64, 44);
      lv_obj_set_flex_grow(dl, 1);
      lv_obj_set_height(dl, 44);
    }
  }
};

// ================================================================== 2. KLONDIKE SOLITAIRE
class SolitaireView : public GameView {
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
  SolitaireGame game_;
  int selKind_ = 0; // 0=none, 1=waste, 2=tab
  int selCol_ = -1;
  int selCardIdx_ = -1;
  lv_obj_t *table_ = nullptr;
  lv_obj_t *statusLbl_ = nullptr;

  struct TapCtx {
    SolitaireView *self;
    int kind; // 1=stock, 2=waste, 3=found, 4=tab
    int col;
    int idx;
  };
  TapCtx ctxPool_[160];
  int ctxUsed_ = 0;

  TapCtx *allocCtx(int kind, int col, int idx) {
    if (ctxUsed_ >= 160) return &ctxPool_[159];
    ctxPool_[ctxUsed_] = {this, kind, col, idx};
    return &ctxPool_[ctxUsed_++];
  }

  void build() {
    lv_obj_clean(root_);
    game_.reset(Kit::randBelow(0xFFFFFFFFu));
    selKind_ = 0;
    selCol_ = selCardIdx_ = -1;

    makeGameBar(root_, "Solitaire",
                [](void *ud) {
                  auto *s = static_cast<SolitaireView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this, "New", [](void *ud) { static_cast<SolitaireView *>(ud)->build(); }, this);

    table_ = lv_obj_create(root_);
    lv_obj_remove_style_all(table_);
    lv_obj_set_size(table_, 320, 366);
    lv_obj_set_pos(table_, 0, 36);
    lv_obj_set_style_bg_color(table_, lv_color_hex(0x14532D), 0);
    lv_obj_set_style_bg_opa(table_, LV_OPA_COVER, 0);
    lv_obj_clear_flag(table_, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *bot = Ui::plain(root_);
    lv_obj_set_size(bot, 320, 30);
    lv_obj_set_pos(bot, 0, 402);
    statusLbl_ = Ui::label(bot, "", Theme::small());
    lv_obj_align(statusLbl_, LV_ALIGN_LEFT_MID, 10, 0);

    lv_obj_t *autoBtn = Ui::button(bot, "Auto", false,
                                   [](void *ud) {
                                     auto *s = static_cast<SolitaireView *>(ud);
                                     if (s->game_.autoMoveFoundation()) {
                                       AudioService::playTone(760, 28, 35);
                                       s->selKind_ = 0;
                                       s->render();
                                     }
                                   },
                                   this);
    lv_obj_set_size(autoBtn, 68, 24);
    lv_obj_set_style_pad_all(autoBtn, 2, 0);
    lv_obj_align(autoBtn, LV_ALIGN_RIGHT_MID, -8, 0);

    render();
  }

  void bindTap(lv_obj_t *o, int kind, int col, int idx) {
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        o,
        [](lv_event_t *e) {
          auto *c = static_cast<TapCtx *>(lv_event_get_user_data(e));
          c->self->onTap(c->kind, c->col, c->idx);
        },
        LV_EVENT_CLICKED, allocCtx(kind, col, idx));
  }

  void onTap(int kind, int col, int idx) {
    if (game_.won) return;
    if (kind == 1) { // Stock
      selKind_ = 0;
      game_.drawStock();
      AudioService::playTone(460, 20, 25);
      render();
      return;
    }
    if (kind == 2) { // Waste
      if (selKind_ == 1) {
        if (game_.moveWasteToFoundation()) AudioService::playTone(780, 30, 35);
        selKind_ = 0;
      } else if (game_.wasteCount > 0) {
        selKind_ = 1;
      }
      render();
      return;
    }
    if (kind == 3) { // Foundation
      bool ok = false;
      if (selKind_ == 1) ok = game_.moveWasteToFoundation();
      else if (selKind_ == 2) ok = game_.moveTabToFoundation(selCol_);
      selKind_ = 0;
      if (ok) AudioService::playTone(820, 35, 40);
      render();
      return;
    }
    if (kind == 4) { // Tableau
      if (selKind_ == 1) {
        if (game_.moveWasteToTab(col)) AudioService::playTone(620, 25, 30);
        selKind_ = 0;
        render();
        return;
      }
      if (selKind_ == 2) {
        if (selCol_ == col) {
          // Double tap same column -> try foundation
          if (game_.moveTabToFoundation(col)) AudioService::playTone(820, 30, 35);
          selKind_ = 0;
          render();
          return;
        }
        if (game_.moveTabToTab(selCol_, selCardIdx_, col)) {
          AudioService::playTone(620, 25, 30);
          selKind_ = 0;
          render();
          return;
        }
      }
      // Select this face-up card
      if (idx >= game_.tabFaceUp[col] && idx < game_.tabCount[col]) {
        selKind_ = 2;
        selCol_ = col;
        selCardIdx_ = idx;
        render();
      } else {
        selKind_ = 0;
        render();
      }
    }
  }

  void render() {
    ctxUsed_ = 0;
    lv_obj_clean(table_);

    constexpr int kW = 41, kH = 54, kGap = 4;
    // Top row: Stock (col 0), Waste (col 1), 4 Foundations (cols 3..6)
    auto makeSlot = [&](int colIdx, const char *txt) {
      lv_obj_t *s = lv_obj_create(table_);
      lv_obj_remove_style_all(s);
      lv_obj_set_size(s, kW, kH);
      lv_obj_set_pos(s, 4 + colIdx * (kW + kGap), 8);
      lv_obj_set_style_radius(s, 7, 0);
      lv_obj_set_style_bg_color(s, lv_color_hex(0x0E3D21), 0);
      lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
      lv_obj_set_style_border_color(s, lv_color_hex(0x2E7D4B), 0);
      lv_obj_set_style_border_width(s, 1, 0);
      lv_obj_t *l = lv_label_create(s);
      lv_obj_set_style_text_font(l, Theme::font12(), 0);
      lv_obj_set_style_text_color(l, lv_color_hex(0x86EFAC), 0);
      lv_label_set_text(l, txt);
      lv_obj_center(l);
      return s;
    };

    lv_obj_t *stockObj = game_.stockCount > 0 ? makePlayingCardObj(table_, {0, 1}, true, kW, kH) : makeSlot(0, "R");
    lv_obj_set_pos(stockObj, 4, 8);
    bindTap(stockObj, 1, 0, 0);

    lv_obj_t *wasteObj =
        game_.wasteCount > 0 ? makePlayingCardObj(table_, game_.waste[game_.wasteCount - 1], false, kW, kH) : makeSlot(1, "");
    lv_obj_set_pos(wasteObj, 4 + (kW + kGap), 8);
    if (selKind_ == 1) {
      lv_obj_set_style_border_color(wasteObj, lv_color_hex(0xFACC15), 0);
      lv_obj_set_style_border_width(wasteObj, 3, 0);
    }
    bindTap(wasteObj, 2, 0, 0);

    for (int f = 0; f < 4; ++f) {
      lv_obj_t *fo = game_.foundCount[f] > 0
                         ? makePlayingCardObj(table_, game_.found[f][game_.foundCount[f] - 1], false, kW, kH)
                         : makeSlot(3 + f, suitShort((uint8_t)f));
      lv_obj_set_pos(fo, 4 + (3 + f) * (kW + kGap), 8);
      bindTap(fo, 3, f, 0);
    }

    // 7 Tableau columns
    for (int c = 0; c < 7; ++c) {
      int x = 4 + c * (kW + kGap);
      if (game_.tabCount[c] == 0) {
        lv_obj_t *emp = makeSlot(c, "K");
        lv_obj_set_pos(emp, x, 72);
        bindTap(emp, 4, c, 0);
        continue;
      }
      int step = game_.tabCount[c] > 10 ? 15 : 19;
      for (int i = 0; i < game_.tabCount[c]; ++i) {
        bool down = i < game_.tabFaceUp[c];
        lv_obj_t *card = makePlayingCardObj(table_, game_.tab[c][i], down, kW, kH);
        lv_obj_set_pos(card, x, 72 + i * step);
        if (selKind_ == 2 && selCol_ == c && i >= selCardIdx_) {
          lv_obj_set_style_border_color(card, lv_color_hex(0xFACC15), 0);
          lv_obj_set_style_border_width(card, 3, 0);
        }
        if (!down) bindTap(card, 4, c, i);
      }
    }

    char st[48];
    if (game_.won) {
      snprintf(st, sizeof(st), "YOU WON in %u moves!", (unsigned)game_.moves);
      AudioService::playSequence(SoundId::Success);
    } else {
      snprintf(st, sizeof(st), "Moves: %u  |  Stock: %u", (unsigned)game_.moves, (unsigned)game_.stockCount);
    }
    lv_label_set_text(statusLbl_, st);
  }
};

// ================================================================== 3. CRAZY EIGHTS
class CrazyEightsView : public GameView {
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
    root_ = nullptr;
  }

private:
  lv_obj_t *root_ = nullptr;
  GameHost host_{};
  CrazyEightsGame game_;
  int pendingEight_ = -1;
  lv_obj_t *infoLbl_ = nullptr;
  lv_obj_t *feedLbl_ = nullptr;
  lv_obj_t *centerRow_ = nullptr;
  lv_obj_t *handRow_ = nullptr;
  lv_obj_t *suitOverlay_ = nullptr;
  lv_timer_t *botTimer_ = nullptr;

  struct IdxCtx {
    CrazyEightsView *self;
    int idx;
  };
  IdxCtx handCtx_[32];
  IdxCtx suitCtx_[4];

  void build() {
    if (botTimer_) {
      lv_timer_del(botTimer_);
      botTimer_ = nullptr;
    }
    suitOverlay_ = nullptr;
    lv_obj_clean(root_);
    bool bots[4] = {false, true, true, true};
    game_.reset(4, bots, Kit::randBelow(0xFFFFFFFFu));

    makeGameBar(root_, "Crazy Eights",
                [](void *ud) {
                  auto *s = static_cast<CrazyEightsView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this, "New", [](void *ud) { static_cast<CrazyEightsView *>(ud)->build(); }, this);

    infoLbl_ = Ui::label(root_, "", Theme::small());
    lv_obj_set_width(infoLbl_, 304);
    lv_obj_set_style_text_align(infoLbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(infoLbl_, 8, 44);

    centerRow_ = Ui::row(root_, 14);
    lv_obj_set_size(centerRow_, 304, 108);
    lv_obj_set_pos(centerRow_, 8, 72);
    lv_obj_set_flex_align(centerRow_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    feedLbl_ = Ui::labelWrap(root_, "", Theme::small());
    lv_obj_set_width(feedLbl_, 300);
    lv_obj_set_style_text_align(feedLbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(feedLbl_, 10, 194);

    lv_obj_t *hCap = Ui::label(root_, "Your Hand (tap glowing card or Draw):", Theme::small());
    lv_obj_set_pos(hCap, 10, 238);

    handRow_ = lv_obj_create(root_);
    lv_obj_remove_style_all(handRow_);
    lv_obj_set_size(handRow_, 320, 140);
    lv_obj_set_pos(handRow_, 0, 266);
    lv_obj_set_flex_flow(handRow_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(handRow_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_hor(handRow_, 10, 0);
    lv_obj_set_style_pad_column(handRow_, 8, 0);
    lv_obj_set_scroll_dir(handRow_, LV_DIR_HOR);

    refresh();
  }

  void refresh() {
    char top[64];
    snprintf(top, sizeof(top), "You:%u | Bot2:%u | Bot3:%u | Bot4:%u  (Suit: %s)", (unsigned)game_.handCount[0],
             (unsigned)game_.handCount[1], (unsigned)game_.handCount[2], (unsigned)game_.handCount[3],
             suitName(game_.activeSuit));
    lv_label_set_text(infoLbl_, top);
    lv_label_set_text(feedLbl_, game_.lastAction);

    lv_obj_clean(centerRow_);
    lv_obj_t *drawObj = makePlayingCardObj(centerRow_, {0, 1}, true, 70, 96);
    lv_obj_add_flag(drawObj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        drawObj,
        [](lv_event_t *e) {
          auto *s = static_cast<CrazyEightsView *>(lv_event_get_user_data(e));
          if (s->game_.isOver() || s->game_.turn != 0) return;
          s->game_.drawCard();
          AudioService::playTone(420, 25, 30);
          s->refresh();
          s->scheduleBot();
        },
        LV_EVENT_CLICKED, this);

    makePlayingCardObj(centerRow_, game_.topDiscard(), false, 70, 96);

    lv_obj_clean(handRow_);
    for (int i = 0; i < game_.handCount[0]; ++i) {
      bool playOk = !game_.isOver() && game_.turn == 0 && game_.canPlay(0, i);
      lv_obj_t *c = makePlayingCardObj(handRow_, game_.hands[0][i], false, 56, playOk ? 94 : 80);
      lv_obj_set_style_opa(c, playOk ? LV_OPA_COVER : LV_OPA_50, 0);
      if (playOk) {
        lv_obj_set_style_border_color(c, Theme::pal().accent, 0);
        lv_obj_set_style_border_width(c, 3, 0);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        handCtx_[i] = {this, i};
        lv_obj_add_event_cb(
            c,
            [](lv_event_t *e) {
              auto *cx = static_cast<IdxCtx *>(lv_event_get_user_data(e));
              cx->self->onCardTap(cx->idx);
            },
            LV_EVENT_CLICKED, &handCtx_[i]);
      }
    }
  }

  void onCardTap(int idx) {
    if (game_.isOver() || game_.turn != 0 || !game_.canPlay(0, idx)) return;
    if (game_.hands[0][idx].rank == 8 && game_.handCount[0] > 1) {
      pendingEight_ = idx;
      showSuitPicker();
      return;
    }
    game_.play(idx, game_.activeSuit);
    AudioService::playTone(660, 28, 35);
    refresh();
    if (game_.isOver()) AudioService::playSequence(SoundId::Success);
    else scheduleBot();
  }

  void showSuitPicker() {
    if (suitOverlay_) lv_obj_del(suitOverlay_);
    suitOverlay_ = lv_obj_create(root_);
    lv_obj_remove_style_all(suitOverlay_);
    lv_obj_set_size(suitOverlay_, 320, 432);
    lv_obj_set_style_bg_color(suitOverlay_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(suitOverlay_, LV_OPA_60, 0);
    lv_obj_add_flag(suitOverlay_, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *card = Ui::card(suitOverlay_);
    lv_obj_set_size(card, 260, 168);
    lv_obj_center(card);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(card, 8, 0);
    Ui::label(card, "Crazy 8! Choose Suit:", Theme::text());

    lv_obj_t *r1 = Ui::row(card, 8);
    lv_obj_t *r2 = Ui::row(card, 8);
    for (int s = 0; s < 4; ++s) {
      suitCtx_[s] = {this, s};
      lv_obj_t *b = Ui::button(s < 2 ? r1 : r2, suitName((uint8_t)s), false,
                               [](void *ud) {
                                 auto *cx = static_cast<IdxCtx *>(ud);
                                 CrazyEightsView *self = cx->self;
                                 int ci = self->pendingEight_;
                                 if (self->suitOverlay_) {
                                   lv_obj_del(self->suitOverlay_);
                                   self->suitOverlay_ = nullptr;
                                 }
                                 self->game_.play(ci, (uint8_t)cx->idx);
                                 AudioService::playTone(720, 35, 40);
                                 self->refresh();
                                 if (self->game_.isOver()) AudioService::playSequence(SoundId::Success);
                                 else self->scheduleBot();
                               },
                               &suitCtx_[s]);
      lv_obj_set_size(b, 108, 40);
    }
  }

  void scheduleBot() {
    if (game_.isOver() || game_.turn == 0) return;
    if (botTimer_) lv_timer_del(botTimer_);
    botTimer_ = lv_timer_create(
        [](lv_timer_t *t) {
          auto *s = static_cast<CrazyEightsView *>(t->user_data);
          lv_timer_del(s->botTimer_);
          s->botTimer_ = nullptr;
          s->game_.stepBot();
          AudioService::playTone(480, 22, 25);
          s->refresh();
          if (s->game_.isOver()) AudioService::playSequence(SoundId::Success);
          else if (s->game_.turn != 0) s->scheduleBot();
        },
        620, this);
  }
};

// ================================================================== 4. 5-CARD DRAW POKER
class VideoPokerView : public GameView {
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
  VideoPokerGame game_;
  lv_obj_t *chipsLbl_ = nullptr;
  lv_obj_t *handLbl_ = nullptr;
  lv_obj_t *cardsRow_ = nullptr;
  lv_obj_t *ctaBtn_ = nullptr;

  struct IdxCtx {
    VideoPokerView *self;
    int idx;
  };
  IdxCtx ctx_[5];

  void build() {
    lv_obj_clean(root_);
    game_.init(Kit::randBelow(0xFFFFFFFFu));

    makeGameBar(root_, "5-Card Poker",
                [](void *ud) {
                  auto *s = static_cast<VideoPokerView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this, "Reset", [](void *ud) { static_cast<VideoPokerView *>(ud)->build(); }, this);

    lv_obj_t *pay = Ui::card(root_);
    lv_obj_set_size(pay, 304, 104);
    lv_obj_set_pos(pay, 8, 44);
    Ui::labelWrap(pay,
                  "Royal Flush 250x | Str.Flush 50x | 4-Kind 25x\n"
                  "Full House 9x | Flush 6x | Straight 4x\n"
                  "3-Kind 3x | Two Pair 2x | Jacks+ 1x",
                  Theme::small());

    chipsLbl_ = Ui::label(root_, "", Theme::text());
    lv_obj_set_pos(chipsLbl_, 14, 158);

    cardsRow_ = Ui::row(root_, 6);
    lv_obj_set_size(cardsRow_, 304, 114);
    lv_obj_set_pos(cardsRow_, 8, 190);
    lv_obj_set_flex_align(cardsRow_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);

    handLbl_ = Ui::label(root_, "", Theme::text());
    lv_obj_set_width(handLbl_, 300);
    lv_obj_set_style_text_align(handLbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(handLbl_, 10, 322);

    ctaBtn_ = Ui::button(root_, "DEAL ($10)", true,
                         [](void *ud) {
                           auto *s = static_cast<VideoPokerView *>(ud);
                           if (s->game_.phase == PokerPhase::Ready) {
                             s->game_.deal();
                             AudioService::playTone(520, 30, 35);
                           } else {
                             int32_t payOut = s->game_.draw();
                             AudioService::playSequence(payOut > 0 ? SoundId::Success : SoundId::Error);
                           }
                           s->refresh();
                         },
                         this);
    lv_obj_set_size(ctaBtn_, 304, 48);
    lv_obj_set_pos(ctaBtn_, 8, 370);

    refresh();
  }

  void refresh() {
    char ch[40];
    snprintf(ch, sizeof(ch), "Chips: $%ld   |   Bet: $%ld", (long)game_.chips, (long)game_.bet);
    lv_label_set_text(chipsLbl_, ch);
    lv_label_set_text(handLbl_, game_.lastHand);
    Ui::setButtonText(ctaBtn_, game_.phase == PokerPhase::Ready ? "DEAL ($10)" : "DRAW CARDS");

    lv_obj_clean(cardsRow_);
    for (int i = 0; i < 5; ++i) {
      lv_obj_t *col = Ui::plain(cardsRow_);
      lv_obj_set_size(col, 55, 110);
      if (game_.hold[i]) {
        lv_obj_t *hl = lv_label_create(col);
        lv_obj_set_style_text_font(hl, Theme::font12(), 0);
        lv_obj_set_style_text_color(hl, Theme::pal().accent, 0);
        lv_label_set_text(hl, "HOLD");
        lv_obj_align(hl, LV_ALIGN_TOP_MID, 0, 0);
      }
      lv_obj_t *c = makePlayingCardObj(col, game_.hand[i], false, 54, 84);
      lv_obj_align(c, LV_ALIGN_BOTTOM_MID, 0, game_.hold[i] ? -6 : 0);
      if (game_.hold[i]) {
        lv_obj_set_style_border_color(c, Theme::pal().accent, 0);
        lv_obj_set_style_border_width(c, 3, 0);
      }
      if (game_.phase == PokerPhase::Drawn) {
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        ctx_[i] = {this, i};
        lv_obj_add_event_cb(
            c,
            [](lv_event_t *e) {
              auto *cx = static_cast<IdxCtx *>(lv_event_get_user_data(e));
              cx->self->game_.toggleHold(cx->idx);
              AudioService::playTone(620, 20, 25);
              cx->self->refresh();
            },
            LV_EVENT_CLICKED, &ctx_[i]);
      }
    }
  }
};

// ================================================================== 5. WAR
class WarView : public GameView {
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
  WarGame game_;
  lv_obj_t *scoreLbl_ = nullptr;
  lv_obj_t *arena_ = nullptr;
  lv_obj_t *statusLbl_ = nullptr;
  lv_obj_t *flipBtn_ = nullptr;

  void build() {
    lv_obj_clean(root_);
    game_.reset(Kit::randBelow(0xFFFFFFFFu));

    makeGameBar(root_, "War (Card Battle)",
                [](void *ud) {
                  auto *s = static_cast<WarView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this, "New", [](void *ud) { static_cast<WarView *>(ud)->build(); }, this);

    scoreLbl_ = Ui::label(root_, "", Theme::title());
    lv_obj_set_width(scoreLbl_, 300);
    lv_obj_set_style_text_align(scoreLbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(scoreLbl_, 10, 56);

    arena_ = Ui::row(root_, 28);
    lv_obj_set_size(arena_, 304, 140);
    lv_obj_set_pos(arena_, 8, 108);
    lv_obj_set_flex_align(arena_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    statusLbl_ = Ui::labelWrap(root_, "", Theme::text());
    lv_obj_set_width(statusLbl_, 300);
    lv_obj_set_style_text_align(statusLbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(statusLbl_, 10, 272);

    flipBtn_ = Ui::button(root_, "FLIP BATTLE!", true,
                          [](void *ud) {
                            auto *s = static_cast<WarView *>(ud);
                            if (s->game_.isOver()) s->game_.reset(Kit::randBelow(0xFFFFFFFFu));
                            else {
                              s->game_.flipRound();
                              AudioService::playTone(s->game_.lastWasWar ? 860 : 540, 35, 40);
                            }
                            s->refresh();
                          },
                          this);
    lv_obj_set_size(flipBtn_, 280, 52);
    lv_obj_set_pos(flipBtn_, 20, 352);
    refresh();
  }

  void refresh() {
    char sc[40];
    snprintf(sc, sizeof(sc), "You: %u   vs   CPU: %u", (unsigned)game_.n1, (unsigned)game_.n2);
    lv_label_set_text(scoreLbl_, sc);
    lv_label_set_text(statusLbl_, game_.status);
    Ui::setButtonText(flipBtn_, game_.isOver() ? "NEW WAR" : "FLIP BATTLE!");

    lv_obj_clean(arena_);
    makePlayingCardObj(arena_, game_.last1, !game_.hasCards, 90, 126);
    Ui::label(arena_, "VS", Theme::title());
    makePlayingCardObj(arena_, game_.last2, !game_.hasCards, 90, 126);
  }
};

// ================================================================== 6. HIGHER OR LOWER
class HiLoView : public GameView {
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
  HiLoGame game_;
  lv_obj_t *scoreLbl_ = nullptr;
  lv_obj_t *cardRow_ = nullptr;
  lv_obj_t *statusLbl_ = nullptr;
  lv_obj_t *btnRow_ = nullptr;

  void build() {
    lv_obj_clean(root_);
    game_.reset(Kit::randBelow(0xFFFFFFFFu));

    makeGameBar(root_, "Higher or Lower",
                [](void *ud) {
                  auto *s = static_cast<HiLoView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this, "New", [](void *ud) { static_cast<HiLoView *>(ud)->resetRound(); }, this);

    scoreLbl_ = Ui::label(root_, "", Theme::title());
    lv_obj_set_width(scoreLbl_, 300);
    lv_obj_set_style_text_align(scoreLbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(scoreLbl_, 10, 56);

    cardRow_ = Ui::row(root_, 20);
    lv_obj_set_size(cardRow_, 304, 140);
    lv_obj_set_pos(cardRow_, 8, 108);
    lv_obj_set_flex_align(cardRow_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    statusLbl_ = Ui::labelWrap(root_, "", Theme::text());
    lv_obj_set_width(statusLbl_, 300);
    lv_obj_set_style_text_align(statusLbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(statusLbl_, 10, 270);

    btnRow_ = Ui::row(root_, 10);
    lv_obj_set_size(btnRow_, 300, 54);
    lv_obj_set_pos(btnRow_, 10, 352);
    refresh();
  }

  void resetRound() {
    int best = game_.bestStreak;
    game_.reset(Kit::randBelow(0xFFFFFFFFu));
    game_.bestStreak = best;
    refresh();
  }

  void refresh() {
    char sc[48];
    snprintf(sc, sizeof(sc), "Streak: %d   |   Best: %d", game_.streak, game_.bestStreak);
    lv_label_set_text(scoreLbl_, sc);
    lv_label_set_text(statusLbl_, game_.status);

    lv_obj_clean(cardRow_);
    if (game_.hasPrev) {
      lv_obj_t *prev = makePlayingCardObj(cardRow_, game_.previous, false, 72, 100);
      lv_obj_set_style_opa(prev, LV_OPA_60, 0);
    }
    makePlayingCardObj(cardRow_, game_.current, false, 96, 132);

    lv_obj_clean(btnRow_);
    if (game_.over) {
      lv_obj_t *ag = Ui::button(btnRow_, "Play Again", true,
                                [](void *ud) { static_cast<HiLoView *>(ud)->resetRound(); }, this);
      lv_obj_set_flex_grow(ag, 1);
      lv_obj_set_height(ag, 50);
    } else {
      lv_obj_t *lo = Ui::button(btnRow_, "LOWER", false,
                                [](void *ud) {
                                  auto *s = static_cast<HiLoView *>(ud);
                                  bool ok = s->game_.guess(false);
                                  AudioService::playTone(ok ? 680 : 200, 40, 40);
                                  s->refresh();
                                },
                                this);
      lv_obj_t *hi = Ui::button(btnRow_, "HIGHER", true,
                                [](void *ud) {
                                  auto *s = static_cast<HiLoView *>(ud);
                                  bool ok = s->game_.guess(true);
                                  AudioService::playTone(ok ? 780 : 200, 40, 40);
                                  s->refresh();
                                },
                                this);
      lv_obj_set_flex_grow(lo, 1);
      lv_obj_set_flex_grow(hi, 1);
      lv_obj_set_height(lo, 50);
      lv_obj_set_height(hi, 50);
    }
  }
};

// ================================================================== 7. PEG SOLITAIRE
class PegSolitaireView : public GameView {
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
  PegSolitaireGame game_;
  int selR_ = -1, selC_ = -1;
  lv_obj_t *statusLbl_ = nullptr;
  lv_obj_t *holes_[7][7] = {{nullptr}};

  struct CellCtx {
    PegSolitaireView *self;
    int r, c;
  };
  CellCtx ctx_[7][7];

  void build() {
    lv_obj_clean(root_);
    game_.reset();
    selR_ = selC_ = -1;

    makeGameBar(root_, "Peg Solitaire",
                [](void *ud) {
                  auto *s = static_cast<PegSolitaireView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this, "New", [](void *ud) { static_cast<PegSolitaireView *>(ud)->build(); }, this);

    statusLbl_ = Ui::label(root_, "", Theme::text());
    lv_obj_set_width(statusLbl_, 300);
    lv_obj_set_style_text_align(statusLbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(statusLbl_, 10, 46);

    constexpr int kStep = 40;
    constexpr int kBoard = kStep * 7; // 280
    lv_obj_t *board = lv_obj_create(root_);
    lv_obj_remove_style_all(board);
    lv_obj_set_size(board, kBoard, kBoard);
    lv_obj_set_pos(board, (320 - kBoard) / 2, 86);
    lv_obj_set_style_bg_color(board, lv_color_hex(0x7C4D2B), 0);
    lv_obj_set_style_bg_opa(board, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(board, 24, 0);
    lv_obj_clear_flag(board, LV_OBJ_FLAG_SCROLLABLE);

    for (int r = 0; r < 7; ++r) {
      for (int c = 0; c < 7; ++c) {
        holes_[r][c] = nullptr;
        if (game_.cell[r][c] < 0) continue;
        lv_obj_t *h = lv_obj_create(board);
        lv_obj_remove_style_all(h);
        lv_obj_set_size(h, 30, 30);
        lv_obj_set_pos(h, c * kStep + 5, r * kStep + 5);
        lv_obj_set_style_radius(h, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(h, LV_OPA_COVER, 0);
        lv_obj_add_flag(h, LV_OBJ_FLAG_CLICKABLE);
        ctx_[r][c] = {this, r, c};
        lv_obj_add_event_cb(
            h,
            [](lv_event_t *e) {
              auto *cx = static_cast<CellCtx *>(lv_event_get_user_data(e));
              cx->self->onTap(cx->r, cx->c);
            },
            LV_EVENT_CLICKED, &ctx_[r][c]);
        holes_[r][c] = h;
      }
    }

    lv_obj_t *hint = Ui::label(root_, "Jump pegs over neighbors until only 1 remains!", Theme::small());
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -16);
    refresh();
  }

  void onTap(int r, int c) {
    if (game_.over) return;
    if (selR_ >= 0 && game_.canJump(selR_, selC_, r, c)) {
      game_.jump(selR_, selC_, r, c);
      selR_ = selC_ = -1;
      AudioService::playTone(620, 28, 35);
      refresh();
      if (game_.won) AudioService::playSequence(SoundId::Success);
      return;
    }
    if (game_.cell[r][c] == 1) {
      selR_ = r;
      selC_ = c;
      refresh();
    }
  }

  void refresh() {
    char st[48];
    if (game_.won) strlcpy(st, "PERFECT! Only 1 peg left!", sizeof(st));
    else if (game_.over) snprintf(st, sizeof(st), "No moves left (%d pegs remaining)", (int)game_.pegsLeft);
    else snprintf(st, sizeof(st), "Pegs Remaining: %d", (int)game_.pegsLeft);
    lv_label_set_text(statusLbl_, st);

    for (int r = 0; r < 7; ++r) {
      for (int c = 0; c < 7; ++c) {
        if (!holes_[r][c]) continue;
        int8_t v = game_.cell[r][c];
        bool isDest = (selR_ >= 0 && game_.canJump(selR_, selC_, r, c));
        if (v == 1) {
          lv_obj_set_style_bg_color(holes_[r][c], (r == selR_ && c == selC_) ? lv_color_hex(0xFACC15) : lv_color_hex(0xF8FAFC),
                                    0);
          lv_obj_set_style_border_color(holes_[r][c], lv_color_hex(0x334155), 0);
          lv_obj_set_style_border_width(holes_[r][c], 2, 0);
        } else {
          lv_obj_set_style_bg_color(holes_[r][c], isDest ? lv_color_hex(0x4ADE80) : lv_color_hex(0x4A2E1A), 0);
          lv_obj_set_style_border_width(holes_[r][c], isDest ? 2 : 0, 0);
          lv_obj_set_style_border_color(holes_[r][c], lv_color_white(), 0);
        }
      }
    }
  }
};

// ================================================================== 8. LIGHTS OUT
class LightsOutView : public GameView {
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
  LightsOutGame game_;
  uint8_t level_ = 1;
  lv_obj_t *statusLbl_ = nullptr;
  lv_obj_t *tiles_[5][5] = {{nullptr}};

  struct CellCtx {
    LightsOutView *self;
    int r, c;
  };
  CellCtx ctx_[5][5];

  void build() {
    lv_obj_clean(root_);
    game_.reset(level_, Kit::randBelow(0xFFFFFFFFu));

    makeGameBar(root_, "Lights Out",
                [](void *ud) {
                  auto *s = static_cast<LightsOutView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this, "New",
                [](void *ud) {
                  auto *s = static_cast<LightsOutView *>(ud);
                  s->game_.reset(s->level_, Kit::randBelow(0xFFFFFFFFu));
                  s->refresh();
                },
                this);

    statusLbl_ = Ui::label(root_, "", Theme::text());
    lv_obj_set_width(statusLbl_, 300);
    lv_obj_set_style_text_align(statusLbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(statusLbl_, 10, 48);

    constexpr int kSz = 52, kGap = 6;
    constexpr int kBoard = kSz * 5 + kGap * 4; // 284
    lv_obj_t *board = Ui::plain(root_);
    lv_obj_set_size(board, kBoard, kBoard);
    lv_obj_set_pos(board, (320 - kBoard) / 2, 86);

    for (int r = 0; r < 5; ++r) {
      for (int c = 0; c < 5; ++c) {
        lv_obj_t *t = lv_obj_create(board);
        lv_obj_remove_style_all(t);
        lv_obj_set_size(t, kSz, kSz);
        lv_obj_set_pos(t, c * (kSz + kGap), r * (kSz + kGap));
        lv_obj_set_style_radius(t, 10, 0);
        lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
        lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
        ctx_[r][c] = {this, r, c};
        lv_obj_add_event_cb(
            t,
            [](lv_event_t *e) {
              auto *cx = static_cast<CellCtx *>(lv_event_get_user_data(e));
              LightsOutView *s = cx->self;
              s->game_.press(cx->r, cx->c);
              AudioService::playTone(540, 25, 30);
              if (s->game_.solved) {
                AudioService::playSequence(SoundId::Success);
                ++s->level_;
                s->game_.reset(s->level_, Kit::randBelow(0xFFFFFFFFu));
              }
              s->refresh();
            },
            LV_EVENT_CLICKED, &ctx_[r][c]);
        tiles_[r][c] = t;
      }
    }

    lv_obj_t *hint = Ui::label(root_, "Tap a light to toggle it and its 4 neighbors off", Theme::small());
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -16);
    refresh();
  }

  void refresh() {
    char st[48];
    snprintf(st, sizeof(st), "Level %u   |   Moves: %u", (unsigned)level_, (unsigned)game_.moves);
    lv_label_set_text(statusLbl_, st);
    for (int r = 0; r < 5; ++r) {
      for (int c = 0; c < 5; ++c) {
        bool on = game_.cell[r][c] != 0;
        lv_obj_set_style_bg_color(tiles_[r][c], on ? lv_color_hex(0xFACC15) : Theme::pal().tile, 0);
        lv_obj_set_style_border_color(tiles_[r][c], on ? lv_color_hex(0xFEF08A) : Theme::pal().divider, 0);
        lv_obj_set_style_border_width(tiles_[r][c], 2, 0);
      }
    }
  }
};

// ================================================================== 9. MASTERMIND
class MastermindView : public GameView {
public:
  void mount(lv_obj_t *root, GameHost host) override {
    root_ = root;
    host_ = host;
    build();
  }
  void unmount() override { root_ = nullptr; }

private:
  static constexpr uint32_t kPegHex[6] = {0xEF4444, 0x3B82F6, 0x22C55E, 0xFACC15, 0xA855F7, 0xF97316};

  lv_obj_t *root_ = nullptr;
  GameHost host_{};
  MastermindGame game_;
  uint8_t cur_[4] = {0, 1, 2, 3};
  lv_obj_t *statusLbl_ = nullptr;
  lv_obj_t *histBox_ = nullptr;
  lv_obj_t *curBtns_[4] = {nullptr};

  struct IdxCtx {
    MastermindView *self;
    int idx;
  };
  IdxCtx slotCtx_[4];

  void build() {
    lv_obj_clean(root_);
    game_.reset(Kit::randBelow(0xFFFFFFFFu));
    cur_[0] = 0;
    cur_[1] = 1;
    cur_[2] = 2;
    cur_[3] = 3;

    makeGameBar(root_, "Mastermind",
                [](void *ud) {
                  auto *s = static_cast<MastermindView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this, "New", [](void *ud) { static_cast<MastermindView *>(ud)->build(); }, this);

    statusLbl_ = Ui::label(root_, "Crack the 4-color code (tap pegs to cycle)", Theme::small());
    lv_obj_set_width(statusLbl_, 304);
    lv_obj_set_style_text_align(statusLbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(statusLbl_, 8, 42);

    histBox_ = Ui::column(root_, 4);
    lv_obj_set_size(histBox_, 304, 286);
    lv_obj_set_pos(histBox_, 8, 64);
    lv_obj_set_style_pad_all(histBox_, 6, 0);

    // Bottom guess bar (y=356..424)
    lv_obj_t *bar = Ui::row(root_, 8);
    lv_obj_set_size(bar, 304, 58);
    lv_obj_set_pos(bar, 8, 362);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    for (int i = 0; i < 4; ++i) {
      lv_obj_t *b = lv_obj_create(bar);
      lv_obj_remove_style_all(b);
      lv_obj_set_size(b, 44, 44);
      lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
      lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
      lv_obj_set_style_border_color(b, lv_color_white(), 0);
      lv_obj_set_style_border_width(b, 2, 0);
      lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
      slotCtx_[i] = {this, i};
      lv_obj_add_event_cb(
          b,
          [](lv_event_t *e) {
            auto *cx = static_cast<IdxCtx *>(lv_event_get_user_data(e));
            MastermindView *s = cx->self;
            if (s->game_.isOver()) return;
            s->cur_[cx->idx] = (uint8_t)((s->cur_[cx->idx] + 1) % MastermindGame::kColors);
            AudioService::playTone(460 + (uint16_t)(s->cur_[cx->idx] * 40), 20, 25);
            s->refresh();
          },
          LV_EVENT_CLICKED, &slotCtx_[i]);
      curBtns_[i] = b;
    }

    lv_obj_t *chk = Ui::button(bar, "Check", true,
                               [](void *ud) {
                                 auto *s = static_cast<MastermindView *>(ud);
                                 if (s->game_.isOver()) {
                                   s->build();
                                   return;
                                 }
                                 s->game_.submit(s->cur_);
                                 AudioService::playTone(620, 30, 35);
                                 if (s->game_.status == 1) AudioService::playSequence(SoundId::Success);
                                 else if (s->game_.status == -1) AudioService::playSequence(SoundId::Error);
                                 s->refresh();
                               },
                               this);
    lv_obj_set_size(chk, 86, 44);
    refresh();
  }

  void refresh() {
    for (int i = 0; i < 4; ++i) lv_obj_set_style_bg_color(curBtns_[i], lv_color_hex(kPegHex[cur_[i]]), 0);

    if (game_.status == 1) lv_label_set_text(statusLbl_, "CRACKED IT! Tap Check for new code!");
    else if (game_.status == -1) lv_label_set_text(statusLbl_, "Out of tries! Secret shown at bottom.");
    else {
      char st[48];
      snprintf(st, sizeof(st), "Try %d/%d - Exact(Grn) / Misplaced(Wht)", (int)game_.row + 1, MastermindGame::kMaxRows);
      lv_label_set_text(statusLbl_, st);
    }

    lv_obj_clean(histBox_);
    for (int r = 0; r < game_.row; ++r) {
      lv_obj_t *row = Ui::row(histBox_, 8);
      lv_obj_set_size(row, 290, 30);
      lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

      lv_obj_t *pegs = Ui::row(row, 8);
      for (int c = 0; c < 4; ++c) {
        lv_obj_t *p = lv_obj_create(pegs);
        lv_obj_remove_style_all(p);
        lv_obj_set_size(p, 24, 24);
        lv_obj_set_style_radius(p, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(p, lv_color_hex(kPegHex[game_.guess[r][c]]), 0);
        lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
      }

      char fb[24];
      snprintf(fb, sizeof(fb), "Exact:%u  Near:%u", (unsigned)game_.exact[r], (unsigned)game_.partial[r]);
      Ui::label(row, fb, Theme::small());
    }

    if (game_.status == -1) {
      lv_obj_t *sr = Ui::row(histBox_, 8);
      Ui::label(sr, "Secret:", Theme::small());
      for (int c = 0; c < 4; ++c) {
        lv_obj_t *p = lv_obj_create(sr);
        lv_obj_remove_style_all(p);
        lv_obj_set_size(p, 22, 22);
        lv_obj_set_style_radius(p, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(p, lv_color_hex(kPegHex[game_.secret[c]]), 0);
        lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
      }
    }
  }
};

} // namespace

GameView *createBlackjackView() { return new (std::nothrow) BlackjackView(); }
GameView *createSolitaireView() { return new (std::nothrow) SolitaireView(); }
GameView *createCrazyEightsView() { return new (std::nothrow) CrazyEightsView(); }
GameView *createVideoPokerView() { return new (std::nothrow) VideoPokerView(); }
GameView *createWarView() { return new (std::nothrow) WarView(); }
GameView *createHiLoView() { return new (std::nothrow) HiLoView(); }
GameView *createPegSolitaireView() { return new (std::nothrow) PegSolitaireView(); }
GameView *createLightsOutView() { return new (std::nothrow) LightsOutView(); }
GameView *createMastermindView() { return new (std::nothrow) MastermindView(); }

} // namespace gamesui
