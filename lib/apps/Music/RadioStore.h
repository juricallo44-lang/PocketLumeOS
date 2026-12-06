// RadioStore — the internet radio stations: a built-in starter list plus the
// owner's own streams, favourites (pinned first) and the last station played,
// kept in /littlefs/radio.json:
//   { "v":1, "own":[{"name":..,"url":..}], "fav":[url...], "last":url }
// Every change is saved at once and keeps MusicPlayer pointing at the station
// that is playing (favouriting or moving a station changes its index).
// UI task only.
#pragma once
#include "os_logic/stations.h"

namespace RadioStore {

void begin();                       // loads the file, adds the built-ins, hands the list to MusicPlayer (idempotent)
const oslogic::StationList *list(); // favourites first, then the rest in order; nullptr before begin()
bool save();                        // Storage::saveJson of the file
int lastStation();                  // index of the last station played, -1 when none
void setLastStation(int i);

int add(const char *name, const char *url); // own stream; index, -1 when the URL is invalid or already listed
bool edit(int i, const char *name, const char *url);
bool remove(int i);
bool setFav(int i, bool on);
bool move(int from, int to);

} // namespace RadioStore
