// File info for a song (format, bitrate, sample rate, channels, bit depth,
// size, length, track, year, album, artist, path) or, for radio, the station
// (name, URL, codec, bitrate, buffer). MP3 files get an "Edit tags" button;
// other formats show their tags read-only.
#include <new>
#include <stdio.h>
#include <string.h>

#include "Music/MusicPlayer.h"
#include "Music/MusicStyle.h"
#include "MusicScreen.h"
#include "RadioStream.h"
#include "Theme.h"
#include "os_logic/stations.h"

namespace {

const char *codecName(uint8_t c) {
  switch ((oslogic::MusicExt)c) {
  case oslogic::MusicExt::Mp3: return "MP3";
  case oslogic::MusicExt::Wav: return "WAV";
  case oslogic::MusicExt::Aac: return "AAC";
  case oslogic::MusicExt::M4a: return "M4A (AAC)";
  case oslogic::MusicExt::None: break;
  }
  return "Unknown";
}

class FileInfoScreen : public MusicScreen {
public:
  void build(lv_obj_t *parent, const ScreenArgs &a, MusicNav &nav) override {
    nav_ = &nav;
    id_ = a.param;
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    MStyle::topGlow(parent);
    bool radio = id_ < 0;
    MStyle::header(parent, radio ? "Stream info" : "File info", nullptr, true,
                   [](void *ud) { static_cast<MusicNav *>(ud)->back(); }, &nav);
    lv_obj_t *body = MusicUi::body(parent);
    card_ = MStyle::card(body);
    lv_obj_set_flex_flow(card_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card_, 8, 0);
    if (radio) {
      buildRadio();
      return;
    }
    const MusicLib::Track *t = MusicLib::track(id_);
    if (!t) {
      Ui::label(card_, "This song is no longer in the library.", MStyle::sub());
      return;
    }
    char b[96];
    lv_obj_t *head = Ui::row(card_, 12);
    lv_obj_set_width(head, lv_pct(100));
    lv_obj_t *cv = MStyle::cover(head, 64);
    MusicWorker::show(cv, id_, ArtSize::Row);
    cover_ = cv;
    lv_obj_t *col = Ui::plain(head);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_t *tl = Ui::labelWrap(col, t->title, nullptr);
    lv_obj_set_style_text_font(tl, Theme::font16(), 0);
    Ui::labelWrap(col, MusicLib::artistOf(*t), MStyle::sub());
    MStyle::divider(card_);

    field("Format", codecName(t->codec));
    if (t->bitrate) {
      snprintf(b, sizeof(b), "%lu kbps%s", (unsigned long)((t->bitrate + 500) / 1000), t->vbr ? " (VBR)" : "");
      field("Bitrate", b);
    }
    if (t->rate) {
      snprintf(b, sizeof(b), "%lu.%lu kHz", (unsigned long)(t->rate / 1000), (unsigned long)(t->rate % 1000 / 100));
      field("Sample rate", b);
    }
    if (t->channels) field("Channels", t->channels == 1 ? "Mono" : t->channels == 2 ? "Stereo" : "Multichannel");
    if (t->bits) {
      snprintf(b, sizeof(b), "%u-bit", t->bits);
      field("Bit depth", b);
    }
    if (t->size >= 1024 * 1024)
      snprintf(b, sizeof(b), "%lu.%lu MB", (unsigned long)(t->size >> 20), (unsigned long)((t->size & 0xFFFFF) * 10 >> 20));
    else
      snprintf(b, sizeof(b), "%lu KB", (unsigned long)((t->size + 1023) / 1024));
    field("Size", b);
    MusicLib::fmtDuration(t->durMs, b, sizeof(b));
    field("Length", b);
    if (t->trackNo) {
      snprintf(b, sizeof(b), "%u", t->trackNo);
      field("Track", b);
    }
    if (t->year) {
      snprintf(b, sizeof(b), "%u", t->year);
      field("Year", b);
    }
    field("Album", MusicLib::albumOf(*t));
    field("Artist", MusicLib::artistOf(*t));
    field("Path", t->path);

    if (t->mp3) {
      lv_obj_t *e = Ui::button(body, "Edit tags", true,
                               [](void *ud) {
                                 auto *s = static_cast<FileInfoScreen *>(ud);
                                 s->nav_->open(screenArgs(ScreenId::TagEditor, ListKind::Songs, s->id_));
                               },
                               this);
      lv_obj_set_width(e, lv_pct(100));
    } else {
      Ui::labelWrap(body, "Tags can be edited for MP3 files only.", MStyle::muted());
    }
  }

  void tick(uint32_t nowMs) override {
    if (id_ >= 0 || !buf_ || (int32_t)(nowMs - last_) < 500) return;
    last_ = nowMs;
    char b[16];
    snprintf(b, sizeof(b), "%u%%", RadioStream::bufferPct());
    lv_label_set_text(buf_, b);
  }

  void onArt(int trackId, ArtSize s) override {
    if (cover_ && trackId == id_ && s == ArtSize::Row) MusicWorker::show(cover_, id_, s);
  }

private:
  lv_obj_t *field(const char *name, const char *value) {
    lv_obj_t *r = Ui::plain(card_);
    lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(r, 10, 0);
    lv_obj_t *n = Ui::label(r, name, MStyle::sub());
    lv_obj_set_width(n, 92);
    lv_obj_t *v = Ui::labelWrap(r, value, nullptr);
    lv_obj_set_flex_grow(v, 1);
    return v;
  }

  void buildRadio() {
    char b[96];
    const oslogic::Station *st = MusicPlayer::currentStation();
    if (!MusicPlayer::radio() || !st) {
      Ui::label(card_, "No station is playing.", MStyle::sub());
      return;
    }
    field("Station", st->name);
    char t[96];
    if (RadioStream::title(t, sizeof(t))) field("Now playing", t);
    MusicUi::radioFormat(b, sizeof(b));
    field("Format", b[0] ? b : "Connecting...");
    field("URL", st->url);
    buf_ = field("Buffer", "");
    if (RadioStream::state() == RadioStream::State::Error) field("Error", RadioStream::errorText());
  }

  int id_ = -1;
  lv_obj_t *card_ = nullptr, *cover_ = nullptr, *buf_ = nullptr;
  uint32_t last_ = 0;
};

} // namespace

MusicScreen *newFileInfoScreen() { return new (std::nothrow) FileInfoScreen(); }
