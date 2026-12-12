#include "GameView.h"

#include <esp_heap_caps.h>
#include <new>
#include <stdio.h>
#include <string.h>

#include "AppKit.h"
#include "AudioService.h"
#include "Theme.h"
#include "Toast.h"
#include "Widgets.h"
#include "os_logic/chess.h"

namespace gamesui {
namespace {

using oslogic::ChessClock;
using oslogic::ChessGame;
using oslogic::ChessMove;
using oslogic::ChessStatus;
using oslogic::kChessTimePresetCount;
using oslogic::kChessTimePresets;

// 24x24 crisp chess piece bitmaps: '.'=transp, '#'=outline, '@'=fill
// Order: [0]=Pawn, [1]=Knight, [2]=Bishop, [3]=Rook, [4]=Queen, [5]=King
static const char *const kPieceArt[6][24] = {
    // Pawn
    {
        "........................",
        "........................",
        "........................",
        ".........######.........",
        "........#@@@@@@#........",
        ".......#@@@@@@@@#.......",
        ".......#@@@@@@@@#.......",
        ".......#@@@@@@@@#.......",
        "........#@@@@@@#........",
        ".........#@@@@#.........",
        "........#@@@@@@#........",
        "........#@@@@@@#........",
        ".........#@@@@#.........",
        ".........#@@@@#.........",
        "........#@@@@@@#........",
        ".......#@@@@@@@@#.......",
        "......#@@@@@@@@@@#......",
        ".....#@@@@@@@@@@@@#.....",
        "....#@@@@@@@@@@@@@@#....",
        "....#@@@@@@@@@@@@@@#....",
        "....################....",
        "........................",
        "........................",
        "........................",
    },
    // Knight
    {
        "........................",
        "........................",
        ".........###............",
        "........#@@@##..........",
        ".......#@@@@@@##........",
        "......#@@@@@@@@@#.......",
        ".....#@@@#@@@@@@@#......",
        "....#@@@@@@@@@@@@@#.....",
        "...#@@@@@#@@@@@@@@@#....",
        "...#@@@@#..#@@@@@@@@#...",
        "....####...#@@@@@@@@#...",
        "..........#@@@@@@@@@#...",
        ".........#@@@@@@@@@#....",
        "........#@@@@@@@@@@#....",
        ".......#@@@@@@@@@@@#....",
        "......#@@@@@@@@@@@@#....",
        ".....#@@@@@@@@@@@@@#....",
        "....#@@@@@@@@@@@@@@#....",
        "....#@@@@@@@@@@@@@@#....",
        "....################....",
        "........................",
        "........................",
        "........................",
        "........................",
    },
    // Bishop
    {
        "........................",
        "...........##...........",
        "..........#@@#..........",
        "...........##...........",
        ".........######.........",
        "........#@@@@@@#........",
        ".......#@@@@@@@@#.......",
        "......#@@@@##@@@@#......",
        "......#@@@####@@@#......",
        "......#@@@@##@@@@#......",
        ".......#@@@@@@@@#.......",
        "........#@@@@@@#........",
        ".........#@@@@#.........",
        "........#@@@@@@#........",
        ".......#@@@@@@@@#.......",
        "......#@@@@@@@@@@#......",
        ".....#@@@@@@@@@@@@#.....",
        "....#@@@@@@@@@@@@@@#....",
        "....#@@@@@@@@@@@@@@#....",
        "....################....",
        "........................",
        "........................",
        "........................",
        "........................",
    },
    // Rook
    {
        "........................",
        "........................",
        "....####..####..####....",
        "....#@@#..#@@#..#@@#....",
        "....#@@####@@####@@#....",
        "....#@@@@@@@@@@@@@@#....",
        "....#@@@@@@@@@@@@@@#....",
        ".....##############.....",
        "......#@@@@@@@@@@#......",
        "......#@@@@@@@@@@#......",
        "......#@@@@@@@@@@#......",
        "......#@@@@@@@@@@#......",
        "......#@@@@@@@@@@#......",
        "......#@@@@@@@@@@#......",
        ".....#@@@@@@@@@@@@#.....",
        ".....#@@@@@@@@@@@@#.....",
        "....#@@@@@@@@@@@@@@#....",
        "....#@@@@@@@@@@@@@@#....",
        "....################....",
        "........................",
        "........................",
        "........................",
        "........................",
        "........................",
    },
    // Queen
    {
        "........................",
        "...##....##..##....##...",
        "..#@@#..#@@##@@#..#@@#..",
        "...##....##..##....##...",
        "...#@@#..#@@@@#..#@@#...",
        "...#@@@##@@@@@@##@@@#...",
        "....#@@@@@@@@@@@@@@#....",
        "....#@@@@@@@@@@@@@@#....",
        ".....#@@@@@@@@@@@@#.....",
        ".....#@@@@@@@@@@@@#.....",
        "......#@@@@@@@@@@#......",
        "......#@@@@@@@@@@#......",
        "......#@@@@@@@@@@#......",
        ".....#@@@@@@@@@@@@#.....",
        ".....#@@@@@@@@@@@@#.....",
        "....#@@@@@@@@@@@@@@#....",
        "....#@@@@@@@@@@@@@@#....",
        "....#@@@@@@@@@@@@@@#....",
        "....################....",
        "........................",
        "........................",
        "........................",
        "........................",
        "........................",
    },
    // King
    {
        "...........##...........",
        "..........#@@#..........",
        "........###@@###........",
        "........#@@@@@@#........",
        "........###@@###........",
        "..........#@@#..........",
        "......####@@@@####......",
        ".....#@@@@@@@@@@@@#.....",
        "....#@@@@@@##@@@@@@#....",
        "....#@@@@@@##@@@@@@#....",
        "....#@@@@@@@@@@@@@@#....",
        ".....#@@@@@@@@@@@@#.....",
        "......#@@@@@@@@@@#......",
        "......#@@@@@@@@@@#......",
        ".....#@@@@@@@@@@@@#.....",
        ".....#@@@@@@@@@@@@#.....",
        "....#@@@@@@@@@@@@@@#....",
        "....#@@@@@@@@@@@@@@#....",
        "....################....",
        "........................",
        "........................",
        "........................",
        "........................",
        "........................",
    },
};

constexpr int kSpriteSz = 24;
constexpr int kSqPx = 38;
constexpr int kBoardPx = kSqPx * 8; // 304

class ChessView : public GameView {
public:
  void mount(lv_obj_t *root, GameHost host) override {
    root_ = root;
    host_ = host;
    buildSprites();
    showSetup();
  }

  void unmount() override {
    closePromoOverlay();
    stopTimers();
    freeSprites();
    root_ = nullptr;
  }

  void onPause() override {
    paused_ = true;
    if (clockTimer_) lv_timer_pause(clockTimer_);
    if (aiTimer_) lv_timer_pause(aiTimer_);
  }

  void onResume() override {
    paused_ = false;
    lastTick_ = lv_tick_get();
    if (clockTimer_) lv_timer_resume(clockTimer_);
    if (aiTimer_) lv_timer_resume(aiTimer_);
  }

  bool onBack() override {
    if (promoOverlay_) {
      closePromoOverlay();
      return true;
    }
    if (inGame_) {
      if (!game_.isOver()) {
        Ui::confirm("Leave match?", "Return to Chess setup? The current game will end.", "Leave",
                    [](void *ud) { static_cast<ChessView *>(ud)->showSetup(); }, this, true);
      } else {
        showSetup();
      }
      return true;
    }
    return false;
  }

private:
  lv_obj_t *root_ = nullptr;
  GameHost host_{};

  // Setup selections
  static constexpr int kModeCount = 5;
  static constexpr int kModeElo[kModeCount] = {0, 200, 500, 750, 1000};
  int presetIdx_ = 4; // Default: Blitz 3 | 2
  int mode_ = 0;      // 0 = 2P Local, 1 = 200 Elo, 2 = 500 Elo, 3 = 750 Elo, 4 = 1000 Elo
  int8_t humanSide_ = 1;

  // Active game state
  bool inGame_ = false;
  bool flipped_ = false;
  bool paused_ = false;
  ChessGame game_;
  ChessClock clock_;
  int selSq_ = -1;
  uint8_t legalMask_[64] = {0}; // 0=none, 1=quiet, 2=capture
  int pendingPromoFrom_ = -1;
  int pendingPromoTo_ = -1;
  int8_t pendingPromoChoice_ = 0;
  uint32_t lastTick_ = 0;

  // Widgets
  lv_obj_t *presetBtns_[kChessTimePresetCount] = {nullptr};
  lv_obj_t *modeBtns_[kModeCount] = {nullptr};
  lv_obj_t *sideBtns_[2] = {nullptr};
  lv_obj_t *sideRow_ = nullptr;

  lv_obj_t *sqObjs_[64] = {nullptr};
  lv_obj_t *sqImgs_[64] = {nullptr};
  lv_obj_t *sqDots_[64] = {nullptr};
  lv_obj_t *topName_ = nullptr;
  lv_obj_t *topMat_ = nullptr;
  lv_obj_t *topClockBox_ = nullptr;
  lv_obj_t *topClockLbl_ = nullptr;
  lv_obj_t *botName_ = nullptr;
  lv_obj_t *botMat_ = nullptr;
  lv_obj_t *botClockBox_ = nullptr;
  lv_obj_t *botClockLbl_ = nullptr;
  lv_obj_t *statusLbl_ = nullptr;
  lv_obj_t *promoOverlay_ = nullptr;

  lv_timer_t *clockTimer_ = nullptr;
  lv_timer_t *aiTimer_ = nullptr;

  // Sprites: [0..5]=White P..K, [6..11]=Black P..K
  uint8_t *spriteBufs_[12] = {nullptr};
  lv_img_dsc_t spriteDsc_[12];

  struct IdxCtx {
    ChessView *self;
    int idx;
  };
  IdxCtx presetCtx_[kChessTimePresetCount];
  IdxCtx modeCtx_[kModeCount];
  IdxCtx sideCtx_[2];
  IdxCtx sqCtx_[64];
  IdxCtx promoCtx_[4];

  void stopTimers() {
    if (clockTimer_) {
      lv_timer_del(clockTimer_);
      clockTimer_ = nullptr;
    }
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
  }

  void buildSprites() {
    size_t sz = (size_t)kSpriteSz * kSpriteSz * LV_IMG_PX_SIZE_ALPHA_BYTE;
    for (int sideIdx = 0; sideIdx < 2; ++sideIdx) {
      lv_color_t fill = sideIdx == 0 ? lv_color_hex(0xFFFDF5) : lv_color_hex(0x1D2026);
      lv_color_t edge = sideIdx == 0 ? lv_color_hex(0x1B1D22) : lv_color_hex(0xE8ECEF);
      for (int t = 0; t < 6; ++t) {
        int idx = sideIdx * 6 + t;
        uint8_t *buf = static_cast<uint8_t *>(heap_caps_calloc(1, sz, MALLOC_CAP_SPIRAM));
        spriteBufs_[idx] = buf;
        memset(&spriteDsc_[idx], 0, sizeof(lv_img_dsc_t));
        if (!buf) continue;
        for (int y = 0; y < kSpriteSz; ++y) {
          const char *row = kPieceArt[t][y];
          for (int x = 0; x < kSpriteSz; ++x) {
            char ch = row[x];
            uint8_t *px = buf + (y * kSpriteSz + x) * LV_IMG_PX_SIZE_ALPHA_BYTE;
            if (ch == '@' || ch == '#') {
              lv_color_t col = (ch == '@') ? fill : edge;
              memcpy(px, &col, sizeof(lv_color_t));
              px[LV_IMG_PX_SIZE_ALPHA_BYTE - 1] = LV_OPA_COVER;
            }
          }
        }
        spriteDsc_[idx].header.w = kSpriteSz;
        spriteDsc_[idx].header.h = kSpriteSz;
        spriteDsc_[idx].header.cf = LV_IMG_CF_TRUE_COLOR_ALPHA;
        spriteDsc_[idx].data_size = (uint32_t)sz;
        spriteDsc_[idx].data = buf;
      }
    }
  }

  void freeSprites() {
    for (int i = 0; i < 12; ++i) {
      if (spriteBufs_[i]) {
        heap_caps_free(spriteBufs_[i]);
        spriteBufs_[i] = nullptr;
      }
    }
  }

  const lv_img_dsc_t *spriteForPiece(int8_t p) const {
    if (p == 0) return nullptr;
    int t = (p > 0 ? p : -p) - 1;
    if (t < 0 || t > 5) return nullptr;
    int idx = (p > 0 ? 0 : 6) + t;
    return spriteBufs_[idx] ? &spriteDsc_[idx] : nullptr;
  }

  // ------------------------------------------------------------------ Setup Screen (Chess.com style)
  void showSetup() {
    stopTimers();
    inGame_ = false;
    promoOverlay_ = nullptr;
    Ui::closeAllModals();
    lv_obj_clean(root_);

    makeGameBar(root_, "Chess",
                [](void *ud) {
                  auto *s = static_cast<ChessView *>(ud);
                  if (s->host_.exitToHub) s->host_.exitToHub(s->host_.ud);
                },
                this);

    lv_obj_t *body = Ui::column(root_, 8);
    lv_obj_set_size(body, 320, 432 - 36);
    lv_obj_set_pos(body, 0, 36);
    lv_obj_set_style_pad_all(body, 10, 0);

    // Time Control section
    Ui::sectionTitle(body, "TIME CONTROL (CHESS.COM)");
    const char *cats[4] = {"Bullet", "Blitz", "Rapid", "Unlimited"};
    for (int c = 0; c < 4; ++c) {
      lv_obj_t *catLbl = Ui::label(body, cats[c], Theme::small());
      lv_obj_set_style_pad_top(catLbl, c == 0 ? 0 : 2, 0);
      lv_obj_t *row = Ui::row(body, 6);
      lv_obj_set_width(row, lv_pct(100));
      for (int i = 0; i < kChessTimePresetCount; ++i) {
        if (strcmp(kChessTimePresets[i].category, cats[c]) != 0) continue;
        presetCtx_[i] = {this, i};
        lv_obj_t *b = Ui::button(row, kChessTimePresets[i].label, i == presetIdx_,
                                 [](void *ud) {
                                   auto *ctx = static_cast<IdxCtx *>(ud);
                                   ctx->self->selectPreset(ctx->idx);
                                 },
                                 &presetCtx_[i]);
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_height(b, 34);
        lv_obj_set_style_pad_hor(b, 4, 0);
        lv_obj_set_style_radius(b, 10, 0);
        presetBtns_[i] = b;
      }
    }

    // Opponent Mode (2P Local + Elo-rated bots)
    Ui::sectionTitle(body, "OPPONENT / BOT ELO");
    const char *mNames[kModeCount] = {"2P Local", "200 Elo", "500 Elo", "750 Elo", "1000 Elo"};
    lv_obj_t *mRow1 = Ui::row(body, 6);
    lv_obj_set_width(mRow1, lv_pct(100));
    lv_obj_t *mRow2 = Ui::row(body, 6);
    lv_obj_set_width(mRow2, lv_pct(100));
    for (int i = 0; i < kModeCount; ++i) {
      modeCtx_[i] = {this, i};
      lv_obj_t *b = Ui::button(i < 3 ? mRow1 : mRow2, mNames[i], i == mode_,
                               [](void *ud) {
                                 auto *ctx = static_cast<IdxCtx *>(ud);
                                 ctx->self->selectMode(ctx->idx);
                               },
                               &modeCtx_[i]);
      lv_obj_set_flex_grow(b, 1);
      lv_obj_set_height(b, 34);
      lv_obj_set_style_pad_hor(b, 4, 0);
      lv_obj_set_style_radius(b, 10, 0);
      modeBtns_[i] = b;
    }

    // Play as White / Black (shown when vs AI)
    sideRow_ = Ui::row(body, 6);
    lv_obj_set_width(sideRow_, lv_pct(100));
    const char *sNames[2] = {"Play White", "Play Black"};
    for (int i = 0; i < 2; ++i) {
      sideCtx_[i] = {this, i};
      lv_obj_t *b = Ui::button(sideRow_, sNames[i], (i == 0 && humanSide_ > 0) || (i == 1 && humanSide_ < 0),
                               [](void *ud) {
                                 auto *ctx = static_cast<IdxCtx *>(ud);
                                 ctx->self->selectSide(ctx->idx == 0 ? 1 : -1);
                               },
                               &sideCtx_[i]);
      lv_obj_set_flex_grow(b, 1);
      lv_obj_set_height(b, 34);
      sideBtns_[i] = b;
    }
    if (mode_ == 0) lv_obj_add_flag(sideRow_, LV_OBJ_FLAG_HIDDEN);

    // Play CTA
    lv_obj_t *playBtn = Ui::button(body, "Play Chess", true,
                                   [](void *ud) { static_cast<ChessView *>(ud)->startGame(); }, this);
    lv_obj_set_width(playBtn, lv_pct(100));
    lv_obj_set_height(playBtn, 44);
  }

  void selectPreset(int idx) {
    presetIdx_ = idx;
    for (int i = 0; i < kChessTimePresetCount; ++i)
      if (presetBtns_[i]) Ui::styleAsAccent(presetBtns_[i], i == presetIdx_);
  }

  void selectMode(int m) {
    mode_ = m;
    for (int i = 0; i < kModeCount; ++i)
      if (modeBtns_[i]) Ui::styleAsAccent(modeBtns_[i], i == mode_);
    if (sideRow_) {
      if (mode_ == 0) lv_obj_add_flag(sideRow_, LV_OBJ_FLAG_HIDDEN);
      else lv_obj_clear_flag(sideRow_, LV_OBJ_FLAG_HIDDEN);
    }
  }

  void selectSide(int8_t s) {
    humanSide_ = s;
    if (sideBtns_[0]) Ui::styleAsAccent(sideBtns_[0], humanSide_ > 0);
    if (sideBtns_[1]) Ui::styleAsAccent(sideBtns_[1], humanSide_ < 0);
  }

  // ------------------------------------------------------------------ Live Game Screen
  void makeClockRow(lv_obj_t *parent, lv_coord_t y, lv_obj_t *&nameLbl, lv_obj_t *&matLbl, lv_obj_t *&clkBox,
                    lv_obj_t *&clkLbl) {
    lv_obj_t *bar = Ui::plain(parent);
    lv_obj_set_size(bar, 304, 34);
    lv_obj_set_pos(bar, 8, y);

    nameLbl = lv_label_create(bar);
    lv_obj_add_style(nameLbl, Theme::text(), 0);
    lv_obj_set_style_text_font(nameLbl, Theme::font14(), 0);
    lv_obj_align(nameLbl, LV_ALIGN_LEFT_MID, 2, 0);

    matLbl = lv_label_create(bar);
    lv_obj_add_style(matLbl, Theme::small(), 0);
    lv_obj_align(matLbl, LV_ALIGN_LEFT_MID, 128, 0);

    clkBox = lv_obj_create(bar);
    lv_obj_remove_style_all(clkBox);
    lv_obj_set_size(clkBox, 88, 30);
    lv_obj_set_style_radius(clkBox, 8, 0);
    lv_obj_set_style_bg_opa(clkBox, LV_OPA_COVER, 0);
    lv_obj_align(clkBox, LV_ALIGN_RIGHT_MID, 0, 0);

    clkLbl = lv_label_create(clkBox);
    lv_obj_set_style_text_font(clkLbl, Theme::font16(), 0);
    lv_obj_center(clkLbl);
  }

  void startGame() {
    stopTimers();
    Ui::closeAllModals();
    lv_obj_clean(root_);
    promoOverlay_ = nullptr;

    game_.reset();
    const auto &pr = kChessTimePresets[presetIdx_];
    clock_.configure(pr.baseSec, pr.incSec);
    flipped_ = (mode_ > 0 && humanSide_ < 0);
    selSq_ = -1;
    memset(legalMask_, 0, sizeof(legalMask_));
    inGame_ = true;

    char barTitle[36];
    snprintf(barTitle, sizeof(barTitle), "Chess - %s", pr.label);
    makeGameBar(root_, barTitle,
                [](void *ud) { static_cast<ChessView *>(ud)->onBack(); }, this, "Menu",
                [](void *ud) { static_cast<ChessView *>(ud)->openMenu(); }, this);

    // Layout: 36 bar + 36 top + 304 board + 36 bottom + 20 status = 432 px!
    makeClockRow(root_, 37, topName_, topMat_, topClockBox_, topClockLbl_);

    lv_obj_t *board = Ui::plain(root_);
    lv_obj_set_size(board, kBoardPx, kBoardPx);
    lv_obj_set_pos(board, 8, 74);
    lv_obj_set_style_radius(board, 4, 0);
    lv_obj_set_style_clip_corner(board, true, 0);

    for (int i = 0; i < 64; ++i) {
      int dr = i >> 3;
      int dc = i & 7;
      lv_obj_t *sq = lv_obj_create(board);
      lv_obj_remove_style_all(sq);
      lv_obj_set_size(sq, kSqPx, kSqPx);
      lv_obj_set_pos(sq, dc * kSqPx, dr * kSqPx);
      lv_obj_set_style_bg_opa(sq, LV_OPA_COVER, 0);
      lv_obj_add_flag(sq, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_clear_flag(sq, LV_OBJ_FLAG_SCROLLABLE);

      sqCtx_[i] = {this, i};
      lv_obj_add_event_cb(
          sq,
          [](lv_event_t *e) {
            auto *ctx = static_cast<IdxCtx *>(lv_event_get_user_data(e));
            ctx->self->onSquareTap(ctx->idx);
          },
          LV_EVENT_CLICKED, &sqCtx_[i]);

      lv_obj_t *img = lv_img_create(sq);
      lv_obj_center(img);
      lv_obj_clear_flag(img, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_add_flag(img, LV_OBJ_FLAG_HIDDEN);

      lv_obj_t *dot = lv_obj_create(sq);
      lv_obj_remove_style_all(dot);
      lv_obj_center(dot);
      lv_obj_clear_flag(dot, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);

      sqObjs_[i] = sq;
      sqImgs_[i] = img;
      sqDots_[i] = dot;
    }

    makeClockRow(root_, 380, botName_, botMat_, botClockBox_, botClockLbl_);

    statusLbl_ = lv_label_create(root_);
    lv_obj_add_style(statusLbl_, Theme::small(), 0);
    lv_obj_set_width(statusLbl_, 304);
    lv_obj_set_style_text_align(statusLbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(statusLbl_, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(statusLbl_, 8, 415);

    refreshBoard("White to move");

    lastTick_ = lv_tick_get();
    clockTimer_ = lv_timer_create([](lv_timer_t *t) { static_cast<ChessView *>(t->user_data)->onClockTick(); }, 100,
                                  this);
    maybeScheduleAi();
  }

  int displayToBoardSq(int dispIdx) const { return flipped_ ? (63 - dispIdx) : dispIdx; }

  bool isHumanTurn() const {
    if (game_.isOver()) return false;
    if (mode_ == 0) return true;
    return game_.side == humanSide_;
  }

  void openMenu() {
    static const char *const kItems[4] = {"Flip Board", "Offer Draw", "Resign", "New Setup / Timer"};
    Ui::actionSheet("Chess Menu", kItems, 4,
                    [](void *ud, int idx) {
                      auto *s = static_cast<ChessView *>(ud);
                      if (idx == 0) {
                        s->flipped_ = !s->flipped_;
                        s->refreshBoard(nullptr);
                      } else if (idx == 1 && !s->game_.isOver()) {
                        s->game_.agreeDraw();
                        s->onGameFinished();
                      } else if (idx == 2 && !s->game_.isOver()) {
                        s->game_.resign(s->game_.side);
                        s->onGameFinished();
                      } else if (idx == 3) {
                        s->showSetup();
                      }
                    },
                    this);
  }

  void computeLegalMask() {
    memset(legalMask_, 0, sizeof(legalMask_));
    if (selSq_ < 0 || game_.isOver()) return;
    ChessMove moves[32];
    int n = game_.legalMovesFrom(selSq_, moves, 32);
    for (int i = 0; i < n; ++i) {
      legalMask_[moves[i].to] = (moves[i].flags & oslogic::CMF_CAPTURE) ? 2 : 1;
    }
  }

  void onSquareTap(int dispIdx) {
    if (promoOverlay_ || !isHumanTurn()) return;
    int bSq = displayToBoardSq(dispIdx);
    int8_t p = game_.sq[bSq];

    if (selSq_ >= 0) {
      if (bSq == selSq_) {
        selSq_ = -1;
        computeLegalMask();
        refreshBoard(nullptr);
        return;
      }
      // Attempt move if legal
      if (legalMask_[bSq] != 0) {
        if (game_.needsPromotion(selSq_, bSq)) {
          showPromoOverlay(selSq_, bSq);
          return;
        }
        commitMove(selSq_, bSq, 5);
        return;
      }
      // Re-select another friendly piece
      if (p != 0 && ChessGame::pieceColor(p) == game_.side) {
        selSq_ = bSq;
        computeLegalMask();
        refreshBoard(nullptr);
        return;
      }
      // ILLEGAL MOVE ATTEMPT -> Strictly blocked with feedback!
      AudioService::playTone(190, 45, 35);
      if (game_.inCheck(game_.side)) {
        refreshBoard("Illegal move - King is in check!");
      } else {
        refreshBoard("Illegal move blocked");
      }
      return;
    }

    if (p != 0 && ChessGame::pieceColor(p) == game_.side) {
      selSq_ = bSq;
      computeLegalMask();
      if (!hasAnyInMask()) {
        AudioService::playTone(210, 35, 25);
        refreshBoard(game_.inCheck(game_.side) ? "Piece cannot resolve check" : "No legal moves for piece");
      } else {
        refreshBoard(nullptr);
      }
    }
  }

  bool hasAnyInMask() const {
    for (int i = 0; i < 64; ++i)
      if (legalMask_[i]) return true;
    return false;
  }

  void commitMove(int from, int to, int8_t promo) {
    int8_t mover = game_.side;
    bool wasCap = (game_.sq[to] != 0) || (to == game_.epSq && ChessGame::pieceType(game_.sq[from]) == 1);
    if (!game_.makeMove(from, to, promo)) {
      AudioService::playTone(190, 45, 35);
      refreshBoard("Illegal move blocked");
      return;
    }
    clock_.addIncrement(mover);
    selSq_ = -1;
    memset(legalMask_, 0, sizeof(legalMask_));

    if (game_.isOver()) {
      onGameFinished();
      return;
    }

    if (game_.inCheck(game_.side)) {
      AudioService::playTone(880, 70, 55);
      refreshBoard(game_.side > 0 ? "Check! White to move" : "Check! Black to move");
    } else {
      AudioService::playTone(wasCap ? 520 : 660, 28, 35);
      refreshBoard(game_.side > 0 ? "White to move" : "Black to move");
    }
    maybeScheduleAi();
  }

  static void asyncDismissPromo(void *ud) {
    static_cast<ChessView *>(ud)->closePromoOverlay();
  }

  static void asyncCommitPromo(void *ud) {
    auto *s = static_cast<ChessView *>(ud);
    int f = s->pendingPromoFrom_;
    int t = s->pendingPromoTo_;
    int8_t pr = s->pendingPromoChoice_;
    s->closePromoOverlay();
    if (f >= 0 && t >= 0 && pr >= 2 && pr <= 5) {
      s->commitMove(f, t, pr);
    }
  }

  void showPromoOverlay(int from, int to) {
    closePromoOverlay();
    pendingPromoFrom_ = from;
    pendingPromoTo_ = to;
    pendingPromoChoice_ = 0;
    promoOverlay_ = lv_obj_create(root_);
    lv_obj_remove_style_all(promoOverlay_);
    lv_obj_set_size(promoOverlay_, 320, 432);
    lv_obj_set_pos(promoOverlay_, 0, 0);
    lv_obj_set_style_bg_color(promoOverlay_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(promoOverlay_, LV_OPA_60, 0);
    lv_obj_add_flag(promoOverlay_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        promoOverlay_,
        [](lv_event_t *e) {
          if (lv_event_get_target(e) != lv_event_get_current_target(e)) return;
          auto *s = static_cast<ChessView *>(lv_event_get_user_data(e));
          lv_async_call(asyncDismissPromo, s);
        },
        LV_EVENT_CLICKED, this);

    lv_obj_t *card = Ui::card(promoOverlay_);
    lv_obj_set_size(card, 260, 114);
    lv_obj_center(card);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(card, 10, 0);

    Ui::label(card, "Promote Pawn to:", Theme::text());
    lv_obj_t *row = Ui::row(card, 8);
    static constexpr int8_t kChoices[4] = {5, 4, 3, 2}; // Q, R, B, N
    for (int i = 0; i < 4; ++i) {
      promoCtx_[i] = {this, kChoices[i]};
      lv_obj_t *b = lv_obj_create(row);
      lv_obj_remove_style_all(b);
      lv_obj_add_style(b, Theme::tile(), 0);
      lv_obj_add_style(b, Theme::tilePressed(), LV_STATE_PRESSED);
      lv_obj_set_size(b, 50, 50);
      lv_obj_set_style_radius(b, 10, 0);
      lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_t *img = lv_img_create(b);
      const lv_img_dsc_t *d = spriteForPiece((int8_t)(game_.side * kChoices[i]));
      if (d) lv_img_set_src(img, d);
      lv_obj_center(img);
      lv_obj_clear_flag(img, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_add_event_cb(
          b,
          [](lv_event_t *e) {
            auto *ctx = static_cast<IdxCtx *>(lv_event_get_user_data(e));
            ChessView *s = ctx->self;
            if (s->pendingPromoChoice_ != 0) return; // guard against double-tap
            s->pendingPromoChoice_ = (int8_t)ctx->idx;
            lv_async_call(asyncCommitPromo, s);
          },
          LV_EVENT_CLICKED, &promoCtx_[i]);
    }
  }

  void closePromoOverlay() {
    lv_async_call_cancel(asyncCommitPromo, this);
    lv_async_call_cancel(asyncDismissPromo, this);
    if (promoOverlay_) {
      lv_obj_del(promoOverlay_);
      promoOverlay_ = nullptr;
    }
    pendingPromoFrom_ = pendingPromoTo_ = -1;
    pendingPromoChoice_ = 0;
  }

  void maybeScheduleAi() {
    if (game_.isOver() || mode_ == 0 || game_.side == humanSide_) return;
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    refreshBoard("AI thinking...");
    aiTimer_ = lv_timer_create(
        [](lv_timer_t *t) {
          auto *s = static_cast<ChessView *>(t->user_data);
          lv_timer_del(s->aiTimer_);
          s->aiTimer_ = nullptr;
          s->doAiMove();
        },
        180, this);
  }

  void doAiMove() {
    if (game_.isOver() || mode_ == 0 || game_.side == humanSide_) return;
    ChessMove mv;
    int elo = (mode_ >= 1 && mode_ < kModeCount) ? kModeElo[mode_] : 750;
    if (game_.chooseAiMove(elo, Kit::randBelow(0xFFFFFFFFu), mv)) {
      commitMove(mv.from, mv.to, mv.promo ? mv.promo : 5);
    }
  }

  void onClockTick() {
    if (paused_ || !inGame_ || game_.isOver() || !clock_.enabled) {
      lastTick_ = lv_tick_get();
      return;
    }
    uint32_t now = lv_tick_get();
    uint32_t dt = (uint32_t)(int32_t)(now - lastTick_);
    lastTick_ = now;
    if (dt > 500) dt = 500;
    if (clock_.tick(game_.side, dt)) {
      game_.flagTimeout(game_.side);
      onGameFinished();
      return;
    }
    updateClockWidgets();
  }

  const char *statusText() const {
    switch (game_.status) {
    case ChessStatus::CheckmateWhiteWon: return "Checkmate! White wins!";
    case ChessStatus::CheckmateBlackWon: return "Checkmate! Black wins!";
    case ChessStatus::Stalemate: return "Draw by Stalemate";
    case ChessStatus::Draw50Move: return "Draw (50-move rule)";
    case ChessStatus::DrawInsufficient: return "Draw (Insufficient material)";
    case ChessStatus::DrawRepetition: return "Draw (3-fold repetition)";
    case ChessStatus::TimeoutWhiteWon: return "Time out! White wins!";
    case ChessStatus::TimeoutBlackWon: return "Time out! Black wins!";
    case ChessStatus::TimeoutDraw: return "Time out - Draw (No mating material)";
    case ChessStatus::ResignWhiteWon: return "Black resigned - White wins!";
    case ChessStatus::ResignBlackWon: return "White resigned - Black wins!";
    case ChessStatus::DrawAgreed: return "Draw by agreement";
    default: return game_.side > 0 ? "White to move" : "Black to move";
    }
  }

  void onGameFinished() {
    if (aiTimer_) {
      lv_timer_del(aiTimer_);
      aiTimer_ = nullptr;
    }
    closePromoOverlay();
    AudioService::playSequence(SoundId::Success);
    const char *msg = statusText();
    refreshBoard(msg);
    Ui::choice("Game Over", msg, "Rematch", "Setup",
               [](void *ud, int ans) {
                 auto *s = static_cast<ChessView *>(ud);
                 if (ans == 1) s->startGame();
                 else if (ans == 0) s->showSetup();
               },
               this);
  }

  void updateClockWidgets() {
    int8_t topSide = flipped_ ? 1 : -1;
    int8_t botSide = (int8_t)-topSide;

    auto paintClock = [&](int8_t side, lv_obj_t *box, lv_obj_t *lbl) {
      if (!box || !lbl) return;
      char buf[16];
      int32_t ms = clock_.forSide(side);
      ChessClock::format(ms, buf, sizeof(buf));
      lv_label_set_text(lbl, buf);
      bool active = !game_.isOver() && game_.side == side;
      bool low = clock_.enabled && ms >= 0 && ms < 20000;
      if (low && active) {
        lv_obj_set_style_bg_color(box, lv_color_hex(0xD9383A), 0);
        lv_obj_set_style_text_color(lbl, lv_color_white(), 0);
      } else if (active) {
        lv_obj_set_style_bg_color(box, Theme::pal().accent, 0);
        lv_obj_set_style_text_color(lbl, Theme::pal().ink, 0);
      } else {
        lv_obj_set_style_bg_color(box, Theme::pal().tile, 0);
        lv_obj_set_style_text_color(lbl, Theme::pal().muted, 0);
      }
    };
    paintClock(topSide, topClockBox_, topClockLbl_);
    paintClock(botSide, botClockBox_, botClockLbl_);
  }

  void refreshBoard(const char *overrideStatus) {
    int8_t topSide = flipped_ ? 1 : -1;
    int8_t botSide = (int8_t)-topSide;
    auto labelFor = [&](int8_t s, char out[20]) {
      if (mode_ == 0) {
        strlcpy(out, s > 0 ? "White" : "Black", 20);
      } else if (s == humanSide_) {
        strlcpy(out, s > 0 ? "You (White)" : "You (Black)", 20);
      } else {
        int elo = (mode_ >= 1 && mode_ < kModeCount) ? kModeElo[mode_] : 750;
        snprintf(out, 20, "Bot (%d Elo)", elo);
      }
    };
    char topStr[20], botStr[20];
    labelFor(topSide, topStr);
    labelFor(botSide, botStr);
    lv_label_set_text(topName_, topStr);
    lv_label_set_text(botName_, botStr);

    int mat = game_.materialBalance();
    char mTop[12] = "", mBot[12] = "";
    int topAdv = topSide > 0 ? mat : -mat;
    if (topAdv > 0) snprintf(mTop, sizeof(mTop), "+%d", topAdv);
    else if (topAdv < 0) snprintf(mBot, sizeof(mBot), "+%d", -topAdv);
    lv_label_set_text(topMat_, mTop);
    lv_label_set_text(botMat_, mBot);

    int checkKingSq = game_.inCheck(game_.side) ? game_.kingSquare(game_.side) : -1;

    for (int disp = 0; disp < 64; ++disp) {
      int bSq = displayToBoardSq(disp);
      int r = bSq >> 3, c = bSq & 7;
      bool light = ((r + c) & 1) == 0;
      lv_color_t bg = light ? lv_color_hex(0xEEEED2) : lv_color_hex(0x769656);
      if (bSq == game_.lastFrom || bSq == game_.lastTo) {
        bg = light ? lv_color_hex(0xF6F669) : lv_color_hex(0xBACA2B);
      }
      if (bSq == selSq_) bg = lv_color_hex(0xF6EA48);
      if (bSq == checkKingSq) bg = lv_color_hex(0xE04646);
      lv_obj_set_style_bg_color(sqObjs_[disp], bg, 0);

      const lv_img_dsc_t *sp = spriteForPiece(game_.sq[bSq]);
      if (sp) {
        lv_img_set_src(sqImgs_[disp], sp);
        lv_obj_clear_flag(sqImgs_[disp], LV_OBJ_FLAG_HIDDEN);
      } else {
        lv_obj_add_flag(sqImgs_[disp], LV_OBJ_FLAG_HIDDEN);
      }

      uint8_t lm = legalMask_[bSq];
      lv_obj_t *dot = sqDots_[disp];
      if (lm == 1) {
        lv_obj_set_size(dot, 12, 12);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, lv_color_hex(0x1E241E), 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_30, 0);
        lv_obj_set_style_border_width(dot, 0, 0);
        lv_obj_clear_flag(dot, LV_OBJ_FLAG_HIDDEN);
      } else if (lm == 2) {
        lv_obj_set_size(dot, 34, 34);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_color(dot, lv_color_hex(0x1E241E), 0);
        lv_obj_set_style_border_opa(dot, LV_OPA_40, 0);
        lv_obj_set_style_border_width(dot, 4, 0);
        lv_obj_clear_flag(dot, LV_OBJ_FLAG_HIDDEN);
      } else {
        lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);
      }
    }

    updateClockWidgets();
    if (overrideStatus) lv_label_set_text(statusLbl_, overrideStatus);
  }
};

} // namespace

GameView *createChessView() { return new (std::nothrow) ChessView(); }

} // namespace gamesui
