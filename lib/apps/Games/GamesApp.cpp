#include "GamesApp.h"

#include <new>
#include <stdio.h>

#include "AppKit.h"
#include "GameView.h"
#include "Theme.h"
#include "Widgets.h"

namespace gamesui {

lv_obj_t *makeGameBar(lv_obj_t *root, const char *title, void (*onBack)(void *), void *backUd,
                      const char *rightLabel, void (*onRight)(void *), void *rightUd) {
  lv_obj_t *bar = Ui::plain(root);
  lv_obj_set_size(bar, 320, 36);
  lv_obj_set_pos(bar, 0, 0);
  lv_obj_set_style_bg_color(bar, Theme::pal().tile, 0);
  lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(bar, Theme::pal().divider, 0);
  lv_obj_set_style_border_width(bar, 1, 0);
  lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_BOTTOM, 0);

  lv_obj_t *back = Ui::iconButton(bar, LV_SYMBOL_LEFT, onBack, backUd, 30);
  lv_obj_align(back, LV_ALIGN_LEFT_MID, 4, 0);

  lv_obj_t *lbl = lv_label_create(bar);
  lv_obj_add_style(lbl, Theme::text(), 0);
  lv_obj_set_style_text_font(lbl, Theme::font16(), 0);
  lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
  lv_obj_set_width(lbl, rightLabel ? 196 : 244);
  lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_text(lbl, title);
  lv_obj_align(lbl, LV_ALIGN_CENTER, rightLabel ? -8 : 0, 0);

  if (rightLabel && onRight) {
    lv_obj_t *rb = Ui::button(bar, rightLabel, false, onRight, rightUd);
    lv_obj_set_height(rb, 28);
    lv_obj_set_style_pad_hor(rb, 8, 0);
    lv_obj_set_style_pad_ver(rb, 2, 0);
    lv_obj_set_style_radius(rb, 8, 0);
    lv_obj_align(rb, LV_ALIGN_RIGHT_MID, -6, 0);
  }
  return bar;
}

} // namespace gamesui

namespace {

enum GameCat : uint8_t { CatBoard = 1, CatCard = 2, CatPuzzle = 3 };

struct GameEntry {
  const char *name;
  const char *subtitle;
  const char *tag;
  uint8_t cat;
  bool featured;
  gamesui::GameView *(*factory)();
};

constexpr GameEntry kGames[] = {
    // Featured flagship games
    {"Chess", "Legal moves, AI & Chess.com timer", "1P/2P", CatBoard, true, &gamesui::createChessView},
    {"UNO No Mercy", "Stack +10, Roulette, 7-0, 25 KO", "2-4P", CatCard, true, &gamesui::createUnoView},
    {"Murlan", "54-card Albanian game, Bombs & Jokers", "2-6P", CatCard, true, &gamesui::createMurlanView},
    {"Ludo", "4-color race, stars & captures", "2-4P", CatBoard, true, &gamesui::createLudoView},
    // Classic Board Games
    {"Checkers", "Forced jumps, multi-jump & kings", "1P/2P", CatBoard, false, &gamesui::createCheckersView},
    {"Connect Four", "Drop discs for 4 in a row", "1P/2P", CatBoard, false, &gamesui::createConnect4View},
    {"Othello", "Flip discs & claim the corners", "1P/2P", CatBoard, false, &gamesui::createOthelloView},
    {"Mancala", "Sow seeds, extra turns & captures", "1P/2P", CatBoard, false, &gamesui::createMancalaView},
    {"Gomoku", "11x11 five-in-a-row strategy", "1P/2P", CatBoard, false, &gamesui::createGomokuView},
    {"Nine Men's Morris", "Build mills, slide & fly", "1P/2P", CatBoard, false, &gamesui::createMorrisView},
    {"Snakes & Ladders", "100-square classic dice race", "2P/Bot", CatBoard, false, &gamesui::createSnakesLaddersView},
    {"Dots & Boxes", "Claim edges & capture boxes", "1P/2P", CatBoard, false, &gamesui::createDotsBoxesView},
    {"Battleship", "8x8 naval fleet hunt vs AI", "1P", CatBoard, false, &gamesui::createBattleshipView},
    {"Mastermind", "Crack the 4-color peg code", "1P", CatBoard, false, &gamesui::createMastermindView},
    {"Tic-Tac-Toe", "Classic 3x3 vs unbeatable AI", "1P/2P", CatBoard, false, &gamesui::createTicTacToeView},
    // Classic Card Games
    {"Blackjack 21", "Hit, stand, double & dealer 17", "Cards", CatCard, false, &gamesui::createBlackjackView},
    {"Solitaire", "Klondike 7-column tableau", "Cards", CatCard, false, &gamesui::createSolitaireView},
    {"Crazy Eights", "Match suit or rank, wild 8s", "4P Bot", CatCard, false, &gamesui::createCrazyEightsView},
    {"5-Card Poker", "Hold & draw jacks-or-better", "Cards", CatCard, false, &gamesui::createVideoPokerView},
    {"War", "Fast-paced deck battle & ties", "Cards", CatCard, false, &gamesui::createWarView},
    {"Higher or Lower", "Guess the next card streak", "Cards", CatCard, false, &gamesui::createHiLoView},
    // Tabletop & Board Puzzles
    {"Peg Solitaire", "33-hole classic jump board", "1P", CatPuzzle, false, &gamesui::createPegSolitaireView},
    {"Lights Out", "Toggle cross lights to clear", "1P", CatPuzzle, false, &gamesui::createLightsOutView},
    {"Minesweeper", "Clear mines with flags & chords", "1P", CatPuzzle, false, &gamesui::createMinesweeperView},
    {"Memory Match", "Flip pairs solo or 2-player", "1P/2P", CatPuzzle, false, &gamesui::createMemoryView},
};
constexpr int kGameCount = (int)(sizeof(kGames) / sizeof(kGames[0]));

class GamesApp : public AppBase {
public:
  AppId id() const override { return AppId::Games; }
  const char *title() const override { return "Games"; }

  void onCreate(lv_obj_t *root, const Intent &) override {
    root_ = root;
    showHub();
  }

  void onPause() override {
    if (active_) active_->onPause();
  }

  void onResume() override {
    if (active_) active_->onResume();
  }

  void onDestroy() override { closeGame(false); }

  bool onBack() override {
    if (!active_) return false;
    if (active_->onBack()) return true;
    closeGame(true);
    return true;
  }

private:
  lv_obj_t *root_ = nullptr;
  lv_obj_t *list_ = nullptr;
  gamesui::GameView *active_ = nullptr;
  int tab_ = 0; // 0=All, 1=Board, 2=Cards, 3=Puzzle

  struct LaunchCtx {
    GamesApp *app;
    int idx;
  };
  LaunchCtx launchCtx_[kGameCount];

  void clearRoot() {
    Ui::closeAllModals();
    if (root_) lv_obj_clean(root_);
    list_ = nullptr;
  }

  void closeGame(bool rebuildHub) {
    if (active_) {
      active_->unmount();
      delete active_;
      active_ = nullptr;
    }
    if (rebuildHub && root_) showHub();
  }

  void launchGame(int idx) {
    if (idx < 0 || idx >= kGameCount || !root_) return;
    closeGame(false);
    clearRoot();
    active_ = kGames[idx].factory();
    if (!active_) {
      showHub();
      return;
    }
    gamesui::GameHost host;
    host.ud = this;
    host.exitToHub = [](void *ud) { static_cast<GamesApp *>(ud)->closeGame(true); };
    active_->mount(root_, host);
  }

  void showHub() {
    clearRoot();
    Ui::header(root_, "Games (25)");

    static const char *const kTabs[4] = {"All", "Board", "Cards", "Puzzle"};
    lv_obj_t *tabs = Ui::tabs(
        root_, kTabs, 4, tab_,
        [](void *ud, int idx) {
          auto *s = static_cast<GamesApp *>(ud);
          s->tab_ = idx;
          s->populateList();
        },
        this);
    lv_obj_set_size(tabs, 300, 36);
    lv_obj_set_pos(tabs, 10, Ui::kHeaderH + 4);

    list_ = Ui::column(root_, 8);
    lv_obj_set_size(list_, 320, 432 - Ui::kHeaderH - 44);
    lv_obj_set_pos(list_, 0, Ui::kHeaderH + 44);
    lv_obj_set_style_pad_all(list_, 10, 0);

    populateList();
  }

  void addRow(int i, bool accentIcon) {
    launchCtx_[i] = {this, i};
    Ui::RowOpts o;
    o.subtitle = kGames[i].subtitle;
    o.right = kGames[i].tag;
    o.chevron = true;
    o.accentIcon = accentIcon;
    if (kGames[i].cat == CatCard) o.icon = IconId::Colors;
    else if (kGames[i].cat == CatPuzzle) o.icon = IconId::Game2048;
    else o.icon = (i == 3) ? IconId::Dice : IconId::Games;
    Ui::listRow(list_, kGames[i].name, o,
                [](void *ud) {
                  auto *c = static_cast<LaunchCtx *>(ud);
                  c->app->launchGame(c->idx);
                },
                &launchCtx_[i]);
  }

  void populateList() {
    if (!list_) return;
    lv_obj_clean(list_);

    if (tab_ == 0) {
      Ui::sectionTitle(list_, "FEATURED");
      for (int i = 0; i < kGameCount; ++i)
        if (kGames[i].featured) addRow(i, true);

      Ui::sectionTitle(list_, "BOARD GAMES");
      for (int i = 0; i < kGameCount; ++i)
        if (!kGames[i].featured && kGames[i].cat == CatBoard) addRow(i, false);

      Ui::sectionTitle(list_, "CARD GAMES");
      for (int i = 0; i < kGameCount; ++i)
        if (!kGames[i].featured && kGames[i].cat == CatCard) addRow(i, false);

      Ui::sectionTitle(list_, "BOARD PUZZLES");
      for (int i = 0; i < kGameCount; ++i)
        if (!kGames[i].featured && kGames[i].cat == CatPuzzle) addRow(i, false);
    } else {
      for (int i = 0; i < kGameCount; ++i)
        if (kGames[i].cat == tab_) addRow(i, kGames[i].featured);
    }
  }
};

} // namespace

AppBase *createGamesApp() { return new (std::nothrow) GamesApp(); }
