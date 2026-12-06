#include "MusicScreen.h"

#include <initializer_list>
#include <stdio.h>
#include <string.h>

#include "AudioService.h"
#include "Music/MusicPlayer.h"
#include "Music/MusicStyle.h"
#include "RadioStream.h"
#include "Theme.h"
#include "os_logic/musicscan.h"

ScreenArgs screenArgs(ScreenId id, ListKind list, int param, const char *text) {
  ScreenArgs a;
  a.id = id;
  a.list = list;
  a.param = param;
  strlcpy(a.text, text ? text : "", sizeof(a.text));
  return a;
}

namespace MusicUi {

lv_obj_t *body(lv_obj_t *parent) {
  lv_obj_t *b = lv_obj_create(parent);
  lv_obj_remove_style_all(b);
  lv_obj_set_width(b, lv_pct(100));
  lv_obj_set_flex_grow(b, 1);
  lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_hor(b, 10, 0);
  lv_obj_set_style_pad_bottom(b, 10, 0);
  lv_obj_set_style_pad_row(b, 8, 0);
  lv_obj_set_scroll_dir(b, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(b, LV_SCROLLBAR_MODE_ACTIVE);
  lv_obj_add_style(b, Theme::scrollbar(), LV_PART_SCROLLBAR);
  lv_obj_clear_flag(b, LV_OBJ_FLAG_CLICKABLE);
  return b;
}

void formatLine(const MusicLib::Track &t, char *out, size_t cap) {
  unsigned kbps = (unsigned)((t.bitrate + 500) / 1000);
  switch ((oslogic::MusicExt)t.codec) {
  case oslogic::MusicExt::Wav:
    snprintf(out, cap, "WAV %u-bit \xE2\x80\xA2 %lu.%lu kHz", (unsigned)t.bits, (unsigned long)(t.rate / 1000),
             (unsigned long)(t.rate % 1000 / 100));
    break;
  case oslogic::MusicExt::Aac:
    if (kbps) snprintf(out, cap, "AAC \xE2\x80\xA2 %u kbps", kbps);
    else strlcpy(out, "AAC", cap);
    break;
  case oslogic::MusicExt::M4a:
    if (kbps) snprintf(out, cap, "M4A \xE2\x80\xA2 %u kbps", kbps);
    else strlcpy(out, "M4A", cap);
    break;
  default:
    if (kbps) snprintf(out, cap, "MP3 \xE2\x80\xA2 %u kbps%s", kbps, t.vbr ? " VBR" : "");
    else strlcpy(out, "MP3", cap);
    break;
  }
}

void radioFormat(char *out, size_t cap) {
  AudioService::Codec c = RadioStream::codec();
  const char *name = c == AudioService::Codec::Aac ? "AAC" : c == AudioService::Codec::Mp3 ? "MP3" : nullptr;
  unsigned kbps = (unsigned)((RadioStream::bitrate() + 500) / 1000);
  if (!name) out[0] = 0;
  else if (kbps) snprintf(out, cap, "%s \xE2\x80\xA2 %u kbps", name, kbps);
  else strlcpy(out, name, cap);
}

Transport transport(lv_obj_t *parent, int playSize) {
  Transport t;
  t.sig = -1;
  lv_obj_t *row = Ui::plain(parent);
  lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_ver(row, playSize / 6, 0); // room for the play button's glow
  t.shuffle = MStyle::iconButton(row, IconId::Shuffle, 40,
                                 [](void *) { MusicPlayer::setShuffle(!MusicPlayer::shuffle()); }, nullptr);
  t.prev = MStyle::iconButton(row, IconId::Prev, 44, [](void *) { MusicPlayer::prev(); }, nullptr);
  t.play = MStyle::playButton(row, playSize, [](void *) { MusicPlayer::togglePlay(); }, nullptr);
  t.next = MStyle::iconButton(row, IconId::Next, 44, [](void *) { MusicPlayer::next(); }, nullptr);
  t.repeat = MStyle::iconButton(row, IconId::Repeat, 40,
                                [](void *) {
                                  oslogic::Repeat r = MusicPlayer::repeat();
                                  MusicPlayer::setRepeat(r == oslogic::Repeat::Off   ? oslogic::Repeat::All
                                                         : r == oslogic::Repeat::All ? oslogic::Repeat::One
                                                                                     : oslogic::Repeat::Off);
                                },
                                nullptr);
  updateTransport(t);
  return t;
}

void updateTransport(Transport &t) {
  if (!t.play) return;
  bool radio = MusicPlayer::radio();
  oslogic::Repeat r = MusicPlayer::repeat();
  int sig = (MusicPlayer::playing() ? 1 : 0) | (radio ? 2 : 0) | (MusicPlayer::shuffle() ? 4 : 0) | ((int)r << 3);
  if (sig == t.sig) return;
  t.sig = sig;
  MStyle::setPlaying(t.play, MusicPlayer::playing());
  for (lv_obj_t *o : {t.shuffle, t.repeat}) { // radio: kept in place for the layout, but hidden
    lv_obj_set_style_opa(o, radio ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
    if (radio) lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    else lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
  }
  MStyle::setActive(t.shuffle, MusicPlayer::shuffle());
  MStyle::setIcon(t.repeat, r == oslogic::Repeat::One ? IconId::RepeatOne : IconId::Repeat);
  MStyle::setActive(t.repeat, r != oslogic::Repeat::Off);
}

SeekBar seekBar(lv_obj_t *parent, bool remaining) {
  SeekBar s;
  s.remaining = remaining;
  s.row = Ui::plain(parent);
  lv_obj_set_size(s.row, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(s.row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(s.row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(s.row, 8, 0);
  lv_obj_set_style_pad_ver(s.row, 6, 0);
  s.pos = Ui::label(s.row, "0:00", MStyle::muted());
  lv_obj_set_width(s.pos, 40);
  s.slider = MStyle::slider(s.row, 100);
  lv_obj_set_flex_grow(s.slider, 1);
  lv_slider_set_range(s.slider, 0, 1000);
  s.dur = Ui::label(s.row, "0:00", MStyle::muted());
  lv_obj_set_width(s.dur, 44);
  lv_obj_set_style_text_align(s.dur, LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_set_user_data(s.slider, s.pos);
  lv_obj_add_event_cb(
      s.slider, [](lv_event_t *e) {
        lv_event_code_t code = lv_event_get_code(e);
        if (code != LV_EVENT_VALUE_CHANGED && code != LV_EVENT_RELEASED) return;
        lv_obj_t *sl = lv_event_get_target(e);
        uint32_t dur = AudioService::durationMs();
        uint32_t ms = (uint32_t)((uint64_t)lv_slider_get_value(sl) * dur / 1000);
        if (code == LV_EVENT_RELEASED) {
          if (MusicPlayer::active() && dur) AudioService::seekMs(ms);
          return;
        }
        char t[12];
        MusicLib::fmtDuration(ms, t, sizeof(t));
        lv_label_set_text(static_cast<lv_obj_t *>(lv_obj_get_user_data(sl)), t);
      },
      LV_EVENT_ALL, nullptr);
  updateSeek(s);
  return s;
}

void updateSeek(SeekBar &s) {
  if (!s.slider || lv_obj_has_state(s.slider, LV_STATE_PRESSED)) return;
  uint32_t dur = 0, pos = 0;
  if (MusicPlayer::active() && !MusicPlayer::radio()) {
    dur = AudioService::durationMs();
    const MusicLib::Track *t = MusicLib::track(MusicPlayer::current());
    if (!dur && t) dur = t->durMs;
    pos = AudioService::positionMs();
    if (pos > dur) pos = dur;
  }
  lv_slider_set_value(s.slider, dur ? (int32_t)((uint64_t)pos * 1000 / dur) : 0, LV_ANIM_OFF);
  char a[12], b[14];
  MusicLib::fmtDuration(pos, a, sizeof(a));
  lv_label_set_text(s.pos, a);
  if (s.remaining) {
    MusicLib::fmtDuration(dur - pos, b + 1, sizeof(b) - 1);
    b[0] = '-';
  } else {
    MusicLib::fmtDuration(dur, b, sizeof(b));
  }
  lv_label_set_text(s.dur, b);
}

void openNowPlaying(MusicNav &nav) { nav.open(screenArgs(ScreenId::NowPlaying)); }

} // namespace MusicUi
