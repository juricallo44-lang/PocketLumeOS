// MusicScreen — one screen of the Music app. MusicApp keeps a back stack of
// ScreenArgs; only the top screen is alive, and going back rebuilds the one
// below from its args. Screens build into the area above the mini player,
// get a tick every 100 ms and the app's events, and delete their own timers
// and async calls in destroy(). Also the shared pieces several screens use
// (transport buttons, seek bar, format line). UI task only.
#pragma once
#include <esp_heap_caps.h>
#include <lvgl.h>
#include <stddef.h>
#include <stdint.h>

#include "EventBus.h"
#include "Widgets.h"
#include "Music/MusicLibrary.h"
#include "Music/MusicWorker.h"

enum class ScreenId : uint8_t {
  Home, NowPlaying, Library, Tracks, Groups, Artist, Playlists, Queue,
  Equalizer, Visualizer, Lyrics, FileInfo, TagEditor, Sleep, Radio, Recorder, Chiptune
};
enum class ListKind : uint8_t { Songs, Favourites, Recent, RecentlyAdded, Playlist, Album, Folder, Artist, Search };

struct ScreenArgs {
  ScreenId id;
  ListKind list;
  int param;     // playlist index, a representative track id, a Group, a track id ...
  char text[48]; // title or search text
};
ScreenArgs screenArgs(ScreenId id, ListKind list = ListKind::Songs, int param = 0, const char *text = nullptr);

class MusicNav {
public:
  virtual ~MusicNav() = default;
  virtual void open(const ScreenArgs &a) = 0; // push (rebuilt after the current event)
  virtual void back() = 0;
  virtual void reload() = 0;                  // rebuild the top screen from its args
};

class MusicScreen {
public:
  virtual ~MusicScreen() = default;
  virtual void build(lv_obj_t *parent, const ScreenArgs &a, MusicNav &nav) = 0;
  virtual void tick(uint32_t nowMs) { (void)nowMs; }  // every 100 ms from MusicApp's timer
  virtual void onArt(int trackId, ArtSize s) { (void)trackId; (void)s; }
  virtual void onLyrics(int trackId, char *text, int kind) { // takes ownership of text
    (void)trackId;
    (void)kind;
    heap_caps_free(text);
  }
  // MusicLib::generation() changed: track ids may have moved. Rebuilding is the safe default.
  virtual void onLibraryChanged() {
    if (nav_) nav_->reload();
  }
  virtual void onEvent(const UiEvent &e) { (void)e; } // anything else routed by the app
  virtual bool onBack() { return false; }             // true = handled inside the screen
  virtual bool showsMiniPlayer() const { return true; }
  virtual void pause() {}                             // the app went to the background
  virtual void resume() {}
  virtual void destroy() {}                           // delete timers / async calls
  void setNav(MusicNav *n) { nav_ = n; }

protected:
  MusicNav *nav_ = nullptr;
};

MusicScreen *createScreen(ScreenId id); // nullptr when the id has no screen

// ---------------------------------------------------------------- shared pieces
namespace MusicUi {

lv_obj_t *body(lv_obj_t *parent); // scrollable column under a header, fills the rest of the area

// "MP3 • 320 kbps", "AAC • 256 kbps", "M4A • 256 kbps", "WAV 16-bit • 44.1 kHz"
void formatLine(const MusicLib::Track &t, char *out, size_t cap);
// radio: "MP3 • 128 kbps" / "AAC" once connected, "" before
void radioFormat(char *out, size_t cap);

struct Transport {
  lv_obj_t *shuffle, *prev, *play, *next, *repeat; // repeat-one shows its own icon (with a 1)
  int sig; // last drawn state, so unchanged buttons are not redrawn
};
Transport transport(lv_obj_t *parent, int playSize); // a full-width row
void updateTransport(Transport &t);                  // play/pause, shuffle, repeat (radio hides shuffle/repeat)

struct SeekBar {
  lv_obj_t *row, *pos, *slider, *dur;
  bool remaining; // "-2:58" instead of the length
};
SeekBar seekBar(lv_obj_t *parent, bool remaining);
void updateSeek(SeekBar &s); // skipped while the knob is held

void openNowPlaying(MusicNav &nav);

// The song menu (Play next, Add to queue / Up Next, Add to playlist, File info,
// Edit tags for MP3, Sleep timer, Go to album, Go to artist). playlist >= 0
// also offers "Remove from playlist" (entry pos); changed runs after a removal.
void trackMenu(int trackId, MusicNav &nav, bool nowPlaying, int playlist = -1, int pos = -1, Ui::Cb changed = nullptr,
               void *changedUd = nullptr);
void addToPlaylist(int trackId); // playlists + "New playlist..."

// Album card for grids: Grid-size cover (child 0), title, artist; onTap gets ud.
lv_obj_t *albumCard(lv_obj_t *parent, int repId, int w, lv_event_cb_t onTap, void *ud);
lv_obj_t *albumCardCover(lv_obj_t *card);

// Spectrum view drawn from AudioService's 32 bands. The screen enables the
// spectrum (AudioService::spectrumEnable) while it is visible and calls
// spectrumUpdate about 30 times a second.
enum class SpecStyle : uint8_t { Bars, Mirror, Circle, Wave };
lv_obj_t *spectrum(lv_obj_t *parent, SpecStyle style, lv_color_t color);
void spectrumSet(lv_obj_t *spec, SpecStyle style, lv_color_t color);
void spectrumUpdate(lv_obj_t *spec);
} // namespace MusicUi
