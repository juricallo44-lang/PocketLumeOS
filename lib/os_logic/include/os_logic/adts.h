// AAC ADTS frame headers (raw .aac files and radio streams). Pure C++17.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "os_logic/mp3meta.h" // ReadAtFn

namespace oslogic {

struct AdtsHeader {
  uint32_t rate;
  uint8_t channels;
  uint16_t frameLen; // whole frame, header included
  uint8_t profile;   // audio object type (2 = AAC LC)
};

bool parseAdtsHeader(const uint8_t *h, size_t len, AdtsHeader &out); // needs 7 bytes
// Duration estimate for a .aac file: average frame length over the first frames, total size / that.
bool probeAdts(ReadAtFn rd, void *ctx, uint32_t fileSize, uint32_t &durationMs, uint32_t &bitrate, AdtsHeader &first);

} // namespace oslogic
