// FLAC metadata without decoding: STREAMINFO (rate, channels, bit depth,
// duration, average bitrate), VORBIS_COMMENT (title, artist, album, track,
// year) and PICTURE (embedded JPEG/PNG cover offset and length). Pure C++17,
// zero heap allocation.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "os_logic/mp3meta.h"

namespace oslogic {

struct FlacInfo {
  char title[96];
  char artist[64];
  char album[64];
  uint16_t track;
  uint16_t year;
  uint32_t rate;       // Hz
  uint32_t bitrate;    // average bit/s
  uint32_t durationMs;
  uint64_t totalSamples;
  uint8_t channels;
  uint8_t bits;        // bits per sample (typically 16 or 24)
  uint32_t artOffset;  // embedded cover data offset in file, 0 = none
  uint32_t artLen;
  bool artPng;         // else JPEG
};

// Reads FLAC headers and tags. Returns true if a valid STREAMINFO block was found.
bool probeFlac(ReadAtFn rd, void *ctx, uint32_t fileSize, FlacInfo &out);

} // namespace oslogic
