#include "GameView.h"

#include <new>
#include <stdio.h>
#include <string.h>

#include "AppKit.h"
#include "AudioService.h"
#include "Theme.h"
#include "Widgets.h"
#include "os_logic/murlan.h"

namespace gamesui {
namespace {

using namespace oslogic;

lv_obj_t *makeMurlanCardObj(lv_obj_t *parent, const MurlanCard &c, lv_coord_t w, lv_coord_t h, bool selected) {
  lv_obj_t *card = lv_obj_create(parent);
  lv_obj_remove_style_all(card);
  lv_obj_set_size(card, w, h);
  lv_obj_set_style_radius(card, 9, 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

  lv_color_t bg = lv_color_hex(0xFAFBFD);
  lv_color_t fg = c.isRed() ? lv_color_hex(0xDC2626) : lv_color_hex(0x0F172A);
  lv_color_t border = selected ? lv_color_hex(0xFACC15) : (c.isRed() ? lv_color_hex(0xDC2626) : lv_color_hex(0x334155));

  if (c.rank == 17) { // Red Joker
    bg = lv_color_hex(0x991B1B);
    fg = lv_color_hex(0xFEF08A);
    if (!selected) border = lv_color_hex(0xFACC15);
  } else if (c.rank == 16) { // Black Joker
    bg = lv_color_hex(0x1E1B4B);
    fg = lv_color_hex(0xE0E7FF);
    if (!selected) border = lv_color_hex(0x818CF8);
  } else if (c.rank == 15) { // 2 (highest standard card)
    bg = lv_color_hex(0xFEFCE8);
  }

  lv_obj_set_style_bg_color(card, bg, 0);
  lv_obj_set_style_border_color(card, border, 0);
  lv_obj_set_style_border_width(card, selected ? 3 : 2, 0);

  char txt[6];
  formatMurlanCard(c, txt);
  lv_obj_t *l = lv_label_create(card);
  lv_obj_set_style_text_font(l, w >= 48 ? Theme::font16() : Theme::font12(), 0);
  lv_obj_set_style_text_color(l, fg, 0);
  lv_label_set_text(l, txt);
  lv_obj_center(l);

  if (c.isJoker() && h >= 76) {
    lv_obj_t *sub = lv_label_create(card);
    lv_obj_set_style_text_font(sub, Theme::font12(), 0);
    lv_obj_set_style_text_color(sub, fg, 0);
    lv_label_set_text(sub, c.rank == 17 ? "MAX" : "JKR");
    lv_obj_align(sub, LV_ALIGN_BOTTOM_MID, 0, -5);
  }
  return card;
}

class MurlanView : public GameView {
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
    if (inGame_) {
      showSetup();
      return true;
    }
    return false;
  }

private:
  lv_obj_t *root_ = nullptr;
  GameHost host_{};

  int players_ = 4; // 2..6
  bool passAndPlay_ = false;
  bool inGame_ = false;
  bool waitingReveal_ = false;
  MurlanGame game_;
  uint32_t selMask_ = 0;
  char errorMsg_[72] = {0};

  lv_obj_t *pBtns_[5] = {nullptr}; // 2..6
  lv_obj_t *mBtns_[2] = {nullptr};

  lv_obj_t *seatCards_[kMurlanMaxPlayers] = {nullptr};
  lv_obj_t *seatLbls_[kMurlanMaxPlayers] = {nullptr};
  lv_obj_t *tableBox_ = nullptr;
  lv_obj_t *tableTag_ = nullptr;
  lv_obj_t *tableRow_ = nullptr;
  lv_obj_t *bannerBox_ = nullptr;
  lv_obj_t *bannerLbl_ = nullptr;
  lv_obj_t *handTray_ = nullptr;
  lv_obj_t *clearBtn_ = nullptr;
  lv_obj_t *playBtn_ = nullptr;
  lv_obj_t *passBtn_ = nullptr;
  lv_timer_t *botTimer_ = nullptr;

  struct IdxCtx {
    MurlanView *self;
    int idx;
  };
  IdxCtx pCtx_[5];
  IdxCtx mCtx_[2];
  IdxCtx handCtx_[kMurlanMaxHand];

  void stopBotTimer() {
    if (botTimer_) {
      lv_timer_del(botTimer_);
      botTimer_ = nullptr;
    }
  }

  void showSetup() {
    stopBotTimer();
    inGame_ = false;
    Ui::closeAllModals();
    lv_obj_clean(root_);

    makeGameBar(root_, "Murlan",
                [](void *ud) {
                  auto *s = static_cast<MurlanView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this);

    lv_obj_t *body = Ui::column(root_, 10);
    lv_obj_set_size(body, 320, 432 - 36);
    lv_obj_set_pos(body, 0, 36);
    lv_obj_set_style_pad_all(body, 12, 0);

    Ui::sectionTitle(body, "PLAYERS (2 TO 6)");
    lv_obj_t *pRow = Ui::row(body, 6);
    lv_obj_set_width(pRow, lv_pct(100));
    const char *pNames[5] = {"2P", "3P", "4P", "5P", "6P"};
    for (int i = 0; i < 5; ++i) {
      pCtx_[i] = {this, i + 2};
      pBtns_[i] = Ui::button(pRow, pNames[i], players_ == i + 2,
                             [](void *ud) {
                               auto *c = static_cast<IdxCtx *>(ud);
                               c->self->players_ = c->idx;
                               for (int k = 0; k < 5; ++k)
                                 if (c->self->pBtns_[k])
                                   Ui::styleAsAccent(c->self->pBtns_[k], c->self->players_ == k + 2);
                             },
                             &pCtx_[i]);
      lv_obj_set_flex_grow(pBtns_[i], 1);
      lv_obj_set_height(pBtns_[i], 38);
      lv_obj_set_style_pad_hor(pBtns_[i], 2, 0);
    }

    Ui::sectionTitle(body, "MODE");
    lv_obj_t *mRow = Ui::row(body, 8);
    lv_obj_set_width(mRow, lv_pct(100));
    const char *mNames[2] = {"Solo vs Bots", "Pass & Play"};
    for (int i = 0; i < 2; ++i) {
      mCtx_[i] = {this, i};
      mBtns_[i] = Ui::button(mRow, mNames[i], (i == 1) == passAndPlay_,
                             [](void *ud) {
                               auto *c = static_cast<IdxCtx *>(ud);
                               c->self->passAndPlay_ = (c->idx == 1);
                               for (int k = 0; k < 2; ++k)
                                 if (c->self->mBtns_[k])
                                   Ui::styleAsAccent(c->self->mBtns_[k], (k == 1) == c->self->passAndPlay_);
                             },
                             &mCtx_[i]);
      lv_obj_set_flex_grow(mBtns_[i], 1);
      lv_obj_set_height(mBtns_[i], 38);
    }

    lv_obj_t *rules = Ui::card(body);
    lv_obj_set_width(rules, lv_pct(100));
    lv_obj_set_flex_flow(rules, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(rules, 4, 0);
    Ui::label(rules, "Murlan Rules (54 Cards)", Theme::text());
    Ui::labelWrap(rules,
                  "- Rank: 3 (low) .. A < 2 < Black Joker < Red Joker\n"
                  "- 3S opens the first play of each hand\n"
                  "- Play Singles, Pairs, Triples, or 5+ Straights\n"
                  "- BOMB (4-of-a-kind) beats ANY play (even Red Joker!)\n"
                  "- Illegal Move Stopper blocks invalid plays",
                  Theme::small());

    lv_obj_t *deal = Ui::button(body, "Deal Murlan", true,
                                [](void *ud) { static_cast<MurlanView *>(ud)->startHand(false); }, this);
    lv_obj_set_width(deal, lv_pct(100));
    lv_obj_set_height(deal, 44);
  }

  void startHand(bool withSwap) {
    stopBotTimer();
    Ui::closeAllModals();
    lv_obj_clean(root_);

    bool bots[kMurlanMaxPlayers];
    for (int i = 0; i < kMurlanMaxPlayers; ++i) bots[i] = !passAndPlay_ && (i > 0);
    game_.reset(players_, bots, Kit::randBelow(0xFFFFFFFFu), withSwap);
    inGame_ = true;
    selMask_ = 0;
    errorMsg_[0] = '\0';
    waitingReveal_ = passAndPlay_;

    char barTitle[28];
    snprintf(barTitle, sizeof(barTitle), "Murlan (%dP)", players_);
    makeGameBar(root_, barTitle,
                [](void *ud) { static_cast<MurlanView *>(ud)->showSetup(); }, this, "New",
                [](void *ud) { static_cast<MurlanView *>(ud)->startHand(false); }, this);

    // Seat strip (y=40, h=42)
    lv_obj_t *seats = Ui::row(root_, 4);
    lv_obj_set_size(seats, 304, 42);
    lv_obj_set_pos(seats, 8, 40);
    for (int i = 0; i < kMurlanMaxPlayers; ++i) {
      seatCards_[i] = nullptr;
      seatLbls_[i] = nullptr;
      if (i >= players_) continue;
      lv_obj_t *sc = lv_obj_create(seats);
      lv_obj_remove_style_all(sc);
      lv_obj_add_style(sc, Theme::tile(), 0);
      lv_obj_set_style_radius(sc, 8, 0);
      lv_obj_set_height(sc, 40);
      lv_obj_set_flex_grow(sc, 1);
      lv_obj_clear_flag(sc, LV_OBJ_FLAG_SCROLLABLE);

      lv_obj_t *l = lv_label_create(sc);
      lv_obj_set_style_text_font(l, Theme::font12(), 0);
      lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
      lv_obj_center(l);
      seatCards_[i] = sc;
      seatLbls_[i] = l;
    }

    // Green felt table (y=86, h=104)
    tableBox_ = lv_obj_create(root_);
    lv_obj_remove_style_all(tableBox_);
    lv_obj_set_size(tableBox_, 304, 104);
    lv_obj_set_pos(tableBox_, 8, 86);
    lv_obj_set_style_bg_color(tableBox_, lv_color_hex(0x14532D), 0);
    lv_obj_set_style_bg_opa(tableBox_, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(tableBox_, 12, 0);
    lv_obj_set_style_border_color(tableBox_, lv_color_hex(0x2E7D4B), 0);
    lv_obj_set_style_border_width(tableBox_, 2, 0);
    lv_obj_clear_flag(tableBox_, LV_OBJ_FLAG_SCROLLABLE);

    tableTag_ = lv_label_create(tableBox_);
    lv_obj_set_style_text_font(tableTag_, Theme::font12(), 0);
    lv_obj_set_style_text_color(tableTag_, lv_color_hex(0xBBF7D0), 0);
    lv_obj_set_pos(tableTag_, 10, 5);

    tableRow_ = Ui::row(tableBox_, 4);
    lv_obj_set_size(tableRow_, 292, 74);
    lv_obj_set_pos(tableRow_, 6, 24);
    lv_obj_set_flex_align(tableRow_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    // Feed / Illegal Move Stopper Banner (y=194, h=36)
    bannerBox_ = lv_obj_create(root_);
    lv_obj_remove_style_all(bannerBox_);
    lv_obj_add_style(bannerBox_, Theme::tile(), 0);
    lv_obj_set_style_radius(bannerBox_, 10, 0);
    lv_obj_set_size(bannerBox_, 304, 36);
    lv_obj_set_pos(bannerBox_, 8, 194);
    lv_obj_clear_flag(bannerBox_, LV_OBJ_FLAG_SCROLLABLE);

    bannerLbl_ = lv_label_create(bannerBox_);
    lv_obj_set_style_text_font(bannerLbl_, Theme::font12(), 0);
    lv_obj_set_width(bannerLbl_, 292);
    lv_label_set_long_mode(bannerLbl_, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(bannerLbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(bannerLbl_);

    // Scrollable Hand Tray (y=234, h=140)
    handTray_ = lv_obj_create(root_);
    lv_obj_remove_style_all(handTray_);
    lv_obj_set_size(handTray_, 320, 140);
    lv_obj_set_pos(handTray_, 0, 234);
    lv_obj_set_flex_flow(handTray_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(handTray_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_hor(handTray_, 10, 0);
    lv_obj_set_style_pad_bottom(handTray_, 8, 0);
    lv_obj_set_style_pad_column(handTray_, 6, 0);
    lv_obj_set_scroll_dir(handTray_, LV_DIR_HOR);

    // Bottom action row (y=378, h=46)
    lv_obj_t *act = Ui::row(root_, 6);
    lv_obj_set_size(act, 304, 46);
    lv_obj_set_pos(act, 8, 378);

    clearBtn_ = Ui::button(act, "Clear", false,
                           [](void *ud) {
                             auto *s = static_cast<MurlanView *>(ud);
                             s->selMask_ = 0;
                             s->errorMsg_[0] = '\0';
                             s->refreshAll();
                           },
                           this);
    lv_obj_set_size(clearBtn_, 64, 44);
    lv_obj_set_style_pad_hor(clearBtn_, 4, 0);

    playBtn_ = Ui::button(act, "Play", true,
                          [](void *ud) { static_cast<MurlanView *>(ud)->onPlayTap(); }, this);
    lv_obj_set_flex_grow(playBtn_, 1);
    lv_obj_set_height(playBtn_, 44);

    passBtn_ = Ui::button(act, "Pass", false,
                          [](void *ud) { static_cast<MurlanView *>(ud)->onPassTap(); }, this);
    lv_obj_set_size(passBtn_, 68, 44);
    lv_obj_set_style_pad_hor(passBtn_, 4, 0);

    refreshAll();
    scheduleBotIfNeeded();
  }

  int viewingPlayer() const {
    if (!passAndPlay_) return 0;
    return game_.turn;
  }

  void refreshAll() {
    // Update seats
    for (int i = 0; i < players_; ++i) {
      if (!seatCards_[i]) continue;
      char txt[20];
      const char *pTag = (!passAndPlay_ && i == 0) ? "You" : (passAndPlay_ ? "P" : "B");
      int finRank = -1;
      for (int k = 0; k < game_.finishCount; ++k)
        if (game_.finishOrder[k] == i) finRank = k + 1;

      if (finRank > 0) {
        if (!passAndPlay_ && i == 0) snprintf(txt, sizeof(txt), "You\n#%d", finRank);
        else snprintf(txt, sizeof(txt), "%s%d\n#%d", pTag, i + 1, finRank);
      } else {
        if (!passAndPlay_ && i == 0) snprintf(txt, sizeof(txt), "You\n%u", (unsigned)game_.handCount[i]);
        else snprintf(txt, sizeof(txt), "%s%d\n%u", pTag, i + 1, (unsigned)game_.handCount[i]);
      }
      lv_label_set_text(seatLbls_[i], txt);

      bool active = !game_.isOver() && game_.turn == i;
      if (game_.finished[i]) {
        lv_obj_set_style_bg_color(seatCards_[i], lv_color_hex(0x1E3A2F), 0);
        lv_obj_set_style_text_color(seatLbls_[i], lv_color_hex(0x86EFAC), 0);
      } else if (active) {
        lv_obj_set_style_bg_color(seatCards_[i], Theme::pal().accent, 0);
        lv_obj_set_style_text_color(seatLbls_[i], Theme::pal().ink, 0);
      } else {
        lv_obj_set_style_bg_color(seatCards_[i], Theme::pal().tile, 0);
        lv_obj_set_style_text_color(seatLbls_[i], Theme::pal().text, 0);
      }
    }

    // Update table
    lv_obj_clean(tableRow_);
    if (game_.tableCount == 0) {
      lv_label_set_text(tableTag_, game_.firstPlayPending ? "OPENING LEAD (MUST INCLUDE 3S)" : "FREE LEAD");
      lv_obj_t *emp = lv_label_create(tableRow_);
      lv_obj_set_style_text_font(emp, Theme::font14(), 0);
      lv_obj_set_style_text_color(emp, lv_color_hex(0xBBF7D0), 0);
      lv_label_set_text(emp, game_.firstPlayPending ? "Play any combo with 3S" : "Table empty - lead any combo!");
    } else {
      char cn[32], tag[64];
      murlanComboName(game_.tableCombo, cn);
      snprintf(tag, sizeof(tag), "ON TABLE: %s (P%d)", cn, game_.lastPlayer + 1);
      lv_label_set_text(tableTag_, tag);
      lv_coord_t cw = game_.tableCount <= 5 ? 48 : (game_.tableCount <= 7 ? 38 : 30);
      for (int i = 0; i < game_.tableCount; ++i) {
        lv_obj_t *card = makeMurlanCardObj(tableRow_, game_.tableCards[i], cw, 66, false);
        if (game_.tableCombo.kind == MC_BOMB) {
          lv_obj_set_style_border_color(card, lv_color_hex(0xEF4444), 0);
          lv_obj_set_style_border_width(card, 3, 0);
        }
      }
    }

    // Banner (error takes priority -> crimson Illegal Move Stopper alert!)
    if (errorMsg_[0]) {
      lv_obj_set_style_bg_color(bannerBox_, lv_color_hex(0x991B1B), 0);
      lv_obj_set_style_text_color(bannerLbl_, lv_color_white(), 0);
      lv_label_set_text(bannerLbl_, errorMsg_);
    } else {
      lv_obj_set_style_bg_color(bannerBox_, Theme::pal().tile, 0);
      lv_obj_set_style_text_color(bannerLbl_, Theme::pal().text, 0);
      lv_label_set_text(bannerLbl_, game_.lastAction);
    }

    // Hand tray
    lv_obj_clean(handTray_);
    int vp = viewingPlayer();
    bool myTurn = !game_.isOver() && !game_.isBot[game_.turn] && (game_.turn == vp) && !game_.finished[vp];

    if (waitingReveal_ && passAndPlay_ && !game_.isOver()) {
      lv_obj_t *rev = Ui::button(handTray_, "Pass device -> Tap to Reveal Hand", true,
                                 [](void *ud) {
                                   auto *s = static_cast<MurlanView *>(ud);
                                   s->waitingReveal_ = false;
                                   s->refreshAll();
                                 },
                                 this);
      lv_obj_set_width(rev, 296);
      lv_obj_set_height(rev, 54);
      Ui::setButtonText(playBtn_, "Play");
      return;
    }

    for (int i = 0; i < game_.handCount[vp]; ++i) {
      bool sel = (selMask_ & (1u << i)) != 0;
      lv_obj_t *card = makeMurlanCardObj(handTray_, game_.hands[vp][i], 52, sel ? 114 : 92, sel);
      if (myTurn) {
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
        handCtx_[i] = {this, i};
        lv_obj_add_event_cb(
            card,
            [](lv_event_t *e) {
              auto *cx = static_cast<IdxCtx *>(lv_event_get_user_data(e));
              cx->self->onToggleCard(cx->idx);
            },
            LV_EVENT_CLICKED, &handCtx_[i]);
      } else {
        lv_obj_set_style_opa(card, LV_OPA_70, 0);
      }
    }

    // Update Play & Pass buttons dynamically
    if (myTurn && selMask_ != 0) {
      MurlanCombo c{};
      if (game_.validatePlay(vp, selMask_, nullptr, 0, &c)) {
        char cn[32], lbl[40];
        murlanComboName(c, cn);
        snprintf(lbl, sizeof(lbl), "Play %s", cn);
        Ui::setButtonText(playBtn_, lbl);
        Ui::styleAsAccent(playBtn_, true);
      } else {
        Ui::setButtonText(playBtn_, "Illegal Play");
        Ui::styleAsAccent(playBtn_, false);
      }
    } else {
      Ui::setButtonText(playBtn_, "Play");
      Ui::styleAsAccent(playBtn_, myTurn);
    }

    if (myTurn && game_.canPass()) lv_obj_clear_state(passBtn_, LV_STATE_DISABLED);
    else lv_obj_add_state(passBtn_, LV_STATE_DISABLED);
  }

  void onToggleCard(int idx) {
    if (game_.isOver() || game_.isBot[game_.turn] || waitingReveal_) return;
    selMask_ ^= (1u << idx);
    errorMsg_[0] = '\0';
    AudioService::playTone(540, 18, 25);
    refreshAll();
  }

  void onPlayTap() {
    if (game_.isOver() || game_.isBot[game_.turn] || waitingReveal_) return;
    int prevTurn = game_.turn;
    char err[72] = {0};
    if (!game_.playSelected(selMask_, err, sizeof(err))) {
      // ILLEGAL MOVE STOPPER triggered!
      strlcpy(errorMsg_, err, sizeof(errorMsg_));
      AudioService::playTone(180, 60, 45);
      refreshAll();
      return;
    }
    selMask_ = 0;
    errorMsg_[0] = '\0';
    AudioService::playTone(game_.tableCombo.kind == MC_BOMB ? 920 : 660, 40, 45);
    afterStep(prevTurn);
  }

  void onPassTap() {
    if (game_.isOver() || game_.isBot[game_.turn] || waitingReveal_) return;
    int prevTurn = game_.turn;
    char err[72] = {0};
    if (!game_.pass(err, sizeof(err))) {
      strlcpy(errorMsg_, err, sizeof(errorMsg_));
      AudioService::playTone(180, 55, 40);
      refreshAll();
      return;
    }
    selMask_ = 0;
    errorMsg_[0] = '\0';
    AudioService::playTone(360, 28, 30);
    afterStep(prevTurn);
  }

  void afterStep(int prevTurn) {
    if (game_.isOver()) {
      stopBotTimer();
      AudioService::playSequence(SoundId::Success);
      refreshAll();
      char summary[160] = "Finish Order:\n";
      for (int i = 0; i < game_.finishCount; ++i) {
        int p = game_.finishOrder[i];
        char line[32];
        if (!passAndPlay_ && p == 0) snprintf(line, sizeof(line), "%d. You%s", i + 1, i + 1 < game_.finishCount ? "  " : "");
        else snprintf(line, sizeof(line), "%d. %s%d%s", i + 1, passAndPlay_ ? "Player " : "Bot ", p + 1,
                      i + 1 < game_.finishCount ? "  " : "");
        strlcat(summary, line, sizeof(summary));
      }
      Ui::choice("Murlan Round Over", summary, "Next Hand (Swap)", "Setup",
                 [](void *ud, int ans) {
                   auto *s = static_cast<MurlanView *>(ud);
                   if (ans == 1) s->startHand(true);
                   else if (ans == 0) s->showSetup();
                 },
                 this);
      return;
    }

    if (passAndPlay_ && game_.turn != prevTurn) {
      waitingReveal_ = true;
    }
    refreshAll();
    scheduleBotIfNeeded();
  }

  void scheduleBotIfNeeded() {
    stopBotTimer();
    if (game_.isOver() || !game_.isBot[game_.turn]) return;
    botTimer_ = lv_timer_create(
        [](lv_timer_t *t) {
          auto *s = static_cast<MurlanView *>(t->user_data);
          lv_timer_del(s->botTimer_);
          s->botTimer_ = nullptr;
          int prev = s->game_.turn;
          s->game_.stepBot();
          AudioService::playTone(460, 22, 25);
          s->afterStep(prev);
        },
        680, this);
  }
};

} // namespace

GameView *createMurlanView() { return new (std::nothrow) MurlanView(); }

} // namespace gamesui
