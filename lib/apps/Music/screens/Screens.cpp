// The screen factory: one constructor per ScreenId.
#include "MusicScreen.h"

MusicScreen *newHomeScreen();
MusicScreen *newRecorderScreen();
MusicScreen *newChiptuneScreen();

MusicScreen *createScreen(ScreenId id) {
  switch (id) {
  case ScreenId::Home: return newHomeScreen();
  case ScreenId::Recorder: return newRecorderScreen();
  case ScreenId::Chiptune: return newChiptuneScreen();
  default: return nullptr;
  }
}
