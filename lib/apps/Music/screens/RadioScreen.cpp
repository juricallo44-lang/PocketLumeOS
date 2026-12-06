// Radio: tabs Stations (the built-in list) and My streams (the owner's own);
// favourites are pinned first. Tap a row to play it; the row menu offers
// Favourite, and for own streams Edit, Delete, Move up and Move down; + adds a
// stream (name, then URL). Without Wi-Fi the screen says so and offers the
// Wi-Fi settings.
#include <new>
#include <stdio.h>
#include <string.h>

#include "AppManager.h"
#include "Music/MusicPlayer.h"
#include "Music/MusicStyle.h"
#include "Music/RadioStore.h"
#include "MusicScreen.h"
#include "RadioStream.h"
#include "SystemState.h"
#include "Theme.h"
#include "Toast.h"
#include "VectorIcons.h"

namespace {

constexpr int kRows = oslogic::kMaxStations;

class RadioScreen : public MusicScreen {
public:
  void build(lv_obj_t *parent, const ScreenArgs &, MusicNav &nav) override {
    nav_ = &nav;
    RadioStore::begin();
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    MStyle::topGlow(parent);
    lv_obj_t *h = MStyle::header(parent, "Radio", "Internet radio", true,
                                 [](void *ud) { static_cast<MusicNav *>(ud)->back(); }, &nav);
    MStyle::iconButton(MStyle::headerActions(h), IconId::Plus, 40, [](void *ud) { static_cast<RadioScreen *>(ud)->addStream(); },
                       this);
    lv_obj_t *body = MusicUi::body(parent);

    wifi_ = MStyle::card(body);
    lv_obj_set_flex_flow(wifi_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(wifi_, 8, 0);
    wifiText_ = Ui::labelWrap(wifi_, "", nullptr);
    lv_obj_t *wb = Ui::button(wifi_, LV_SYMBOL_WIFI " Wi-Fi settings", true,
                              [](void *) { AppManager::launch(AppId::Settings, makeIntent("page", "wifi")); }, nullptr);
    lv_obj_set_width(wb, lv_pct(100));

    static const char *const tabs[] = {"Stations", "My streams"};
    Ui::tabs(body, tabs, 2, s_tab,
             [](void *ud, int k) {
               s_tab = k;
               static_cast<RadioScreen *>(ud)->fill();
             },
             this);
    list_ = Ui::plain(body);
    lv_obj_set_size(list_, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(list_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list_, 4, 0);
    fill();
    tick(0);
  }

  void tick(uint32_t) override {
    SystemStateData d = SystemState::snapshot();
    int w = !d.wifiEnabled ? 1 : !d.wifiConnected ? 2 : 0;
    if (w != wifiState_) {
      wifiState_ = w;
      lv_label_set_text(wifiText_, w == 1   ? "Wi-Fi is off. Turn it on to listen to the radio."
                                   : w == 2 ? "Not connected to Wi-Fi. Connect to a network to listen to the radio."
                                            : "");
      if (w) lv_obj_clear_flag(wifi_, LV_OBJ_FLAG_HIDDEN);
      else lv_obj_add_flag(wifi_, LV_OBJ_FLAG_HIDDEN);
    }
    uint32_t sig = MusicPlayer::changes() ^ (RadioStream::generation() << 8) ^ (MusicPlayer::playing() ? 1u : 0u);
    if (sig != sig_) {
      sig_ = sig;
      paint();
    }
  }

private:
  static int s_tab;

  const oslogic::StationList *stations() const { return RadioStore::list(); }

  bool inTab(const oslogic::Station &s) const { return s_tab == 0 ? s.builtIn : !s.builtIn; }

  void fill() {
    lv_obj_clean(list_);
    nRows_ = 0;
    const oslogic::StationList *l = stations();
    if (!l) {
      Ui::emptyState(list_, IconId::Radio, "Not enough memory for the station list.");
      return;
    }
    for (int i = 0; i < l->count() && nRows_ < kRows; ++i) {
      if (!inTab(l->at(i))) continue;
      index_[nRows_] = i;
      rows_[nRows_] = row(l->at(i), nRows_);
      ++nRows_;
    }
    if (!nRows_)
      Ui::emptyState(list_, IconId::Radio,
                     s_tab ? "No streams of your own yet. Tap + to add one by its URL." : "No stations.");
    sig_ = ~sig_;
    paint();
  }

  lv_obj_t *row(const oslogic::Station &s, int k) {
    lv_obj_t *r = lv_obj_create(list_);
    lv_obj_remove_style_all(r);
    lv_obj_add_style(r, MStyle::glass(), 0);
    lv_obj_add_style(r, Theme::btnPressed(), LV_STATE_PRESSED);
    lv_obj_set_size(r, lv_pct(100), 60);
    lv_obj_set_style_pad_ver(r, 0, 0);
    lv_obj_set_style_pad_hor(r, 10, 0);
    lv_obj_set_style_pad_column(r, 10, 0);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(r, (void *)(intptr_t)k);
    lv_obj_add_event_cb(r, [](lv_event_t *e) { self(e)->tapped(posOf(e)); }, LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(
        r,
        [](lv_event_t *e) {
          lv_indev_wait_release(lv_indev_get_act());
          self(e)->menu(posOf(e));
        },
        LV_EVENT_LONG_PRESSED, this);
    VectorIcons::create(r, s.fav ? IconId::HeartFilled : IconId::Radio, 24, MStyle::iconAccent()); // child 0
    lv_obj_t *col = Ui::plain(r); // child 1
    lv_obj_set_width(col, 10);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 2, 0);
    lv_obj_t *n = Ui::label(col, s.name, nullptr);
    lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
    lv_obj_set_width(n, lv_pct(100));
    lv_obj_t *sub = Ui::label(col, "", MStyle::muted());
    lv_label_set_long_mode(sub, LV_LABEL_LONG_DOT);
    lv_obj_set_width(sub, lv_pct(100));
    lv_obj_t *more = VectorIcons::create(r, IconId::More, 20, MStyle::iconText()); // child 2
    lv_obj_add_flag(more, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(more, 12);
    lv_obj_set_user_data(more, (void *)(intptr_t)k);
    lv_obj_add_event_cb(more, [](lv_event_t *e) { self(e)->menu(posOf(e)); }, LV_EVENT_CLICKED, this);
    lv_obj_t *play = VectorIcons::create(r, IconId::Play, 26, MStyle::iconAccent()); // child 3
    (void)play;
    return r;
  }

  // the playing station: highlighted, its format and state in the subtitle, a pause icon
  void paint() {
    const oslogic::StationList *l = stations();
    if (!l) return;
    int cur = MusicPlayer::station();
    for (int k = 0; k < nRows_; ++k) {
      int i = index_[k];
      if (i >= l->count()) continue;
      bool on = i == cur;
      lv_obj_t *r = rows_[k];
      lv_obj_t *col = lv_obj_get_child(r, 1);
      char sub[64];
      if (on) {
        char f[32];
        MusicUi::radioFormat(f, sizeof(f));
        RadioStream::State st = RadioStream::state();
        const char *what = st == RadioStream::State::Connecting   ? "Connecting..."
                           : st == RadioStream::State::Buffering    ? "Buffering..."
                           : st == RadioStream::State::Reconnecting ? "Reconnecting..."
                           : st == RadioStream::State::Error        ? RadioStream::errorText()
                           : !MusicPlayer::playing()                ? "Paused"
                                                                    : (f[0] ? f : "Live");
        strlcpy(sub, what, sizeof(sub));
      } else {
        const char *u = l->at(i).url;
        const char *host = strstr(u, "://");
        strlcpy(sub, host ? host + 3 : u, sizeof(sub));
        char *slash = strchr(sub, '/');
        if (slash) *slash = 0;
      }
      lv_label_set_text(lv_obj_get_child(col, 1), sub);
      lv_obj_set_style_text_color(lv_obj_get_child(col, 0), on ? Theme::pal().accent : Theme::pal().text, 0);
      lv_obj_remove_style(r, MStyle::glassSelected(), 0);
      if (on) lv_obj_add_style(r, MStyle::glassSelected(), 0);
      lv_obj_set_size(r, lv_pct(100), 60);
      lv_obj_set_style_pad_ver(r, 0, 0);
      lv_obj_set_style_pad_hor(r, 10, 0);
      VectorIcons::setIcon(lv_obj_get_child(r, 3), on && MusicPlayer::playing() ? IconId::Pause : IconId::Play, 26);
    }
  }

  void tapped(int k) {
    if (k < 0 || k >= nRows_) return;
    int i = index_[k];
    if (i == MusicPlayer::station()) {
      MusicPlayer::togglePlay();
      return;
    }
    if (!SystemState::snapshot().wifiConnected) {
      Toast::show(ToastKind::Error, "Connect to Wi-Fi first");
      return;
    }
    if (MusicPlayer::playStation(i)) RadioStore::setLastStation(i);
  }

  void menu(int k) {
    const oslogic::StationList *l = stations();
    if (!l || k < 0 || k >= nRows_) return;
    menuIdx_ = index_[k];
    const oslogic::Station &s = l->at(menuIdx_);
    n_ = 0;
    add(s.fav ? "Remove from favourites" : "Add to favourites", 0);
    if (!s.builtIn) {
      add("Edit", 1);
      add("Delete", 2);
      add("Move up", 3);
      add("Move down", 4);
    }
    Ui::actionSheet(s.name, items_, n_,
                    [](void *ud, int j) { static_cast<RadioScreen *>(ud)->runMenu(j); }, this);
  }

  void add(const char *text, int action) {
    items_[n_] = text;
    actions_[n_++] = action;
  }

  void runMenu(int j) {
    const oslogic::StationList *l = stations();
    if (!l || j < 0 || j >= n_ || menuIdx_ >= l->count()) return;
    int i = menuIdx_;
    switch (actions_[j]) {
    case 0: RadioStore::setFav(i, !l->at(i).fav); break;
    case 1: editStream(i); return;
    case 2:
      Ui::confirm("Delete stream", "Delete this stream from your list?", "Delete",
                  [](void *ud) {
                    auto *s = static_cast<RadioScreen *>(ud);
                    RadioStore::remove(s->menuIdx_);
                    s->fill();
                  },
                  this, true);
      return;
    case 3: RadioStore::move(i, i - 1); break;
    case 4: RadioStore::move(i, i + 1); break;
    }
    fill();
  }

  // + and Edit: the name, then the URL
  void addStream() { askName(-1, ""); }
  void editStream(int i) { askName(i, stations()->at(i).name); }

  void askName(int i, const char *initial) {
    edit_ = i;
    Ui::prompt(i < 0 ? "Stream name" : "Rename stream", initial, "Next",
               [](void *ud, const char *name) {
                 auto *s = static_cast<RadioScreen *>(ud);
                 if (!name[0]) {
                   Toast::show(ToastKind::Error, "Enter a name");
                   return;
                 }
                 strlcpy(s->name_, name, sizeof(s->name_));
                 const char *url = s->edit_ >= 0 ? s->stations()->at(s->edit_).url : "http://";
                 Ui::prompt("Stream URL", url, s->edit_ < 0 ? "Add" : "Save",
                            [](void *u, const char *link) { static_cast<RadioScreen *>(u)->finishEdit(link); }, s);
               },
               this);
  }

  void finishEdit(const char *url) {
    if (!oslogic::validStreamUrl(url)) {
      Toast::show(ToastKind::Error, "Enter an http:// or https:// stream URL");
      return;
    }
    bool ok = edit_ < 0 ? RadioStore::add(name_, url) >= 0 : RadioStore::edit(edit_, name_, url);
    if (!ok) {
      Toast::show(ToastKind::Error, "That stream is already in the list, or the list is full");
      return;
    }
    if (edit_ < 0) s_tab = 1;
    Toast::show(ToastKind::Success, edit_ < 0 ? "Stream added" : "Stream saved");
    nav_->reload();
  }

  static RadioScreen *self(lv_event_t *e) { return static_cast<RadioScreen *>(lv_event_get_user_data(e)); }
  static int posOf(lv_event_t *e) { return (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e)); }

  lv_obj_t *wifi_ = nullptr, *wifiText_ = nullptr, *list_ = nullptr;
  lv_obj_t *rows_[kRows] = {};
  int index_[kRows] = {};
  int nRows_ = 0;
  int wifiState_ = -1;
  uint32_t sig_ = 0;
  const char *items_[5] = {};
  int actions_[5] = {};
  int n_ = 0, menuIdx_ = -1, edit_ = -1;
  char name_[48] = "";
};

int RadioScreen::s_tab = 0;

} // namespace

MusicScreen *newRadioScreen() { return new (std::nothrow) RadioScreen(); }
