// The screen factory: one constructor per ScreenId.
#include "MusicScreen.h"

MusicScreen *newHomeScreen();
MusicScreen *newRecorderScreen();
MusicScreen *newChiptuneScreen();
MusicScreen *newNowPlayingScreen();
MusicScreen *newRadioScreen();
MusicScreen *newLibraryScreen();
MusicScreen *newTrackListScreen();
MusicScreen *newGroupScreen();
MusicScreen *newArtistScreen();
MusicScreen *newPlaylistsScreen();
MusicScreen *newQueueScreen();
MusicScreen *newEqualizerScreen();
MusicScreen *newSleepScreen();
MusicScreen *newVisualizerScreen();
MusicScreen *newLyricsScreen();
MusicScreen *newFileInfoScreen();
MusicScreen *newTagEditorScreen();

MusicScreen *createScreen(ScreenId id) {
  switch (id) {
  case ScreenId::Home: return newHomeScreen();
  case ScreenId::Recorder: return newRecorderScreen();
  case ScreenId::Chiptune: return newChiptuneScreen();
  case ScreenId::NowPlaying: return newNowPlayingScreen();
  case ScreenId::Radio: return newRadioScreen();
  case ScreenId::Library: return newLibraryScreen();
  case ScreenId::Tracks: return newTrackListScreen();
  case ScreenId::Groups: return newGroupScreen();
  case ScreenId::Artist: return newArtistScreen();
  case ScreenId::Playlists: return newPlaylistsScreen();
  case ScreenId::Queue: return newQueueScreen();
  case ScreenId::Equalizer: return newEqualizerScreen();
  case ScreenId::Sleep: return newSleepScreen();
  case ScreenId::Visualizer: return newVisualizerScreen();
  case ScreenId::Lyrics: return newLyricsScreen();
  case ScreenId::FileInfo: return newFileInfoScreen();
  case ScreenId::TagEditor: return newTagEditorScreen();
  default: return nullptr;
  }
}
