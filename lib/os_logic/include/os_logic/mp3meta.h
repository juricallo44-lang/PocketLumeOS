// MP3 metadata without decoding: ID3v2.2/2.3/2.4 and ID3v1 tags (title,
// artist, album, genre, track, year, embedded cover position), MPEG audio
// frame headers, Xing/Info/VBRI headers (exact VBR length and seek table),
// duration and seek offsets. Reads go through a callback so the caller can
// fetch only the bytes needed from a file. Text comes out as UTF-8.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace oslogic {

// Reads up to len bytes at off; returns bytes read.
using ReadAtFn = size_t (*)(void *ctx, uint32_t off, uint8_t *buf, size_t len);

struct Id3Info {
  char title[96];
  char artist[64];
  char album[64];
  char albumArtist[64]; // TPE2 / TP2
  char genre[32];
  uint16_t track;
  uint16_t year;
  uint32_t tagSize;   // bytes of ID3v2 at the start (audio begins here), 0 = none
  uint32_t artOffset; // embedded picture data (file offset), 0 = none
  uint32_t artLen;
  bool artPng;        // else JPEG
};

// ID3v2 first, then ID3v1 for fields still empty. False when the file has neither.
bool readId3(ReadAtFn rd, void *ctx, uint32_t fileSize, Id3Info &out);

struct Mp3Frame {
  uint8_t version;  // 1 = MPEG-1, 2 = MPEG-2, 25 = MPEG-2.5
  uint8_t layer;    // 1..3
  uint32_t bitrate; // bit/s
  uint32_t rate;    // Hz
  uint8_t channels;
  uint16_t samples; // per frame
  uint32_t length;  // bytes including header
};
bool parseMp3Header(const uint8_t h[4], Mp3Frame &out);

struct Mp3Info {
  uint32_t audioStart; // first frame
  uint32_t audioBytes; // up to the ID3v1 tag
  Mp3Frame first;
  uint32_t frames;     // from Xing/VBRI, 0 = unknown
  uint32_t durationMs;
  uint32_t avgBitrate; // bit/s
  bool vbr;
  bool hasToc;
  uint8_t toc[100];
};
// Finds the first real frame at or after `from` (two consecutive headers must agree).
bool probeMp3(ReadAtFn rd, void *ctx, uint32_t fileSize, uint32_t from, Mp3Info &out);
// File offset to start decoding at `ms` (Xing seek table when present, else linear).
uint32_t mp3SeekOffset(const Mp3Info &mi, uint32_t ms);

// ID3v1 genre name for a 0-based genre number; nullptr when out of range.
const char *id3GenreName(int index);

} // namespace oslogic
