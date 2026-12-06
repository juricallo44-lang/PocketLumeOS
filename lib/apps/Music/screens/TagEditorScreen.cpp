// MP3 tag editor: the cover (tap: pick a JPEG or PNG up to 512 KB from the SD
// card or internal storage, or remove it), Title, Artist, Album, Album
// artist, Genre, Year and Track; Save hands the edit to MusicTags (a
// background job) and waits for MusicTagsSaved behind a "Saving..." overlay.
#include <esp_heap_caps.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "Music/MusicStyle.h"
#include "Music/MusicTags.h"
#include "MusicScreen.h"
#include "Storage.h"
#include "Theme.h"
#include "Toast.h"
#include "os_logic/mp3meta.h"

namespace {

constexpr size_t kMaxArt = 512 * 1024;
constexpr int kMaxImages = 24;

size_t readAt(void *ctx, uint32_t off, uint8_t *buf, size_t len) {
  FILE *f = static_cast<FILE *>(ctx);
  Storage::lock();
  size_t n = fseek(f, (long)off, SEEK_SET) == 0 ? fread(buf, 1, len, f) : 0;
  Storage::unlock();
  return n;
}

bool isImage(const char *name, bool &png) {
  const char *dot = strrchr(name, '.');
  if (!dot || name[0] == '.') return false;
  png = !strcasecmp(dot, ".png");
  return png || !strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg");
}

class TagEditorScreen : public MusicScreen {
public:
  ~TagEditorScreen() override {
    free(art_); // Storage::readAll buffer
    heap_caps_free(images_);
  }

  void build(lv_obj_t *parent, const ScreenArgs &a, MusicNav &nav) override {
    nav_ = &nav;
    id_ = a.param;
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    MStyle::topGlow(parent);
    lv_obj_t *h = MStyle::header(parent, "Edit tags", nullptr, true,
                                 [](void *ud) { static_cast<TagEditorScreen *>(ud)->cancel(); }, this);
    Ui::button(MStyle::headerActions(h), "Save", true, [](void *ud) { static_cast<TagEditorScreen *>(ud)->save(); }, this);
    lv_obj_t *body = MusicUi::body(parent);
    const MusicLib::Track *t = MusicLib::track(id_);
    if (!t || !t->mp3) {
      Ui::emptyState(body, IconId::Tag, "Tags can be edited for MP3 files only.");
      return;
    }
    oslogic::Id3Info info{};
    readTags(t->path, info);

    lv_obj_t *top = Ui::plain(body);
    lv_obj_set_size(top, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(top, 6, 0);
    cover_ = MStyle::cover(top, 120);
    lv_obj_add_flag(cover_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(cover_, [](lv_event_t *e) { static_cast<TagEditorScreen *>(lv_event_get_user_data(e))->coverMenu(); },
                        LV_EVENT_CLICKED, this);
    MusicWorker::show(cover_, id_, ArtSize::Grid);
    artNote_ = Ui::label(top, "Tap the cover to change it", MStyle::muted());

    lv_obj_t *card = MStyle::card(body);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, 4, 0);
    title_ = field(card, "Title", info.title[0] ? info.title : t->title, Ui::InputKind::Text, 95);
    artist_ = field(card, "Artist", info.artist, Ui::InputKind::Text, 63);
    album_ = field(card, "Album", info.album, Ui::InputKind::Text, 63);
    albumArtist_ = field(card, "Album artist", info.albumArtist, Ui::InputKind::Text, 63);
    genre_ = field(card, "Genre", info.genre, Ui::InputKind::Text, 31);
    char n[8] = "";
    if (info.year) snprintf(n, sizeof(n), "%u", info.year);
    year_ = field(card, "Year", n, Ui::InputKind::Number, 4);
    n[0] = 0;
    if (info.track) snprintf(n, sizeof(n), "%u", info.track);
    track_ = field(card, "Track", n, Ui::InputKind::Number, 3);
    Ui::labelWrap(body, "Saving rewrites the file's tag. If the song is playing it pauses briefly and carries on.",
                  MStyle::muted());
  }

  void onArt(int trackId, ArtSize s) override {
    if (trackId == id_ && s == ArtSize::Grid && art_mode_ == oslogic::TagEdit::Art::Keep)
      MusicWorker::show(cover_, id_, s);
  }

  void onEvent(const UiEvent &e) override {
    if (e.type != EventType::MusicTagsSaved || e.i0 != id_ || !saving_) return;
    saving_ = false;
    if (overlay_) {
      lv_obj_del(overlay_);
      overlay_ = nullptr;
    }
    if (e.i1 == 0) {
      Toast::show(ToastKind::Success, "Tags saved");
      nav_->back();
    } else {
      Toast::show(ToastKind::Error, MusicTags::errorText(e.i1));
    }
  }

  bool onBack() override { return saving_; } // stay until the file is written

private:
  void readTags(const char *path, oslogic::Id3Info &info) {
    Storage::lock();
    FILE *f = fopen(path, "rb");
    Storage::unlock();
    if (!f) return;
    int64_t size = Storage::fileSize(path);
    oslogic::readId3(readAt, f, size > 0 ? (uint32_t)size : 0, info);
    Storage::lock();
    fclose(f);
    Storage::unlock();
  }

  lv_obj_t *field(lv_obj_t *parent, const char *name, const char *value, Ui::InputKind kind, size_t max) {
    Ui::label(parent, name, MStyle::muted());
    lv_obj_t *in = Ui::input(parent, name, kind, max);
    lv_obj_set_width(in, lv_pct(100));
    lv_textarea_set_text(in, value ? value : "");
    return in;
  }

  void cancel() {
    if (!saving_) nav_->back();
  }

  void coverMenu() {
    static const char *const items[] = {"Choose an image", "Remove the cover", "Keep the current cover"};
    Ui::actionSheet("Cover", items, 3,
                    [](void *ud, int k) {
                      auto *s = static_cast<TagEditorScreen *>(ud);
                      if (k == 0) s->pickImage();
                      else if (k == 1) s->setArt(oslogic::TagEdit::Art::Remove, nullptr);
                      else if (k == 2) s->setArt(oslogic::TagEdit::Art::Keep, nullptr);
                    },
                    this);
  }

  // JPEG / PNG files up to 512 KB in the storage roots and one folder level down
  void pickImage() {
    if (!images_) images_ = static_cast<Image *>(heap_caps_malloc(sizeof(Image) * kMaxImages, MALLOC_CAP_SPIRAM));
    DirEntry *ents =
        static_cast<DirEntry *>(heap_caps_malloc(sizeof(DirEntry) * 64, MALLOC_CAP_SPIRAM));
    nImages_ = 0;
    if (images_ && ents) {
      static const char *const roots[] = {SD_ROOT, SD_ROOT "/music", SD_ROOT "/pictures", SD_ROOT "/DCIM", "/littlefs"};
      for (const char *root : roots) {
        int n = Storage::listDir(root, ents, 64);
        for (int i = 0; i < n && nImages_ < kMaxImages; ++i) {
          bool png;
          if (ents[i].isDir || !isImage(ents[i].name, png)) continue;
          Image &im = images_[nImages_];
          snprintf(im.path, sizeof(im.path), "%s/%s", root, ents[i].name);
          int64_t sz = Storage::fileSize(im.path);
          if (sz <= 0 || sz > (int64_t)kMaxArt) continue;
          im.png = png;
          labels_[nImages_] = strrchr(im.path, '/') + 1;
          ++nImages_;
        }
      }
    }
    heap_caps_free(ents);
    if (!nImages_) {
      Toast::show(ToastKind::Info, "No JPEG or PNG up to 512 KB in /sd, /sd/music, /sd/pictures or internal storage");
      return;
    }
    Ui::actionSheet("Choose a cover", labels_, nImages_,
                    [](void *ud, int k) { static_cast<TagEditorScreen *>(ud)->loadImage(k); }, this);
  }

  void loadImage(int k) {
    if (k < 0 || k >= nImages_) return;
    size_t len = 0;
    char *data = Storage::readAll(images_[k].path, &len, kMaxArt);
    if (!data || !len) {
      free(data);
      Toast::show(ToastKind::Error, "Couldn't read that image");
      return;
    }
    free(art_);
    art_ = data;
    artLen_ = len;
    artPng_ = images_[k].png;
    char note[80];
    snprintf(note, sizeof(note), "New cover: %s", labels_[k]);
    setArt(oslogic::TagEdit::Art::Replace, note);
  }

  void setArt(oslogic::TagEdit::Art mode, const char *note) {
    art_mode_ = mode;
    if (mode == oslogic::TagEdit::Art::Keep) {
      MusicWorker::show(cover_, id_, ArtSize::Grid);
      lv_label_set_text(artNote_, "Tap the cover to change it");
    } else if (mode == oslogic::TagEdit::Art::Remove) {
      MusicWorker::show(cover_, -1, ArtSize::Grid);
      lv_label_set_text(artNote_, "The cover will be removed");
    } else {
      MusicWorker::show(cover_, -1, ArtSize::Grid);
      lv_label_set_text(artNote_, note);
    }
  }

  void save() {
    if (saving_ || !title_) return;
    oslogic::TagEdit e{};
    e.title = lv_textarea_get_text(title_);
    e.artist = lv_textarea_get_text(artist_);
    e.album = lv_textarea_get_text(album_);
    e.albumArtist = lv_textarea_get_text(albumArtist_);
    e.genre = lv_textarea_get_text(genre_);
    e.year = (uint16_t)atoi(lv_textarea_get_text(year_));
    e.track = (uint16_t)atoi(lv_textarea_get_text(track_));
    e.art = art_mode_;
    if (art_mode_ == oslogic::TagEdit::Art::Replace) {
      e.artData = reinterpret_cast<const uint8_t *>(art_);
      e.artLen = artLen_;
      e.artPng = artPng_;
    }
    if (!MusicTags::save(id_, e)) {
      Toast::show(ToastKind::Error, MusicTags::busy() ? "Another save is still running" : "Couldn't start saving");
      return;
    }
    saving_ = true;
    overlay_ = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(overlay_);
    lv_obj_set_size(overlay_, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(overlay_, Theme::pal().bg, 0);
    lv_obj_set_style_bg_opa(overlay_, LV_OPA_70, 0);
    lv_obj_add_flag(overlay_, LV_OBJ_FLAG_CLICKABLE); // swallows taps while the file is written
    lv_obj_t *sp = lv_spinner_create(overlay_, 1000, 60);
    lv_obj_set_size(sp, 56, 56);
    lv_obj_set_style_arc_color(sp, Theme::pal().accent, LV_PART_INDICATOR);
    lv_obj_align(sp, LV_ALIGN_CENTER, 0, -16);
    lv_obj_t *l = Ui::label(overlay_, "Saving...", MStyle::sub());
    lv_obj_align(l, LV_ALIGN_CENTER, 0, 34);
  }

  void destroy() override {
    if (overlay_) {
      lv_obj_del(overlay_);
      overlay_ = nullptr;
    }
  }

  struct Image {
    char path[200];
    bool png;
  };
  int id_ = -1;
  lv_obj_t *cover_ = nullptr, *artNote_ = nullptr, *overlay_ = nullptr;
  lv_obj_t *title_ = nullptr, *artist_ = nullptr, *album_ = nullptr, *albumArtist_ = nullptr, *genre_ = nullptr;
  lv_obj_t *year_ = nullptr, *track_ = nullptr;
  oslogic::TagEdit::Art art_mode_ = oslogic::TagEdit::Art::Keep;
  char *art_ = nullptr;
  size_t artLen_ = 0;
  bool artPng_ = false;
  bool saving_ = false;
  Image *images_ = nullptr;
  const char *labels_[kMaxImages] = {};
  int nImages_ = 0;
};

} // namespace

MusicScreen *newTagEditorScreen() { return new (std::nothrow) TagEditorScreen(); }
