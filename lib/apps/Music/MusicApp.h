// Music - MP3, AAC, M4A and WAV player in the PocketlumeOS style, following
// the system theme (Neon included): Home with a Now Playing card and tiles;
// Now Playing (cover, format chip, 32-bar spectrum, seek, shuffle/repeat,
// favourite, volume); Library (songs, albums grid, artists with an artist
// page, folders, favourites, recently played, recently added, search with
// sort); playlists and the Up Next queue; a 7-band equalizer with presets,
// bass boost and loudness; a sleep timer with fade-out; a visualizer in four
// styles; synced (.lrc) and plain lyrics; file info and an MP3 tag editor;
// internet radio (built-in stations and your own streams); plus Chiptune
// (built-in songs and a 16-step, 4-voice sequencer) and Recorder (16 kHz mono
// WAV). Playback continues in the background (MusicPlayer) after the app
// closes, with controls on the lock screen and in Control Center.
#pragma once
#include "AppBase.h"

AppBase *createMusicApp();
