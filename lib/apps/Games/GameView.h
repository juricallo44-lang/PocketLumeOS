#pragma once
#include <lvgl.h>

namespace gamesui {

struct GameHost {
  void (*exitToHub)(void *ud) = nullptr;
  void *ud = nullptr;
};

class GameView {
public:
  virtual ~GameView() = default;
  virtual void mount(lv_obj_t *root, GameHost host) = 0;
  virtual void unmount() = 0;
  virtual void onPause() {}
  virtual void onResume() {}
  virtual bool onBack() { return false; }
};

// Shared compact 36px top bar helper for game views
lv_obj_t *makeGameBar(lv_obj_t *root, const char *title, void (*onBack)(void *), void *backUd,
                      const char *rightLabel = nullptr, void (*onRight)(void *) = nullptr, void *rightUd = nullptr);

// Flagship views
GameView *createChessView();
GameView *createUnoView();
GameView *createLudoView();
GameView *createMurlanView();

// Classic strategy views (StrategyViews.cpp)
GameView *createCheckersView();
GameView *createConnect4View();
GameView *createOthelloView();
GameView *createMancalaView();
GameView *createGomokuView();
GameView *createTicTacToeView();

// Classic tabletop & puzzle views (TabletopViews.cpp)
GameView *createDotsBoxesView();
GameView *createMorrisView();
GameView *createSnakesLaddersView();
GameView *createBattleshipView();
GameView *createMinesweeperView();
GameView *createMemoryView();

// Card & extra board game views (CardGameViews.cpp)
GameView *createBlackjackView();
GameView *createSolitaireView();
GameView *createCrazyEightsView();
GameView *createVideoPokerView();
GameView *createWarView();
GameView *createHiLoView();
GameView *createPegSolitaireView();
GameView *createLightsOutView();
GameView *createMastermindView();

} // namespace gamesui
