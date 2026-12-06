// Sleep timer: a card with what is left (or Off), 15 / 30 / 45 / 60 minutes,
// End of track (not for radio), Off, and the Fade out switch.
#include <new>
#include <stdio.h>
#include <string.h>

#include "Music/MusicPlayer.h"
#include "Music/MusicStyle.h"
#include "MusicScreen.h"
#include "Theme.h"
#include "Toast.h"
#include "VectorIcons.h"

namespace {

class SleepScreen : public MusicScreen {
public:
  void build(lv_obj_t *parent, const ScreenArgs &, MusicNav &nav) override {
    nav_ = &nav;
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    MStyle::topGlow(parent);
    MStyle::header(parent, "Sleep timer", nullptr, true, [](void *ud) { static_cast<MusicNav *>(ud)->back(); }, &nav);
    lv_obj_t *body = MusicUi::body(parent);

    lv_obj_t *card = MStyle::card(body);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(card, 4, 0);
    VectorIcons::create(card, IconId::Timer, 40, MStyle::iconAccent());
    big_ = Ui::label(card, "", Theme::big());
    sub_ = Ui::label(card, "", MStyle::sub());

    struct Opt {
      const char *text;
      int mins; // -1 end of track
    };
    static const Opt opts[] = {{"15 minutes", 15}, {"30 minutes", 30}, {"45 minutes", 45},
                               {"60 minutes", 60}, {"End of track", -1}, {"Off", 0}};
    int sel = !MusicPlayer::sleepOn() ? 0 : (MusicPlayer::sleepEndOfTrack() ? -1 : (int)MusicPlayer::sleepMinutes());
    lv_obj_t *list = MStyle::card(body);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_ver(list, 2, 0);
    for (const Opt &o : opts) {
      if (o.mins < 0 && MusicPlayer::radio()) continue; // a stream has no end
      Ui::RowOpts ro;
      ro.right = o.mins == sel ? LV_SYMBOL_OK : nullptr;
      lv_obj_t *r = Ui::listRow(list, o.text, ro, nullptr, nullptr);
      if (o.mins == sel) {
        lv_obj_set_style_text_color(Ui::rowRight(r), Theme::pal().accent, 0);
        lv_obj_set_style_text_color(Ui::rowTitle(r), Theme::pal().accent, 0);
      }
      lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_set_user_data(r, (void *)(intptr_t)o.mins);
      lv_obj_add_event_cb(
          r,
          [](lv_event_t *e) {
            int m = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e));
            if (m < 0) MusicPlayer::setSleepEndOfTrack();
            else MusicPlayer::setSleepMinutes((uint32_t)m);
            if (m != 0 && !MusicPlayer::active()) Toast::show(ToastKind::Info, "The timer runs now; play some music");
            static_cast<MusicNav *>(lv_event_get_user_data(e))->reload();
          },
          LV_EVENT_CLICKED, &nav);
    }
    lv_obj_t *fade = MStyle::card(body);
    lv_obj_set_style_pad_ver(fade, 2, 0);
    Ui::toggleRow(fade, "Fade out", MusicPlayer::fade(), [](void *, int on) { MusicPlayer::setFade(on != 0); }, nullptr);
    Ui::labelWrap(body, "Fade out lowers the volume over the last 20 seconds, then pauses the music.", MStyle::muted());
    tick(0);
  }

  void tick(uint32_t) override {
    char big[16], sub[48];
    if (!MusicPlayer::sleepOn()) {
      strlcpy(big, "Off", sizeof(big));
      strlcpy(sub, "Music plays until you stop it", sizeof(sub));
    } else if (MusicPlayer::sleepEndOfTrack()) {
      strlcpy(big, "End of track", sizeof(big));
      strlcpy(sub, "Music stops when this song ends", sizeof(sub));
    } else {
      MusicLib::fmtDuration(MusicPlayer::sleepLeftMs() + 999, big, sizeof(big));
      strlcpy(sub, "until the music pauses", sizeof(sub));
    }
    if (strcmp(lv_label_get_text(big_), big)) lv_label_set_text(big_, big);
    if (strcmp(lv_label_get_text(sub_), sub)) lv_label_set_text(sub_, sub);
  }

private:
  lv_obj_t *big_ = nullptr, *sub_ = nullptr;
};

} // namespace

MusicScreen *newSleepScreen() { return new (std::nothrow) SleepScreen(); }
