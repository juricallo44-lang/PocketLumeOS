#include "GameView.h"

#include <new>
#include <stdio.h>
#include <string.h>

#include "AppKit.h"
#include "AudioService.h"
#include "Theme.h"
#include "Widgets.h"
#include "os_logic/unonomercy.h"

namespace gamesui {
namespace {

using namespace oslogic;

lv_color_t unoLvColor(uint8_t col) {
  switch (col) {
  case UNO_RED: return lv_color_hex(0xD92B2B);
  case UNO_YELLOW: return lv_color_hex(0xDFA80E);
  case UNO_GREEN: return lv_color_hex(0x259A46);
  case UNO_BLUE: return lv_color_hex(0x246FD6);
  default: return lv_color_hex(0x22262E);
  }
}

const char *unoCardSubtitle(uint8_t kind) {
  switch (kind) {
  case UK_0: return "ROTATE";
  case UK_7: return "SWAP";
  case UK_SKIP: return "SKIP";
  case UK_REVERSE: return "REV";
  case UK_DRAW2: return "STACK";
  case UK_DRAW4: return "STACK";
  case UK_SKIP_ALL: return "AGAIN";
  case UK_DISCARD_ALL: return "COLOR";
  case UK_WILD_ROULETTE: return "WILD";
  case UK_WILD_REV_DRAW4: return "WILD";
  case UK_WILD_DRAW6: return "WILD";
  case UK_WILD_DRAW10: return "MERCY";
  default: return "";
  }
}

class UnoView : public GameView {
public:
  void mount(lv_obj_t *root, GameHost host) override {
    root_ = root;
    host_ = host;
    showSetup();
  }

  void unmount() override {
    stopBotTimer();
    root_ = nullptr;
  }

  void onPause() override {
    if (botTimer_) lv_timer_pause(botTimer_);
  }

  void onResume() override {
    if (botTimer_) lv_timer_resume(botTimer_);
  }

  bool onBack() override {
    if (overlay_) {
      closeOverlay();
      return true;
    }
    if (inGame_) {
      showSetup();
      return true;
    }
    return false;
  }

private:
  lv_obj_t *root_ = nullptr;
  GameHost host_{};

  int players_ = 4;
  bool passAndPlay_ = false;
  bool inGame_ = false;
  bool waitingReveal_ = false;
  UnoNoMercyGame game_;

  int pendingCardIdx_ = -1;
  bool roulettePrompt_ = false;

  lv_obj_t *pBtns_[3] = {nullptr};
  lv_obj_t *mBtns_[2] = {nullptr};

  lv_obj_t *seatCards_[4] = {nullptr};
  lv_obj_t *seatLbls_[4] = {nullptr};
  lv_obj_t *drawBtn_ = nullptr;
  lv_obj_t *drawLbl_ = nullptr;
  lv_obj_t *discardCard_ = nullptr;
  lv_obj_t *discardLbl_ = nullptr;
  lv_obj_t *discardSub_ = nullptr;
  lv_obj_t *colorDot_ = nullptr;
  lv_obj_t *infoLbl_ = nullptr;
  lv_obj_t *feedLbl_ = nullptr;
  lv_obj_t *handTitle_ = nullptr;
  lv_obj_t *handTray_ = nullptr;
  lv_obj_t *overlay_ = nullptr;

  lv_timer_t *botTimer_ = nullptr;

  struct IdxCtx {
    UnoView *self;
    int idx;
  };
  IdxCtx setupPCtx_[3];
  IdxCtx setupMCtx_[2];
  IdxCtx handCtx_[kUnoMaxHand];
  IdxCtx modalCtx_[4];

  void stopBotTimer() {
    if (botTimer_) {
      lv_timer_del(botTimer_);
      botTimer_ = nullptr;
    }
  }

  void closeOverlay() {
    if (overlay_) {
      lv_obj_del(overlay_);
      overlay_ = nullptr;
    }
    pendingCardIdx_ = -1;
    roulettePrompt_ = false;
  }

  void showSetup() {
    stopBotTimer();
    inGame_ = false;
    overlay_ = nullptr;
    Ui::closeAllModals();
    lv_obj_clean(root_);

    makeGameBar(root_, "UNO No Mercy",
                [](void *ud) {
                  auto *s = static_cast<UnoView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this);

    lv_obj_t *body = Ui::column(root_, 10);
    lv_obj_set_size(body, 320, 432 - 36);
    lv_obj_set_pos(body, 0, 36);
    lv_obj_set_style_pad_all(body, 12, 0);

    Ui::sectionTitle(body, "PLAYERS");
    lv_obj_t *pRow = Ui::row(body, 8);
    lv_obj_set_width(pRow, lv_pct(100));
    const char *pNames[3] = {"2 Players", "3 Players", "4 Players"};
    for (int i = 0; i < 3; ++i) {
      setupPCtx_[i] = {this, i + 2};
      pBtns_[i] = Ui::button(pRow, pNames[i], players_ == i + 2,
                             [](void *ud) {
                               auto *c = static_cast<IdxCtx *>(ud);
                               c->self->players_ = c->idx;
                               for (int k = 0; k < 3; ++k)
                                 if (c->self->pBtns_[k]) Ui::styleAsAccent(c->self->pBtns_[k], c->self->players_ == k + 2);
                             },
                             &setupPCtx_[i]);
      lv_obj_set_flex_grow(pBtns_[i], 1);
      lv_obj_set_height(pBtns_[i], 38);
      lv_obj_set_style_pad_hor(pBtns_[i], 4, 0);
    }

    Ui::sectionTitle(body, "MODE");
    lv_obj_t *mRow = Ui::row(body, 8);
    lv_obj_set_width(mRow, lv_pct(100));
    const char *mNames[2] = {"Solo vs Bots", "Pass & Play"};
    for (int i = 0; i < 2; ++i) {
      setupMCtx_[i] = {this, i};
      mBtns_[i] = Ui::button(mRow, mNames[i], (i == 1) == passAndPlay_,
                             [](void *ud) {
                               auto *c = static_cast<IdxCtx *>(ud);
                               c->self->passAndPlay_ = (c->idx == 1);
                               for (int k = 0; k < 2; ++k)
                                 if (c->self->mBtns_[k])
                                   Ui::styleAsAccent(c->self->mBtns_[k], (k == 1) == c->self->passAndPlay_);
                             },
                             &setupMCtx_[i]);
      lv_obj_set_flex_grow(mBtns_[i], 1);
      lv_obj_set_height(mBtns_[i], 38);
    }

    lv_obj_t *rules = Ui::card(body);
    lv_obj_set_width(rules, lv_pct(100));
    lv_obj_set_flex_flow(rules, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(rules, 4, 0);
    Ui::label(rules, "No Mercy Rules", Theme::text());
    Ui::labelWrap(rules,
                  "- Stack +2, +4, +6, +10 (>= last card)\n"
                  "- Wild Color Roulette: flip until color matches\n"
                  "- Skip Everyone & Discard All of Color\n"
                  "- 7 = Swap hands  |  0 = Rotate all hands\n"
                  "- Mercy Rule: 25 cards = KNOCKED OUT!",
                  Theme::small());

    lv_obj_t *deal = Ui::button(body, "Deal Cards", true,
                                [](void *ud) { static_cast<UnoView *>(ud)->startGame(); }, this);
    lv_obj_set_width(deal, lv_pct(100));
    lv_obj_set_height(deal, 44);
  }

  void startGame() {
    stopBotTimer();
    closeOverlay();
    Ui::closeAllModals();
    lv_obj_clean(root_);

    bool bots[4] = {false, !passAndPlay_, !passAndPlay_, !passAndPlay_};
    game_.reset(players_, bots, Kit::randBelow(0xFFFFFFFFu));
    inGame_ = true;
    waitingReveal_ = false;

    makeGameBar(root_, "UNO No Mercy",
                [](void *ud) { static_cast<UnoView *>(ud)->showSetup(); }, this, "New",
                [](void *ud) { static_cast<UnoView *>(ud)->startGame(); }, this);

    // Seat strip (y=40, h=48)
    lv_obj_t *seats = Ui::row(root_, 6);
    lv_obj_set_size(seats, 304, 48);
    lv_obj_set_pos(seats, 8, 40);
    for (int i = 0; i < 4; ++i) {
      seatCards_[i] = nullptr;
      seatLbls_[i] = nullptr;
      if (i >= players_) continue;
      lv_obj_t *sc = lv_obj_create(seats);
      lv_obj_remove_style_all(sc);
      lv_obj_add_style(sc, Theme::tile(), 0);
      lv_obj_set_style_radius(sc, 10, 0);
      lv_obj_set_height(sc, 46);
      lv_obj_set_flex_grow(sc, 1);
      lv_obj_clear_flag(sc, LV_OBJ_FLAG_SCROLLABLE);

      lv_obj_t *l = lv_label_create(sc);
      lv_obj_add_style(l, Theme::small(), 0);
      lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
      lv_obj_center(l);
      seatCards_[i] = sc;
      seatLbls_[i] = l;
    }

    // Table center (y=94, h=110)
    lv_obj_t *table = Ui::plain(root_);
    lv_obj_set_size(table, 304, 110);
    lv_obj_set_pos(table, 8, 94);

    // Draw deck button (left)
    drawBtn_ = lv_obj_create(table);
    lv_obj_remove_style_all(drawBtn_);
    lv_obj_set_size(drawBtn_, 84, 104);
    lv_obj_set_pos(drawBtn_, 0, 3);
    lv_obj_set_style_radius(drawBtn_, 12, 0);
    lv_obj_set_style_bg_opa(drawBtn_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(drawBtn_, lv_color_white(), 0);
    lv_obj_set_style_border_width(drawBtn_, 2, 0);
    lv_obj_add_flag(drawBtn_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(drawBtn_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(
        drawBtn_, [](lv_event_t *e) { static_cast<UnoView *>(lv_event_get_user_data(e))->onDrawTap(); },
        LV_EVENT_CLICKED, this);

    drawLbl_ = lv_label_create(drawBtn_);
    lv_obj_set_style_text_font(drawLbl_, Theme::font14(), 0);
    lv_obj_set_style_text_color(drawLbl_, lv_color_white(), 0);
    lv_obj_set_style_text_align(drawLbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(drawLbl_);

    // Top discard card (center)
    discardCard_ = lv_obj_create(table);
    lv_obj_remove_style_all(discardCard_);
    lv_obj_set_size(discardCard_, 82, 104);
    lv_obj_set_pos(discardCard_, 106, 3);
    lv_obj_set_style_radius(discardCard_, 12, 0);
    lv_obj_set_style_bg_opa(discardCard_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(discardCard_, lv_color_white(), 0);
    lv_obj_set_style_border_width(discardCard_, 3, 0);
    lv_obj_clear_flag(discardCard_, LV_OBJ_FLAG_SCROLLABLE);

    discardLbl_ = lv_label_create(discardCard_);
    lv_obj_set_style_text_font(discardLbl_, Theme::font20(), 0);
    lv_obj_set_style_text_color(discardLbl_, lv_color_white(), 0);
    lv_obj_align(discardLbl_, LV_ALIGN_CENTER, 0, -8);

    discardSub_ = lv_label_create(discardCard_);
    lv_obj_set_style_text_font(discardSub_, Theme::font12(), 0);
    lv_obj_set_style_text_color(discardSub_, lv_color_white(), 0);
    lv_obj_align(discardSub_, LV_ALIGN_BOTTOM_MID, 0, -8);

    // Status panel (right)
    lv_obj_t *infoBox = lv_obj_create(table);
    lv_obj_remove_style_all(infoBox);
    lv_obj_add_style(infoBox, Theme::tile(), 0);
    lv_obj_set_style_radius(infoBox, 12, 0);
    lv_obj_set_size(infoBox, 104, 104);
    lv_obj_set_pos(infoBox, 200, 3);
    lv_obj_clear_flag(infoBox, LV_OBJ_FLAG_SCROLLABLE);

    colorDot_ = lv_obj_create(infoBox);
    lv_obj_remove_style_all(colorDot_);
    lv_obj_set_size(colorDot_, 28, 28);
    lv_obj_set_style_radius(colorDot_, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(colorDot_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(colorDot_, lv_color_white(), 0);
    lv_obj_set_style_border_width(colorDot_, 2, 0);
    lv_obj_align(colorDot_, LV_ALIGN_TOP_MID, 0, 10);

    infoLbl_ = lv_label_create(infoBox);
    lv_obj_add_style(infoLbl_, Theme::small(), 0);
    lv_obj_set_width(infoLbl_, 96);
    lv_obj_set_style_text_align(infoLbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(infoLbl_, LV_ALIGN_BOTTOM_MID, 0, -8);

    // Feed banner (y=210, h=36)
    lv_obj_t *feedBox = lv_obj_create(root_);
    lv_obj_remove_style_all(feedBox);
    lv_obj_add_style(feedBox, Theme::tile(), 0);
    lv_obj_set_style_radius(feedBox, 10, 0);
    lv_obj_set_size(feedBox, 304, 36);
    lv_obj_set_pos(feedBox, 8, 210);
    lv_obj_clear_flag(feedBox, LV_OBJ_FLAG_SCROLLABLE);

    feedLbl_ = lv_label_create(feedBox);
    lv_obj_add_style(feedLbl_, Theme::small(), 0);
    lv_obj_set_width(feedLbl_, 290);
    lv_label_set_long_mode(feedLbl_, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(feedLbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(feedLbl_);

    // Hand label (y=252)
    handTitle_ = lv_label_create(root_);
    lv_obj_add_style(handTitle_, Theme::text(), 0);
    lv_obj_set_style_text_font(handTitle_, Theme::font14(), 0);
    lv_obj_set_width(handTitle_, 304);
    lv_obj_set_pos(handTitle_, 10, 252);

    // Scrollable hand tray (y=276, h=148)
    handTray_ = lv_obj_create(root_);
    lv_obj_remove_style_all(handTray_);
    lv_obj_set_size(handTray_, 320, 148);
    lv_obj_set_pos(handTray_, 0, 276);
    lv_obj_set_flex_flow(handTray_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(handTray_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_hor(handTray_, 10, 0);
    lv_obj_set_style_pad_bottom(handTray_, 12, 0);
    lv_obj_set_style_pad_column(handTray_, 8, 0);
    lv_obj_set_scroll_dir(handTray_, LV_DIR_HOR);

    refreshTable();
    scheduleBotIfNeeded();
  }

  int viewingPlayer() const {
    if (!passAndPlay_) return 0; // Solo: always show human P1's hand
    return game_.turn;
  }

  void refreshTable() {
    // Update seats
    for (int i = 0; i < players_; ++i) {
      if (!seatCards_[i]) continue;
      char txt[28];
      const char *name = (!passAndPlay_ && i == 0) ? "You" : (passAndPlay_ ? "P" : "Bot");
      if (game_.eliminated[i]) {
        snprintf(txt, sizeof(txt), "%s%d\nOUT", passAndPlay_ ? "P" : (i == 0 ? "You" : "B"), i == 0 && !passAndPlay_ ? 0 : i + 1);
        if (!passAndPlay_ && i == 0) strlcpy(txt, "You\nOUT", sizeof(txt));
      } else {
        if (!passAndPlay_ && i == 0) snprintf(txt, sizeof(txt), "You\n%d/25", (int)game_.handCount[i]);
        else snprintf(txt, sizeof(txt), "%s%d\n%d/25", name, i + 1, (int)game_.handCount[i]);
      }
      lv_label_set_text(seatLbls_[i], txt);

      bool active = !game_.isOver() && game_.turn == i;
      bool danger = !game_.eliminated[i] && game_.handCount[i] >= 18;
      if (game_.eliminated[i]) {
        lv_obj_set_style_bg_color(seatCards_[i], lv_color_hex(0x2B2B30), 0);
        lv_obj_set_style_border_width(seatCards_[i], 0, 0);
      } else if (danger) {
        lv_obj_set_style_bg_color(seatCards_[i], lv_color_hex(0x7A1E22), 0);
        lv_obj_set_style_border_color(seatCards_[i], active ? lv_color_white() : lv_color_hex(0xE04646), 0);
        lv_obj_set_style_border_width(seatCards_[i], active ? 2 : 1, 0);
      } else {
        lv_obj_set_style_bg_color(seatCards_[i], active ? Theme::pal().accent : Theme::pal().tile, 0);
        lv_obj_set_style_border_width(seatCards_[i], 0, 0);
      }
      lv_obj_set_style_text_color(seatLbls_[i],
                                  (active && !danger && !game_.eliminated[i]) ? Theme::pal().ink
                                                                               : (danger ? lv_color_white() : Theme::pal().text),
                                  0);
    }

    // Draw button
    if (game_.pendingDraw > 0) {
      lv_obj_set_style_bg_color(drawBtn_, lv_color_hex(0xC92A2A), 0);
      char buf[24];
      snprintf(buf, sizeof(buf), "TAKE\n+%u", (unsigned)game_.pendingDraw);
      lv_label_set_text(drawLbl_, buf);
    } else {
      lv_obj_set_style_bg_color(drawBtn_, lv_color_hex(0x272D38), 0);
      char buf[24];
      snprintf(buf, sizeof(buf), "DRAW\n(%u)", (unsigned)game_.deckCount);
      lv_label_set_text(drawLbl_, buf);
    }

    // Discard pile
    UnoCard top = game_.topDiscard();
    char cs[8];
    unoCardShort(top, cs);
    lv_obj_set_style_bg_color(discardCard_, unoLvColor(top.color), 0);
    lv_label_set_text(discardLbl_, cs);
    lv_label_set_text(discardSub_, unoCardSubtitle(top.kind));

    // Info box
    lv_obj_set_style_bg_color(colorDot_, unoLvColor(game_.activeColor), 0);
    char info[48];
    if (game_.rouletteActive) {
      snprintf(info, sizeof(info), "ROULETTE!\nPick color");
    } else if (game_.pendingDraw > 0) {
      snprintf(info, sizeof(info), "%s\nSTACK +%u\n(>=+%u)", unoColorName(game_.activeColor),
               (unsigned)game_.pendingDraw, (unsigned)game_.minStackDraw);
    } else {
      snprintf(info, sizeof(info), "%s\nDir: %s", unoColorName(game_.activeColor), game_.dir > 0 ? "CW >>" : "<< CCW");
    }
    lv_label_set_text(infoLbl_, info);
    lv_label_set_text(feedLbl_, game_.lastAction);

    // Hand tray
    lv_obj_clean(handTray_);
    int vp = viewingPlayer();
    bool myTurn = !game_.isOver() && !game_.isBot[game_.turn] && (game_.turn == vp);

    if (waitingReveal_ && passAndPlay_ && !game_.isOver()) {
      char ht[48];
      snprintf(ht, sizeof(ht), "Pass device to Player %d", game_.turn + 1);
      lv_label_set_text(handTitle_, ht);
      lv_obj_t *rev = Ui::button(handTray_, "Tap to Reveal Hand", true,
                                 [](void *ud) {
                                   auto *s = static_cast<UnoView *>(ud);
                                   s->waitingReveal_ = false;
                                   s->refreshTable();
                                   if (s->game_.rouletteActive) s->showColorPicker(true);
                                 },
                                 this);
      lv_obj_set_width(rev, 296);
      lv_obj_set_height(rev, 54);
      return;
    }

    char ht[64];
    if (game_.isOver()) {
      snprintf(ht, sizeof(ht), "Player %d Wins!", game_.winner + 1);
    } else if (game_.eliminated[vp]) {
      snprintf(ht, sizeof(ht), "You were knocked out (25+ cards)");
    } else if (myTurn && game_.rouletteActive) {
      snprintf(ht, sizeof(ht), "Color Roulette! Choose a color");
    } else if (myTurn && game_.pendingDraw > 0) {
      snprintf(ht, sizeof(ht), "Hand (%d/25) - Stack +%u+ or TAKE", (int)game_.handCount[vp],
               (unsigned)game_.minStackDraw);
    } else if (myTurn) {
      snprintf(ht, sizeof(ht), "Hand (%d/25)%s - Your turn", (int)game_.handCount[vp],
               game_.handCount[vp] == 1 ? " UNO!" : "");
    } else {
      snprintf(ht, sizeof(ht), "Hand (%d/25) - Waiting for P%d...", (int)game_.handCount[vp], game_.turn + 1);
    }
    lv_label_set_text(handTitle_, ht);

    for (int i = 0; i < game_.handCount[vp]; ++i) {
      const UnoCard &c = game_.hands[vp][i];
      bool playable = myTurn && game_.canPlayCard(vp, i);
      lv_obj_t *card = lv_obj_create(handTray_);
      lv_obj_remove_style_all(card);
      lv_obj_set_size(card, 60, playable ? 104 : 92);
      lv_obj_set_style_radius(card, 11, 0);
      lv_obj_set_style_bg_color(card, unoLvColor(c.color), 0);
      lv_obj_set_style_bg_opa(card, playable ? LV_OPA_COVER : LV_OPA_50, 0);
      lv_obj_set_style_border_color(card, playable ? lv_color_white() : lv_color_hex(0x666666), 0);
      lv_obj_set_style_border_width(card, playable ? 3 : 1, 0);
      lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

      char txt[8];
      unoCardShort(c, txt);
      lv_obj_t *l = lv_label_create(card);
      lv_obj_set_style_text_font(l, Theme::font16(), 0);
      lv_obj_set_style_text_color(l, lv_color_white(), 0);
      lv_label_set_text(l, txt);
      lv_obj_align(l, LV_ALIGN_CENTER, 0, -6);

      const char *sub = unoCardSubtitle(c.kind);
      if (sub[0]) {
        lv_obj_t *sl = lv_label_create(card);
        lv_obj_set_style_text_font(sl, Theme::font12(), 0);
        lv_obj_set_style_text_color(sl, lv_color_white(), 0);
        lv_label_set_text(sl, sub);
        lv_obj_align(sl, LV_ALIGN_BOTTOM_MID, 0, -6);
      }

      if (playable) {
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
        handCtx_[i] = {this, i};
        lv_obj_add_event_cb(
            card,
            [](lv_event_t *e) {
              auto *ctx = static_cast<IdxCtx *>(lv_event_get_user_data(e));
              ctx->self->onHandCardTap(ctx->idx);
            },
            LV_EVENT_CLICKED, &handCtx_[i]);
      }
    }

    // Trigger roulette picker immediately if it's our turn and roulette is active
    if (myTurn && game_.rouletteActive && !overlay_) {
      showColorPicker(true);
    }
  }

  void onHandCardTap(int idx) {
    if (game_.isOver() || game_.isBot[game_.turn] || waitingReveal_) return;
    int p = game_.turn;
    if (!game_.canPlayCard(p, idx)) return;
    UnoCard c = game_.hands[p][idx];

    if (unoIsWild(c.kind) && c.kind != UK_WILD_ROULETTE) {
      pendingCardIdx_ = idx;
      showColorPicker(false);
      return;
    }
    if (c.kind == UK_7 && game_.handCount[p] > 1 && game_.aliveCount() > 2) {
      pendingCardIdx_ = idx;
      showSwapPicker();
      return;
    }
    executePlay(idx, UNO_RED, -1);
  }

  void onDrawTap() {
    if (game_.isOver() || game_.isBot[game_.turn] || waitingReveal_ || game_.rouletteActive) return;
    int prevTurn = game_.turn;
    game_.drawAction();
    AudioService::playTone(360, 40, 40);
    afterTurnAction(prevTurn);
  }

  void executePlay(int idx, uint8_t color, int swapTarget) {
    int prevTurn = game_.turn;
    if (!game_.playCard(idx, color, swapTarget)) return;
    AudioService::playTone(640, 35, 45);
    afterTurnAction(prevTurn);
  }

  void afterTurnAction(int prevTurn) {
    if (game_.isOver()) {
      stopBotTimer();
      AudioService::playSequence(SoundId::Success);
      refreshTable();
      char msg[80];
      snprintf(msg, sizeof(msg), "%s", game_.lastAction);
      Ui::choice("UNO No Mercy", msg, "Play Again", "Setup",
                 [](void *ud, int ans) {
                   auto *s = static_cast<UnoView *>(ud);
                   if (ans == 1) s->startGame();
                   else if (ans == 0) s->showSetup();
                 },
                 this);
      return;
    }
    if (passAndPlay_ && game_.turn != prevTurn) {
      waitingReveal_ = true;
    }
    refreshTable();
    scheduleBotIfNeeded();
  }

  void showColorPicker(bool isRoulette) {
    closeOverlay();
    roulettePrompt_ = isRoulette;
    overlay_ = lv_obj_create(root_);
    lv_obj_remove_style_all(overlay_);
    lv_obj_set_size(overlay_, 320, 432);
    lv_obj_set_pos(overlay_, 0, 0);
    lv_obj_set_style_bg_color(overlay_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(overlay_, LV_OPA_60, 0);
    lv_obj_add_flag(overlay_, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *card = Ui::card(overlay_);
    lv_obj_set_size(card, 272, 176);
    lv_obj_center(card);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(card, 10, 0);

    Ui::label(card, isRoulette ? "Color Roulette! Pick color:" : "Choose Wild Color:", Theme::text());

    lv_obj_t *r1 = Ui::row(card, 10);
    lv_obj_t *r2 = Ui::row(card, 10);
    for (int c = 0; c < 4; ++c) {
      modalCtx_[c] = {this, c};
      lv_obj_t *b = lv_obj_create(c < 2 ? r1 : r2);
      lv_obj_remove_style_all(b);
      lv_obj_set_size(b, 110, 44);
      lv_obj_set_style_radius(b, 10, 0);
      lv_obj_set_style_bg_color(b, unoLvColor((uint8_t)c), 0);
      lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
      lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_t *l = lv_label_create(b);
      lv_obj_set_style_text_font(l, Theme::font14(), 0);
      lv_obj_set_style_text_color(l, lv_color_white(), 0);
      lv_label_set_text(l, unoColorName((uint8_t)c));
      lv_obj_center(l);
      lv_obj_add_event_cb(
          b,
          [](lv_event_t *e) {
            auto *ctx = static_cast<IdxCtx *>(lv_event_get_user_data(e));
            UnoView *s = ctx->self;
            uint8_t col = (uint8_t)ctx->idx;
            bool rlt = s->roulettePrompt_;
            int idx = s->pendingCardIdx_;
            s->closeOverlay();
            if (rlt) {
              int prev = s->game_.turn;
              s->game_.resolveRoulette(col);
              AudioService::playTone(440, 60, 50);
              s->afterTurnAction(prev);
            } else {
              s->executePlay(idx, col, -1);
            }
          },
          LV_EVENT_CLICKED, &modalCtx_[c]);
    }
  }

  void showSwapPicker() {
    closeOverlay();
    overlay_ = lv_obj_create(root_);
    lv_obj_remove_style_all(overlay_);
    lv_obj_set_size(overlay_, 320, 432);
    lv_obj_set_pos(overlay_, 0, 0);
    lv_obj_set_style_bg_color(overlay_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(overlay_, LV_OPA_60, 0);
    lv_obj_add_flag(overlay_, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *card = Ui::card(overlay_);
    lv_obj_set_size(card, 268, 200);
    lv_obj_center(card);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(card, 8, 0);

    Ui::label(card, "7 Played! Swap hand with:", Theme::text());
    for (int p = 0; p < players_; ++p) {
      if (p == game_.turn || game_.eliminated[p]) continue;
      modalCtx_[p] = {this, p};
      char lbl[32];
      snprintf(lbl, sizeof(lbl), "Player %d (%d cards)", p + 1, (int)game_.handCount[p]);
      lv_obj_t *b = Ui::button(card, lbl, false,
                               [](void *ud) {
                                 auto *ctx = static_cast<IdxCtx *>(ud);
                                 UnoView *s = ctx->self;
                                 int ci = s->pendingCardIdx_;
                                 int tgt = ctx->idx;
                                 s->closeOverlay();
                                 s->executePlay(ci, UNO_RED, tgt);
                               },
                               &modalCtx_[p]);
      lv_obj_set_width(b, lv_pct(100));
      lv_obj_set_height(b, 38);
    }
  }

  void scheduleBotIfNeeded() {
    stopBotTimer();
    if (game_.isOver() || !game_.isBot[game_.turn]) return;
    botTimer_ = lv_timer_create(
        [](lv_timer_t *t) {
          auto *s = static_cast<UnoView *>(t->user_data);
          lv_timer_del(s->botTimer_);
          s->botTimer_ = nullptr;
          int prev = s->game_.turn;
          s->game_.stepBot();
          AudioService::playTone(500, 25, 30);
          s->afterTurnAction(prev);
        },
        750, this);
  }
};

} // namespace

GameView *createUnoView() { return new (std::nothrow) UnoView(); }

} // namespace gamesui
