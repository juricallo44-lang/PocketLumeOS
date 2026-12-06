#include "os_logic/id3write.h"

#include <stdio.h>
#include <string.h>

namespace oslogic {
namespace {

uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
uint32_t syncsafe(const uint8_t *p) {
  return (uint32_t)(p[0] & 0x7F) << 21 | (uint32_t)(p[1] & 0x7F) << 14 | (uint32_t)(p[2] & 0x7F) << 7 | (p[3] & 0x7F);
}

// Counts bytes always; stores them only when out is set (first pass sizes, second writes).
struct Sink {
  uint8_t *out;
  size_t cap;
  size_t n = 0;
  bool ok = true;
  void put(const void *p, size_t k) {
    if (out) {
      if (n + k > cap) { ok = false; return; }
      memcpy(out + n, p, k);
    }
    n += k;
  }
  void u8(uint8_t v) { put(&v, 1); }
  void u16le(uint16_t v) { u8((uint8_t)v); u8((uint8_t)(v >> 8)); }
  void frameHeader(const char *id, uint32_t len, uint16_t flags) {
    uint8_t h[10] = {(uint8_t)id[0], (uint8_t)id[1], (uint8_t)id[2], (uint8_t)id[3],
                     (uint8_t)(len >> 24), (uint8_t)(len >> 16), (uint8_t)(len >> 8), (uint8_t)len,
                     (uint8_t)(flags >> 8), (uint8_t)flags};
    put(h, 10);
  }
};

bool isAscii(const char *s) {
  for (; *s; ++s)
    if ((unsigned char)*s >= 0x80) return false;
  return true;
}

// Next code point of UTF-8 text; a stray byte stands for itself (Latin-1).
uint32_t nextCp(const unsigned char *&p) {
  unsigned c = *p++;
  int extra = c >= 0xF0 && c < 0xF8 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
  if (c >= 0x80 && !extra) return c;
  uint32_t cp = extra == 3 ? (c & 7) : extra == 2 ? (c & 0x0F) : extra == 1 ? (c & 0x1F) : c;
  for (int k = 0; k < extra; ++k) {
    if ((*p & 0xC0) != 0x80) return 0xFFFD;
    cp = cp << 6 | (*p++ & 0x3F);
  }
  return cp;
}

size_t utf16Len(const char *s) {
  size_t n = 2; // BOM
  const unsigned char *p = (const unsigned char *)s;
  while (*p) n += nextCp(p) >= 0x10000 ? 4 : 2;
  return n;
}

void textFrame(Sink &o, const char *id, const char *s) {
  if (!s || !*s) return;
  bool ascii = isAscii(s);
  size_t len = 1 + (ascii ? strlen(s) : utf16Len(s));
  o.frameHeader(id, (uint32_t)len, 0);
  if (ascii) {
    o.u8(0);
    o.put(s, strlen(s));
    return;
  }
  o.u8(1);
  o.u16le(0xFEFF);
  const unsigned char *p = (const unsigned char *)s;
  while (*p) {
    uint32_t cp = nextCp(p);
    if (cp >= 0x10000) {
      cp -= 0x10000;
      o.u16le((uint16_t)(0xD800 + (cp >> 10)));
      o.u16le((uint16_t)(0xDC00 + (cp & 0x3FF)));
    } else {
      o.u16le((uint16_t)cp);
    }
  }
}

void numberFrame(Sink &o, const char *id, uint16_t v) {
  if (!v) return;
  char b[8];
  snprintf(b, sizeof(b), "%u", (unsigned)v);
  textFrame(o, id, b);
}

bool replaced(const uint8_t *id, const TagEdit &e) {
  static const char *const kIds[] = {"TIT2", "TPE1", "TALB", "TPE2", "TCON", "TYER", "TRCK", "TDRC"};
  for (const char *k : kIds)
    if (!memcmp(id, k, 4)) return true;
  return !memcmp(id, "APIC", 4) && e.art != TagEdit::Art::Keep;
}

bool validId(const uint8_t *id) {
  for (int i = 0; i < 4; ++i)
    if (!((id[i] >= 'A' && id[i] <= 'Z') || (id[i] >= '0' && id[i] <= '9'))) return false;
  return true;
}

// Frames of a v2.3/v2.4 old tag that the edit does not replace.
void copyOld(Sink &o, const uint8_t *t, size_t len, const TagEdit &e) {
  if (!t || len < 10 || memcmp(t, "ID3", 3)) return;
  int ver = t[3];
  uint8_t flags = t[5];
  if (ver != 3 && ver != 4) return;
  if (ver == 3 && (flags & 0x80)) return; // whole-tag unsynchronisation: frames can't be copied as they are
  size_t end = 10 + (size_t)syncsafe(t + 6);
  if (end > len) end = len;
  size_t pos = 10;
  if (flags & 0x40) { // extended header
    if (pos + 4 > end) return;
    pos += ver == 3 ? 4 + be32(t + pos) : syncsafe(t + pos);
  }
  while (pos + 10 <= end && validId(t + pos)) {
    const uint8_t *h = t + pos;
    uint32_t size = ver == 3 ? be32(h + 4) : syncsafe(h + 4);
    if (!size || pos + 10 + size > end) break;
    if (!replaced(h, e)) {
      if (ver == 3) {
        o.put(h, 10 + size);
      } else if (!(h[9] & 0x0F)) { // v2.4 compression/encryption/unsync/length flags: drop
        o.frameHeader((const char *)h, size, 0);
        o.put(h + 10, size);
      }
    }
    pos += 10 + size;
  }
}

void artFrame(Sink &o, const TagEdit &e) {
  if (e.art != TagEdit::Art::Replace || !e.artData || !e.artLen) return;
  const char *mime = e.artPng ? "image/png" : "image/jpeg";
  size_t ml = strlen(mime) + 1;
  o.frameHeader("APIC", (uint32_t)(1 + ml + 1 + 1 + e.artLen), 0);
  o.u8(0);         // ISO-8859-1 description
  o.put(mime, ml); // with its NUL
  o.u8(3);         // front cover
  o.u8(0);         // empty description
  o.put(e.artData, e.artLen);
}

void frames(Sink &o, const uint8_t *old, size_t oldLen, const TagEdit &e) {
  textFrame(o, "TIT2", e.title);
  textFrame(o, "TPE1", e.artist);
  textFrame(o, "TALB", e.album);
  textFrame(o, "TPE2", e.albumArtist);
  textFrame(o, "TCON", e.genre);
  numberFrame(o, "TYER", e.year);
  numberFrame(o, "TRCK", e.track);
  artFrame(o, e);
  copyOld(o, old, oldLen, e);
}

} // namespace

size_t id3TagSize(const uint8_t *oldTag, size_t oldLen, const TagEdit &e) {
  Sink s{nullptr, 0};
  frames(s, oldTag, oldLen, e);
  return 10 + s.n;
}

bool buildId3(const uint8_t *oldTag, size_t oldLen, const TagEdit &e, uint8_t *out, size_t totalSize) {
  if (!out || totalSize < 10 || totalSize - 10 >= (1u << 28)) return false;
  if (totalSize < id3TagSize(oldTag, oldLen, e)) return false;
  Sink s{out + 10, totalSize - 10};
  frames(s, oldTag, oldLen, e);
  if (!s.ok) return false;
  memset(out + 10 + s.n, 0, totalSize - 10 - s.n);
  uint32_t sz = (uint32_t)(totalSize - 10);
  const uint8_t h[10] = {'I', 'D', '3', 3, 0, 0, (uint8_t)((sz >> 21) & 0x7F), (uint8_t)((sz >> 14) & 0x7F),
                         (uint8_t)((sz >> 7) & 0x7F), (uint8_t)(sz & 0x7F)};
  memcpy(out, h, 10);
  return true;
}

} // namespace oslogic
