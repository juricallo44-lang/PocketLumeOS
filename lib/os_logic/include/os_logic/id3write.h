// ID3v2.3 tag writer for the tag editor. Builds a whole new tag from the
// edited fields plus every other frame of the old tag, so comments, lyrics
// and custom frames survive an edit. Pure C++17, no allocations.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace oslogic {

struct TagEdit {
  const char *title, *artist, *album, *albumArtist, *genre; // UTF-8; nullptr or "" = remove the frame
  uint16_t year, track;                                     // 0 = remove
  enum class Art : uint8_t { Keep, Replace, Remove } art;
  const uint8_t *artData; // for Replace
  size_t artLen;
  bool artPng;
};

// Size of the new tag without padding. oldTag = the file's ID3v2 tag bytes (header included) or nullptr.
size_t id3TagSize(const uint8_t *oldTag, size_t oldLen, const TagEdit &e);
// Writes a complete ID3v2.3 tag of exactly totalSize bytes (>= id3TagSize; the rest is zero padding).
// Frames other than TIT2 TPE1 TALB TPE2 TCON TYER TRCK APIC are copied from a v2.3 or v2.4 old tag
// (v2.4 sizes re-encoded; v2.2 old frames are dropped). Text: ISO-8859-1 when ASCII, else UTF-16 with BOM.
// oldTag and out must not overlap.
bool buildId3(const uint8_t *oldTag, size_t oldLen, const TagEdit &e, uint8_t *out, size_t totalSize);

} // namespace oslogic
