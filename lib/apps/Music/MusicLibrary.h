// MusicLibrary — the system-wide music index shared by the Music app and the
// background player: every MP3, WAV, AAC and M4A file on the SD card and in
// internal storage, in any folder (system folders skipped), with the tag
// title, artist, album, track number, duration, format, the position of
// embedded cover art, a folder cover image (cover/folder/front/album .jpg/.png)
// and when the library first saw the file (Recently added).
//
// The scan runs on a low-priority task on core 0 into a separate table; the
// UI task swaps it in from poll(), so the table the UI reads never changes
// under it. Track ids are indices into the table, sorted by title; they change
// after a rescan (remap hook). Favourites, recently played, playlists and the
// "added" times (by path hash) are stored in /littlefs/music_lists.json
// (saved shortly after a change).
//
// Everything except the scan task itself runs on the UI task.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "os_logic/musicscan.h"

namespace MusicLib {

constexpr int kMaxTracks = 1500;
constexpr int kMaxPlaylists = 32;
constexpr int kMaxPlaylistTracks = 300;
constexpr int kMaxRecent = 30;
constexpr int kNameLen = 40;
constexpr int kMaxRecentlyAdded = 100;
constexpr uint16_t kNoFolderArt = 0xFFFF;

struct Track {
  char path[256];
  char title[72];
  char artist[56];
  char album[56];
  uint32_t hash;      // of path
  uint32_t durMs;
  uint32_t size;
  uint32_t rate;
  uint32_t bitrate;   // bit/s (average for VBR)
  uint32_t artOffset; // embedded picture in the file, 0 = none
  uint32_t artLen;
  uint16_t trackNo;
  uint16_t year;
  uint8_t channels;
  uint8_t bits;       // WAV sample size, 0 for compressed files
  uint8_t codec;      // oslogic::MusicExt
  uint16_t folderArt; // folder cover image (internal name table), kNoFolderArt = none
  uint32_t added;     // epoch seconds the library first saw the file, 0 = unknown
  bool mp3;           // codec == Mp3 (kept for older callers)
  bool vbr;
  bool valid;         // playable
  bool fav;
  bool artPng;
  bool extra;         // opened from elsewhere (not under /music)
};

void begin();     // allocate, load the lists, start the first scan (idempotent)
void rescan();
bool scanning();
int scanned();    // files examined by the running scan
int skippedOverLimit(); // playable files the last scan left out (kMaxTracks reached)
void poll();      // takes over a finished scan, saves changed lists (called every few hundred ms)
uint32_t generation(); // changes whenever the table or the lists change
// Called before a new table replaces the old one: newId[old id] (-1 = gone),
// the old and the new count. oldCount 0 with tracks before: no map, every id is lost.
using RemapFn = void (*)(const int32_t *newId, int oldCount, int newCount);
void addRemapHook(RemapFn fn); // up to 4 (the player, the app's screens)

int count();
const Track *track(int id); // nullptr when out of range
int find(const char *path);
int ensure(const char *path); // id for any playable file; adds files from outside /music
const char *artistOf(const Track &t); // "Unknown artist" when empty
const char *albumOf(const Track &t);
void folderOf(const Track &t, char *out, size_t cap); // name of the parent folder
void fmtDuration(uint32_t ms, char *out, size_t cap); // 3:07 or 1:02:03

// favourites
void setFav(int id, bool on);
int favorites(uint16_t *out, int max);
// recently played (newest first)
void noteRecent(int id);
int recent(uint16_t *out, int max);
// recently added (newest first)
int recentlyAdded(uint16_t *out, int max);

// playlists
int playlistCount();
const char *playlistName(int i);
int playlistSize(int i);                 // entries, including ones not currently in the library
int playlistCreate(const char *name);    // index or -1
bool playlistRename(int i, const char *name);
bool playlistDelete(int i);
bool playlistAdd(int i, int id);
bool playlistRemoveAt(int i, int k);     // k = position among playlistTracks()
int playlistTracks(int i, uint16_t *out, int max); // entries found in the library

// groups for Albums / Artists / Folders: one representative track per group,
// sorted by name. Returns the group count; members() lists a group's tracks.
enum class Group : uint8_t { Album, Artist, Folder };
int groups(Group g, uint16_t *firstIds, uint16_t *counts, int max);
bool sameGroup(Group g, const Track &a, const Track &b);
int members(Group g, int representative, uint16_t *out, int max); // album order for albums

// Where a track's cover comes from: the picture embedded in the file first,
// else the folder image (off 0, len = its file size). False when neither.
bool artSource(int id, char *path, size_t cap, uint32_t &off, uint32_t &len, bool &png);
// Cover art bytes from artSource (heap_caps_malloc, the caller frees); nullptr when none.
uint8_t *readArt(int id, size_t &len);
// After a tag save: the table shows the new tags without a rescan.
void updateTags(int id, const char *title, const char *artist, const char *album, uint16_t year, uint16_t trackNo);
// After a tag save: the file's new size and where its embedded cover now is (0 = none).
void updateFile(int id, uint32_t size, uint32_t artOffset, uint32_t artLen, bool artPng);

} // namespace MusicLib
