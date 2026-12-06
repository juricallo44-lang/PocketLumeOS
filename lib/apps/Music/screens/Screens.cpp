// The screen factory: one constructor per ScreenId.
#include "MusicScreen.h"

MusicScreen *newHomeScreen();
MusicScreen *newRecorderScreen();
MusicScreen *newChiptuneScreen();
MusicScreen *newNowPlayingScreen();
MusicScreen *newLibraryScreen();
MusicScreen *newTrackListScreen();

MusicScreen *createScreen(ScreenId id) {
  switch (id) {
  case ScreenId::Home: return newHomeScreen();
  case ScreenId::Recorder: return newRecorderScreen();
  case ScreenId::Chiptune: return newChiptuneScreen();
  case ScreenId::NowPlaying: return newNowPlayingScreen();
  case ScreenId::Library: return newLibraryScreen();
  case ScreenId::Tracks: return newTrackListScreen();
  default: return nullptr;
  }
}
