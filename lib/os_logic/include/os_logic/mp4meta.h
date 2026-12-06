// M4A/MP4 audio without decoding: the AAC track's decoder config, rate,
// channels and duration, iTunes tags (ilst) with the cover position, and the
// sample table (where each AAC frame sits in the file). Atoms are walked by
// size through a read callback, so moov may come before or after mdat.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "os_logic/mp3meta.h" // ReadAtFn

namespace oslogic {

struct Mp4Info {
  bool aac;                 // mp4a with an AAC AudioSpecificConfig
  uint8_t asc[16];          // decoder config from esds
  uint8_t ascLen;
  uint32_t rate, timescale, durationMs, avgBitrate, sampleCount;
  uint8_t channels;
  char title[96], artist[64], album[64], albumArtist[64], genre[32];
  uint16_t track, year;
  uint32_t artOffset, artLen; // embedded cover (file offset), 0 = none
  bool artPng;                // else JPEG
};

// False when the file is not MP4 or has no audio track; aac tells whether it can be played.
bool probeMp4(ReadAtFn rd, void *ctx, uint32_t fileSize, Mp4Info &out);

using AllocFn = void *(*)(size_t);
using FreeFn = void (*)(void *);

// The audio track's sample table: stsz, stco or co64, stsc, stts.
class Mp4Samples {
public:
  Mp4Samples() = default;
  Mp4Samples(const Mp4Samples &) = delete;
  Mp4Samples &operator=(const Mp4Samples &) = delete;
  ~Mp4Samples() { release(); }
  bool load(ReadAtFn rd, void *ctx, uint32_t fileSize, AllocFn a, FreeFn f);
  void release();
  uint32_t count() const { return n_; }
  bool sample(uint32_t i, uint32_t &offset, uint32_t &size) const;
  uint32_t sampleForMs(uint32_t ms) const; // last sample when past the end

private:
  uint32_t sizeOf(uint32_t i) const { return sizes_ ? sizes_[i] : constSize_; }
  FreeFn free_ = nullptr;
  uint32_t n_ = 0;
  uint32_t covered_ = 0; // samples the chunk map reaches
  uint32_t constSize_ = 0;
  uint32_t *sizes_ = nullptr;
  uint32_t chunks_ = 0;
  uint32_t *chunkOff_ = nullptr;
  uint32_t *chunkFirst_ = nullptr;
  uint32_t runs_ = 0;
  uint32_t *stts_ = nullptr; // (count, delta) pairs
  uint32_t timescale_ = 0;
};

} // namespace oslogic
