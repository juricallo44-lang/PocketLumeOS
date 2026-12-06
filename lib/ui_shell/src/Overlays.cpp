#include "Overlays.h"

#include <lvgl.h>
#include <stdio.h>
#include <string.h>

#include "AudioService.h"
#include "ChatService.h"
#include "Display.h"
#include "LedService.h"
#include "MessageStores.h"
#include "Power.h"
#include "Settings.h"
#include "SipService.h"
#include "Stores.h"
#include "Theme.h"
#include "TimeService.h"
#include "Toast.h"
#include "VectorIcons.h"
#include "Widgets.h"

namespace {
enum class Kind : uint8_t { None, Alarm, Timer, Call, SipCall };
Kind s_kind = Kind::None;
lv_obj_t *s_root = nullptr;
lv_obj_t *s_clock = nullptr;
lv_timer_t *s_tick = nullptr;
int s_alarmIdx = -1;
void (*s_onAccepted)(bool sip) = nullptr;
void (*s_onPillTap)(bool sip) = nullptr;

// Compact Dynamic Island pill for an ongoing call while outside the Phone app
lv_obj_t *s_pill = nullptr;
lv_obj_t *s_pillName = nullptr;
lv_obj_t *s_pillTime = nullptr;
lv_timer_t *s_pillTick = nullptr;
uint32_t s_pillStartMs = 0;
bool s_pillSip = false;

void stopFeedback() {
  AudioService::stop();
  LedService::clear(LedService::Layer::Alarm);
  LedService::clear(LedService::Layer::Call);
}

void close() {
  if (s_tick) {
    lv_timer_del(s_tick);
    s_tick = nullptr;
  }
  if (s_root) {
    lv_obj_del_async(s_root);
    s_root = nullptr;
  }
  if (s_kind != Kind::None) Power::keepAwake(false);
  s_kind = Kind::None;
  s_clock = nullptr;
  Display::fadeBacklight(Settings::get().bright, 300);
}

void updateClock(lv_timer_t *) {
  if (!s_clock) return;
  char c[12];
  if (TimeService::valid()) TimeService::formatClockNow(c, sizeof(c), Settings::get().h24);
  else strlcpy(c, "--:--", sizeof(c));
  lv_label_set_text(s_clock, c);
}

void pulse(lv_obj_t *ring) {
  lv_anim_t a;
  lv_anim_init(&a);
  lv_anim_set_var(&a, ring);
  lv_anim_set_values(&a, 120, 170);
  lv_anim_set_time(&a, 700);
  lv_anim_set_playback_time(&a, 700);
  lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
  lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
  lv_anim_set_exec_cb(&a, [](void *o, int32_t v) {
    lv_obj_t *r = static_cast<lv_obj_t *>(o);
    lv_obj_set_size(r, (lv_coord_t)v, (lv_coord_t)v);
    lv_obj_set_style_bg_opa(r, (lv_opa_t)(255 - (v - 120) * 4), 0);
  });
  lv_anim_start(&a);
}

lv_obj_t *bigButton(lv_obj_t *parent, const char *text, bool accent, lv_event_cb_t cb) {
  lv_obj_t *b = lv_btn_create(parent);
  lv_obj_remove_style_all(b);
  lv_obj_add_style(b, accent ? Theme::accent() : Theme::tile(), 0);
  lv_obj_add_style(b, accent ? Theme::accentPressed() : Theme::tilePressed(), LV_STATE_PRESSED);
  lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_size(b, 136, 56);
  lv_obj_t *l = lv_label_create(b);
  lv_label_set_text(l, text);
  lv_obj_set_style_text_font(l, Theme::font16(), 0);
  lv_obj_center(l);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
  return b;
}

// Common frame: full screen, theme background, ring + icon + title + clock.
lv_obj_t *frame(IconId icon, const char *title, const char *subtitle, bool accentRing) {
  if (s_root) close();
  Power::keepAwake(true);
  Display::setScreenOff(false);
  Display::setBacklight(100);
  s_root = lv_obj_create(lv_layer_sys());
  lv_obj_remove_style_all(s_root);
  lv_obj_add_style(s_root, Theme::screen(), 0);
  lv_obj_set_size(s_root, 320, 480);
  lv_obj_add_flag(s_root, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);

  s_clock = lv_label_create(s_root);
  lv_obj_add_style(s_clock, Theme::huge(), 0);
  lv_obj_align(s_clock, LV_ALIGN_TOP_MID, 0, 40);
  updateClock(nullptr);
  s_tick = lv_timer_create(updateClock, 1000, nullptr);

  lv_obj_t *holder = Ui::plain(s_root);
  lv_obj_set_size(holder, 180, 180);
  lv_obj_align(holder, LV_ALIGN_TOP_MID, 0, 120);
  lv_obj_t *ring = lv_obj_create(holder);
  lv_obj_remove_style_all(ring);
  lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(ring, accentRing ? Theme::pal().accent : Theme::pal().success, 0);
  lv_obj_set_style_bg_opa(ring, LV_OPA_50, 0);
  lv_obj_set_size(ring, 120, 120);
  lv_obj_center(ring);
  lv_obj_set_align(ring, LV_ALIGN_CENTER);
  pulse(ring);
  lv_obj_t *disc = lv_obj_create(holder);
  lv_obj_remove_style_all(disc);
  lv_obj_add_style(disc, accentRing ? Theme::accent() : Theme::tile(), 0);
  lv_obj_set_style_radius(disc, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_size(disc, 104, 104);
  lv_obj_center(disc);
  lv_obj_t *ic = VectorIcons::create(disc, icon, 52, accentRing ? Theme::iconInk() : Theme::iconText());
  lv_obj_center(ic);

  lv_obj_t *t = lv_label_create(s_root);
  lv_obj_add_style(t, Theme::big(), 0);
  lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
  lv_obj_set_width(t, 290);
  lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_text(t, title);
  lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 310);
  if (subtitle) {
    lv_obj_t *s = lv_label_create(s_root);
    lv_obj_add_style(s, Theme::muted(), 0);
    lv_label_set_text(s, subtitle);
    lv_obj_align(s, LV_ALIGN_TOP_MID, 0, 350);
  }
  return s_root;
}

void snoozeCb(lv_event_t *) {
  stopFeedback();
  if (s_alarmIdx >= 0) AlarmStore::snooze(s_alarmIdx);
  Alarm items[AlarmStore::kMax];
  int n = AlarmStore::list(items);
  close();
  if (s_alarmIdx >= 0 && s_alarmIdx < n) {
    char buf[48];
    snprintf(buf, sizeof(buf), "Snoozed for %u min", (unsigned)items[s_alarmIdx].snooze);
    Toast::info(buf);
  }
}

void dismissCb(lv_event_t *) {
  stopFeedback();
  if (s_alarmIdx >= 0) AlarmStore::dismiss(s_alarmIdx);
  close();
}

void timerOkCb(lv_event_t *) {
  stopFeedback();
  close();
}

void timerRestartCb(lv_event_t *) {
  stopFeedback();
  uint32_t total = CountdownTimer::totalSeconds();
  close();
  if (total) CountdownTimer::start(total);
}

void acceptCb(lv_event_t *) {
  stopFeedback();
  ChatService::accept();
  close();
  if (s_onAccepted) s_onAccepted(false);
}

void declineCb(lv_event_t *) {
  stopFeedback();
  ChatService::decline();
  close();
}

void sipAcceptCb(lv_event_t *) {
  stopFeedback();
  SipService::answer();
  close();
  if (s_onAccepted) s_onAccepted(true);
}

void sipDeclineCb(lv_event_t *) {
  stopFeedback();
  SipService::decline();
  close();
}
} // namespace

namespace Overlays {

void showAlarm(int alarmIdx, const char *label) {
  if (s_kind == Kind::Call || s_kind == Kind::SipCall) return; // an active call wins; the daemon keeps the tone looping
  s_alarmIdx = alarmIdx;
  frame(IconId::Clock, label && label[0] ? label : "Alarm", "Alarm", true);
  s_kind = Kind::Alarm;
  lv_obj_t *sn = bigButton(s_root, "Snooze", false, snoozeCb);
  lv_obj_align(sn, LV_ALIGN_BOTTOM_LEFT, 16, -40);
  lv_obj_t *ds = bigButton(s_root, "Dismiss", true, dismissCb);
  lv_obj_align(ds, LV_ALIGN_BOTTOM_RIGHT, -16, -40);
}

void showTimerDone() {
  if (s_kind == Kind::Call || s_kind == Kind::SipCall || s_kind == Kind::Alarm) return;
  frame(IconId::Clock, "Time's up", "Countdown finished", true);
  s_kind = Kind::Timer;
  lv_obj_t *rs = bigButton(s_root, LV_SYMBOL_REFRESH " Again", false, timerRestartCb);
  lv_obj_align(rs, LV_ALIGN_BOTTOM_LEFT, 16, -40);
  lv_obj_t *ok = bigButton(s_root, "Stop", true, timerOkCb);
  lv_obj_align(ok, LV_ALIGN_BOTTOM_RIGHT, -16, -40);
}

lv_obj_t *islandBtn(lv_obj_t *parent, const char *sym, uint32_t hexBg, lv_event_cb_t cb) {
  lv_obj_t *b = lv_btn_create(parent);
  lv_obj_remove_style_all(b);
  lv_obj_set_size(b, 42, 42);
  lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(hexBg), 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_70, LV_STATE_PRESSED);
  lv_obj_t *l = lv_label_create(b);
  lv_label_set_text(l, sym);
  lv_obj_set_style_text_color(l, lv_color_white(), 0);
  lv_obj_set_style_text_font(l, Theme::font16(), 0);
  lv_obj_center(l);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
  return b;
}

// iPhone-style Dynamic Island incoming call banner at top-center of lv_layer_sys()
void buildCallIsland(const char *name, const char *subtitle, lv_event_cb_t decline, lv_event_cb_t accept) {
  if (s_root) close();
  Power::keepAwake(true);
  Display::setScreenOff(false);
  Display::setBacklight(100);

  s_root = lv_obj_create(lv_layer_sys());
  lv_obj_remove_style_all(s_root);
  lv_obj_set_style_bg_color(s_root, lv_color_hex(0x0B0B0D), 0);
  lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(s_root, 30, 0);
  lv_obj_set_style_border_width(s_root, 1, 0);
  lv_obj_set_style_border_color(s_root, lv_color_hex(0x2A2A32), 0);
  lv_obj_set_style_shadow_width(s_root, 18, 0);
  lv_obj_set_style_shadow_color(s_root, lv_color_black(), 0);
  lv_obj_set_style_shadow_opa(s_root, LV_OPA_60, 0);
  lv_obj_set_style_pad_hor(s_root, 12, 0);
  lv_obj_set_style_pad_ver(s_root, 10, 0);
  lv_obj_set_style_pad_column(s_root, 10, 0);
  lv_obj_clear_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(s_root, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(s_root, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_size(s_root, 304, 76);
  lv_obj_align(s_root, LV_ALIGN_TOP_MID, 0, 6);

  // Pulsing green phone badge
  lv_obj_t *badge = lv_obj_create(s_root);
  lv_obj_remove_style_all(badge);
  lv_obj_set_size(badge, 42, 42);
  lv_obj_set_style_radius(badge, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(badge, lv_color_hex(0x163D26), 0);
  lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(badge, 2, 0);
  lv_obj_set_style_border_color(badge, lv_color_hex(0x2ECC71), 0);
  lv_obj_clear_flag(badge, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *ph = lv_label_create(badge);
  lv_label_set_text(ph, LV_SYMBOL_CALL);
  lv_obj_set_style_text_color(ph, lv_color_hex(0x2ECC71), 0);
  lv_obj_set_style_text_font(ph, Theme::font16(), 0);
  lv_obj_center(ph);

  lv_anim_t pa;
  lv_anim_init(&pa);
  lv_anim_set_var(&pa, badge);
  lv_anim_set_values(&pa, 130, 255);
  lv_anim_set_time(&pa, 600);
  lv_anim_set_playback_time(&pa, 600);
  lv_anim_set_repeat_count(&pa, LV_ANIM_REPEAT_INFINITE);
  lv_anim_set_exec_cb(&pa, [](void *o, int32_t v) {
    lv_obj_set_style_border_opa(static_cast<lv_obj_t *>(o), (lv_opa_t)v, 0);
  });
  lv_anim_start(&pa);

  // Caller info column
  lv_obj_t *info = Ui::plain(s_root);
  lv_obj_set_flex_grow(info, 1);
  lv_obj_set_size(info, 10, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(info, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(info, 2, 0);
  lv_obj_t *nl = lv_label_create(info);
  lv_label_set_text(nl, name && name[0] ? name : "Unknown");
  lv_label_set_long_mode(nl, LV_LABEL_LONG_DOT);
  lv_obj_set_width(nl, lv_pct(100));
  lv_obj_set_style_text_color(nl, lv_color_white(), 0);
  lv_obj_set_style_text_font(nl, Theme::font16(), 0);
  lv_obj_t *sl = lv_label_create(info);
  lv_label_set_text(sl, subtitle ? subtitle : "Incoming call");
  lv_label_set_long_mode(sl, LV_LABEL_LONG_DOT);
  lv_obj_set_width(sl, lv_pct(100));
  lv_obj_set_style_text_color(sl, lv_color_hex(0x9E9EA8), 0);
  lv_obj_set_style_text_font(sl, Theme::font12(), 0);

  // Decline & Accept circular buttons
  islandBtn(s_root, LV_SYMBOL_CLOSE, 0xE53935, decline);
  islandBtn(s_root, LV_SYMBOL_CALL, 0x2ECC71, accept);

  // Smooth spring-in animation from top pill
  lv_anim_t a;
  lv_anim_init(&a);
  lv_anim_set_var(&a, s_root);
  lv_anim_set_values(&a, -80, 6);
  lv_anim_set_time(&a, 240);
  lv_anim_set_path_cb(&a, lv_anim_path_overshoot);
  lv_anim_set_exec_cb(&a, [](void *o, int32_t v) { lv_obj_set_y(static_cast<lv_obj_t *>(o), (lv_coord_t)v); });
  lv_anim_start(&a);
}

void updatePillTime(lv_timer_t *) {
  if (!s_pillTime) return;
  if (!s_pillStartMs) {
    lv_label_set_text(s_pillTime, "Calling...");
    return;
  }
  uint32_t sec = (lv_tick_get() - s_pillStartMs) / 1000;
  char buf[16];
  snprintf(buf, sizeof(buf), "%02lu:%02lu", (unsigned long)(sec / 60), (unsigned long)(sec % 60));
  lv_label_set_text(s_pillTime, buf);
}

void showIncomingCall(const uint8_t mac[6], const char *nick) {
  char name[48];
  Contact c;
  if (ContactsStore::findByMac(mac, c)) strlcpy(name, c.name, sizeof(name));
  else if (nick && nick[0]) strlcpy(name, nick, sizeof(name));
  else macToStr(mac, name);
  if (s_kind == Kind::Alarm) stopFeedback();
  buildCallIsland(name, "Intercom call", declineCb, acceptCb);
  s_kind = Kind::Call;
  AudioService::loopSequence(SoundId::Ringtone);
  LedService::set(LedService::Layer::Call, LedService::Effect::Pulse, 40, 220, 120, 800);
}

void showIncomingSip(const char *name, const char *address) {
  if (s_kind == Kind::Alarm) stopFeedback();
  const char *sub = (address && address[0] && strcmp(address, name ? name : "")) ? address : "Linphone call";
  buildCallIsland(name && name[0] ? name : "Unknown caller", sub, sipDeclineCb, sipAcceptCb);
  s_kind = Kind::SipCall;
  AudioService::loopSequence(SoundId::Ringtone);
  LedService::set(LedService::Layer::Call, LedService::Effect::Pulse, 40, 220, 120, 800);
}

void hideCall() {
  if (s_kind != Kind::Call) return;
  stopFeedback();
  close();
}

void hideSipCall() {
  if (s_kind != Kind::SipCall) return;
  stopFeedback();
  close();
}

void setLiveCallPill(bool visible, const char *name, uint32_t connectedMs, bool sip) {
  if (!visible) {
    if (s_pillTick) {
      lv_timer_del(s_pillTick);
      s_pillTick = nullptr;
    }
    if (s_pill) {
      lv_obj_del_async(s_pill);
      s_pill = s_pillName = s_pillTime = nullptr;
    }
    return;
  }
  s_pillStartMs = connectedMs;
  s_pillSip = sip;
  if (!s_pill) {
    s_pill = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(s_pill);
    lv_obj_set_size(s_pill, 214, 28);
    lv_obj_align(s_pill, LV_ALIGN_TOP_MID, 0, 2);
    lv_obj_set_style_bg_color(s_pill, lv_color_hex(0x0B0B0D), 0);
    lv_obj_set_style_bg_opa(s_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(s_pill, 1, 0);
    lv_obj_set_style_border_color(s_pill, lv_color_hex(0x2A2A32), 0);
    lv_obj_set_style_pad_hor(s_pill, 10, 0);
    lv_obj_set_style_pad_column(s_pill, 6, 0);
    lv_obj_set_flex_flow(s_pill, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_pill, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(s_pill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_pill, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *ic = lv_label_create(s_pill);
    lv_label_set_text(ic, LV_SYMBOL_CALL);
    lv_obj_set_style_text_color(ic, lv_color_hex(0x2ECC71), 0);
    lv_obj_set_style_text_font(ic, Theme::font12(), 0);

    s_pillName = lv_label_create(s_pill);
    lv_label_set_long_mode(s_pillName, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(s_pillName, 1);
    lv_obj_set_width(s_pillName, 10);
    lv_obj_set_style_text_color(s_pillName, lv_color_white(), 0);
    lv_obj_set_style_text_font(s_pillName, Theme::font12(), 0);

    s_pillTime = lv_label_create(s_pill);
    lv_obj_set_style_text_color(s_pillTime, lv_color_hex(0x2ECC71), 0);
    lv_obj_set_style_text_font(s_pillTime, Theme::font12(), 0);

    lv_obj_add_event_cb(
        s_pill,
        [](lv_event_t *) {
          if (s_onPillTap) s_onPillTap(s_pillSip);
        },
        LV_EVENT_CLICKED, nullptr);
    s_pillTick = lv_timer_create(updatePillTime, 1000, nullptr);
  }
  lv_label_set_text(s_pillName, name && name[0] ? name : "On call");
  updatePillTime(nullptr);
}

bool active() { return s_kind != Kind::None; }

void setOnCallAccepted(void (*cb)(bool sip)) { s_onAccepted = cb; }
void setOnPillTapped(void (*cb)(bool sip)) { s_onPillTap = cb; }

} // namespace Overlays
