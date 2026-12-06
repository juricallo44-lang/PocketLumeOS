// MusicPlayer — the background music player: a play queue over MusicLibrary
// track ids that keeps advancing after the Music app is closed, with repeat,
// shuffle, play-next / add-to-queue and a sleep timer that fades the volume out
// before pausing. Repeat, shuffle and fade are kept in NVS (music/*).
// UI task only; a 300 ms LVGL timer drives it (and MusicLib::poll).
#pragma once
#include <stdint.h>

#include "os_logic/playqueue.h"

namespace oslogic {
class StationList;
struct Station;
}

namespace MusicPlayer {

void begin(); // idempotent; also handles the system media controls (MediaSession)

void playIds(const uint16_t *ids, int n, int start, bool shuffle);
bool playPath(const char *path); // any MP3/WAV file; false when it can't be played
void playNext(int id);
void addToQueue(int id);
void togglePlay();
void next();
void prev(); // restarts the track when more than 3 s in
void jump(int queuePos);
void stop();
void release(); // something else (chiptune, a recording) takes the speaker: stop driving it

bool active();   // the queue drives the audio engine
bool playing();  // active and not paused
int current();   // track id or -1
const oslogic::PlayQueue &queue();
bool queueRemove(int pos);
bool queueMove(int from, int to);
void queueClearUpcoming();

oslogic::Repeat repeat();
void setRepeat(oslogic::Repeat r);
bool shuffle();
void setShuffle(bool on); // turning it on shuffles what is still to come

void setSleepMinutes(uint32_t minutes); // 0 = off
void setSleepEndOfTrack();
bool sleepOn();
bool sleepEndOfTrack();
uint32_t sleepLeftMs();
uint32_t sleepMinutes(); // the chosen length (0 for off or end of track)
bool fade();
void setFade(bool on);

uint32_t changes(); // bumps when the current track or the queue changes

// Tag editor: if track `id` is the one playing, it is stopped (true) so its
// file can be rewritten; endEdit() starts it again at the same position,
// paused if it was paused, unless something else was started meanwhile.
bool beginEdit(int id);
void endEdit();

// Internet radio. Playing a station stops a file and the other way round;
// next/prev step through the stations; play/pause stops and restarts the
// live stream. The station list belongs to the Music app.
void setStations(const oslogic::StationList *list);
bool playStation(int index); // false when there is no such station
bool radio();                // the radio is the current source
int station();               // -1 when not radio
const oslogic::Station *currentStation(); // the playing station, nullptr when not radio
void stationMoved(int index);             // the list changed: the playing station is now at index (-1 = gone: stop)

} // namespace MusicPlayer
