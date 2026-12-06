#include "os_logic/mp3meta.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

namespace oslogic {
namespace {

const char *const kGenres[] = {
    "Blues",       "Classic Rock", "Country",     "Dance",        "Disco",       "Funk",         "Grunge",
    "Hip-Hop",     "Jazz",         "Metal",       "New Age",      "Oldies",      "Other",        "Pop",
    "R&B",         "Rap",          "Reggae",      "Rock",         "Techno",      "Industrial",   "Alternative",
    "Ska",         "Death Metal",  "Pranks",      "Soundtrack",   "Euro-Techno", "Ambient",      "Trip-Hop",
    "Vocal",       "Jazz+Funk",    "Fusion",      "Trance",       "Classical",   "Instrumental", "Acid",
    "House",       "Game",         "Sound Clip",  "Gospel",       "Noise",       "Alt. Rock",    "Bass",
    "Soul",        "Punk",         "Space",       "Meditative",   "Instrumental Pop", "Instrumental Rock", "Ethnic",
    "Gothic",      "Darkwave",     "Techno-Industrial", "Electronic", "Pop-Folk", "Eurodance",  "Dream",
    "Southern Rock", "Comedy",     "Cult",        "Gangsta",      "Top 40",      "Christian Rap", "Pop/Funk",
    "Jungle",      "Native American", "Cabaret",  "New Wave",     "Psychedelic", "Rave",         "Showtunes",
    "Trailer",     "Lo-Fi",        "Tribal",      "Acid Punk",    "Acid Jazz",   "Polka",        "Retro",
    "Musical",     "Rock & Roll",  "Hard Rock"};
constexpr int kGenreCount = (int)(sizeof(kGenres) / sizeof(kGenres[0]));

uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
uint32_t be24(const uint8_t *p) { return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]; }
uint32_t syncsafe(const uint8_t *p) {
  return (uint32_t)(p[0] & 0x7F) << 21 | (uint32_t)(p[1] & 0x7F) << 14 | (uint32_t)(p[2] & 0x7F) << 7 | (p[3] & 0x7F);
}

size_t putUtf8(unsigned cp, char *out, size_t k, size_t cap) {
  char tmp[4];
  size_t n;
  if (cp < 0x80) {
    tmp[0] = (char)cp;
    n = 1;
  } else if (cp < 0x800) {
    tmp[0] = (char)(0xC0 | (cp >> 6));
    tmp[1] = (char)(0x80 | (cp & 0x3F));
    n = 2;
  } else if (cp < 0x10000) {
    tmp[0] = (char)(0xE0 | (cp >> 12));
    tmp[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    tmp[2] = (char)(0x80 | (cp & 0x3F));
    n = 3;
  } else {
    tmp[0] = (char)(0xF0 | (cp >> 18));
    tmp[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    tmp[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    tmp[3] = (char)(0x80 | (cp & 0x3F));
    n = 4;
  }
  if (k + n >= cap) return k;
  memcpy(out + k, tmp, n);
  return k + n;
}

void trim(char *s) {
  size_t n = strlen(s);
  while (n && (s[n - 1] == ' ' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = 0;
  size_t i = 0;
  while (s[i] == ' ') ++i;
  if (i) memmove(s, s + i, n - i + 1);
}

// ID3 text (encoding byte first) -> UTF-8; stops at the first NUL.
void decodeText(const uint8_t *p, size_t len, char *out, size_t cap) {
  size_t k = 0;
  out[0] = 0;
  if (!len || !cap) return;
  uint8_t enc = p[0];
  ++p;
  --len;
  if (enc == 1 || enc == 2) {
    bool le = enc == 1;
    size_t i = 0;
    if (enc == 1 && len >= 2) {
      if (p[0] == 0xFF && p[1] == 0xFE) i = 2;
      else if (p[0] == 0xFE && p[1] == 0xFF) {
        le = false;
        i = 2;
      }
    }
    for (; i + 1 < len; i += 2) {
      unsigned u = le ? (unsigned)(p[i] | p[i + 1] << 8) : (unsigned)(p[i] << 8 | p[i + 1]);
      if (u == 0) break;
      if (u >= 0xD800 && u < 0xDC00 && i + 3 < len) {
        unsigned lo = le ? (unsigned)(p[i + 2] | p[i + 3] << 8) : (unsigned)(p[i + 2] << 8 | p[i + 3]);
        if (lo >= 0xDC00 && lo < 0xE000) {
          u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
          i += 2;
        }
      }
      k = putUtf8(u, out, k, cap);
    }
  } else if (enc == 3) {
    for (size_t i = 0; i < len && p[i] && k + 1 < cap; ++i) out[k++] = (char)p[i];
  } else {
    for (size_t i = 0; i < len && p[i]; ++i) k = putUtf8(p[i], out, k, cap);
  }
  out[k] = 0;
  trim(out);
}

void latin1(const uint8_t *p, size_t len, char *out, size_t cap) {
  size_t k = 0;
  for (size_t i = 0; i < len && p[i]; ++i) k = putUtf8(p[i], out, k, cap);
  out[k] = 0;
  trim(out);
}

// "(17)Rock", "(17)", "17" or "Rock" -> a name
void genreName(char *g, size_t cap) {
  const char *s = g;
  bool paren = *s == '(';
  if (paren) ++s;
  if (*s < '0' || *s > '9') return;
  int n = atoi(s);
  while (*s >= '0' && *s <= '9') ++s;
  if (paren && *s == ')') ++s;
  else if (paren || *s) return;
  if (*s) {
    memmove(g, s, strlen(s) + 1);
  } else if (n >= 0 && n < kGenreCount) {
    strncpy(g, kGenres[n], cap - 1);
    g[cap - 1] = 0;
  }
}

bool idIs(const char *id, size_t n, const char *a, const char *b) {
  return (strlen(a) == n && !memcmp(id, a, n)) || (b && strlen(b) == n && !memcmp(id, b, n));
}

void readV1(ReadAtFn rd, void *ctx, uint32_t fileSize, Id3Info &out, bool &found) {
  if (fileSize < 128) return;
  uint8_t t[128];
  if (rd(ctx, fileSize - 128, t, sizeof(t)) != sizeof(t) || memcmp(t, "TAG", 3)) return;
  found = true;
  if (!out.title[0]) latin1(t + 3, 30, out.title, sizeof(out.title));
  if (!out.artist[0]) latin1(t + 33, 30, out.artist, sizeof(out.artist));
  if (!out.album[0]) latin1(t + 63, 30, out.album, sizeof(out.album));
  if (!out.year) {
    char y[5] = {(char)t[93], (char)t[94], (char)t[95], (char)t[96], 0};
    out.year = (uint16_t)atoi(y);
  }
  if (!out.track && t[125] == 0 && t[126]) out.track = t[126];
  if (!out.genre[0] && t[127] < kGenreCount) {
    strncpy(out.genre, kGenres[t[127]], sizeof(out.genre) - 1);
    out.genre[sizeof(out.genre) - 1] = 0;
  }
}
} // namespace

const char *id3GenreName(int index) { return index >= 0 && index < kGenreCount ? kGenres[index] : nullptr; }

bool readId3(ReadAtFn rd, void *ctx, uint32_t fileSize, Id3Info &out) {
  memset(&out, 0, sizeof(out));
  bool found = false;
  uint8_t h[10];
  if (fileSize >= 10 && rd(ctx, 0, h, 10) == 10 && !memcmp(h, "ID3", 3) && h[3] >= 2 && h[3] <= 4) {
    found = true;
    const int ver = h[3];
    const uint8_t flags = h[5];
    uint32_t size = syncsafe(h + 6);
    out.tagSize = 10 + size + ((ver == 4 && (flags & 0x10)) ? 10 : 0);
    uint32_t end = 10 + size;
    if (end > fileSize) end = fileSize;
    uint32_t pos = 10;
    if ((flags & 0x40) && ver >= 3) { // extended header
      uint8_t e[4];
      if (rd(ctx, pos, e, 4) == 4) pos += ver == 3 ? 4 + be32(e) : syncsafe(e);
    }
    const uint32_t hdr = ver == 2 ? 6 : 10;
    const size_t idLen = ver == 2 ? 3 : 4;
    uint8_t artType = 0xFF;
    while (pos + hdr <= end) {
      uint8_t fh[10];
      if (rd(ctx, pos, fh, hdr) != hdr) break;
      if (fh[0] == 0) break; // padding
      const char *id = reinterpret_cast<const char *>(fh);
      uint32_t fsize = ver == 2 ? be24(fh + 3) : ver == 3 ? be32(fh + 4) : syncsafe(fh + 4);
      uint16_t fflags = ver == 2 ? 0 : (uint16_t)(fh[8] << 8 | fh[9]);
      uint32_t body = pos + hdr;
      if (fsize == 0 || body + fsize > end) break;
      bool packed = ver == 3 ? (fflags & 0x00C0) != 0 : ver == 4 ? (fflags & 0x000C) != 0 : false;
      if (!packed) {
        char *dst = nullptr;
        size_t cap = 0;
        int numeric = 0; // 1 track, 2 year, 3 genre
        if (idIs(id, idLen, "TIT2", "TT2")) dst = out.title, cap = sizeof(out.title);
        else if (idIs(id, idLen, "TPE1", "TP1")) dst = out.artist, cap = sizeof(out.artist);
        else if (idIs(id, idLen, "TALB", "TAL")) dst = out.album, cap = sizeof(out.album);
        else if (idIs(id, idLen, "TPE2", "TP2")) dst = out.albumArtist, cap = sizeof(out.albumArtist);
        else if (idIs(id, idLen, "TCON", "TCO")) dst = out.genre, cap = sizeof(out.genre), numeric = 3;
        else if (idIs(id, idLen, "TRCK", "TRK")) numeric = 1;
        else if (idIs(id, idLen, "TYER", "TYE") || idIs(id, idLen, "TDRC", nullptr)) numeric = 2;
        if (dst || numeric) {
          uint8_t buf[256];
          size_t n = fsize < sizeof(buf) ? fsize : sizeof(buf);
          if (rd(ctx, body, buf, n) == n) {
            char tmp[96];
            if (dst) {
              decodeText(buf, n, dst, cap);
              if (numeric == 3) genreName(dst, cap);
            } else {
              decodeText(buf, n, tmp, sizeof(tmp));
              if (numeric == 1) out.track = (uint16_t)atoi(tmp);
              else out.year = (uint16_t)atoi(tmp);
            }
          }
        } else if (idIs(id, idLen, "APIC", "PIC")) {
          uint8_t buf[160];
          size_t n = fsize < sizeof(buf) ? fsize : sizeof(buf);
          if (rd(ctx, body, buf, n) == n && n > 4) {
            uint8_t enc = buf[0];
            size_t i = 1;
            bool png = false;
            if (ver == 2) {
              png = !strncasecmp(reinterpret_cast<const char *>(buf + 1), "PNG", 3);
              i = 4;
            } else {
              const char *mime = reinterpret_cast<const char *>(buf + 1);
              size_t ml = 0;
              while (i + ml < n && buf[i + ml]) ++ml;
              png = ml >= 3 && (strstr(mime, "png") || strstr(mime, "PNG"));
              i += ml + 1;
            }
            uint8_t ptype = i < n ? buf[i] : 0;
            ++i;
            if (enc == 1 || enc == 2) { // UTF-16 description: double NUL
              while (i + 1 < n && (buf[i] || buf[i + 1])) i += 2;
              i += 2;
            } else {
              while (i < n && buf[i]) ++i;
              ++i;
            }
            bool better = out.artOffset == 0 || (ptype == 3 && artType != 3);
            if (i < n && i < fsize && better) {
              out.artOffset = body + (uint32_t)i;
              out.artLen = fsize - (uint32_t)i;
              out.artPng = png;
              artType = ptype;
            }
          }
        }
      }
      pos = body + fsize;
    }
  }
  readV1(rd, ctx, fileSize, out, found);
  return found;
}

bool parseMp3Header(const uint8_t h[4], Mp3Frame &f) {
  static const uint16_t kBr[5][16] = {
      {0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448, 0}, // V1 L1
      {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 0},    // V1 L2
      {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0},     // V1 L3
      {0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256, 0},    // V2 L1
      {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0},         // V2 L2/L3
  };
  static const uint32_t kRates[3] = {44100, 48000, 32000};
  if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0) return false;
  int v = (h[1] >> 3) & 3, l = (h[1] >> 1) & 3, bi = h[2] >> 4, si = (h[2] >> 2) & 3;
  if (v == 1 || l == 0 || bi == 0 || bi == 15 || si == 3) return false;
  f.version = v == 3 ? 1 : v == 2 ? 2 : 25;
  f.layer = (uint8_t)(4 - l);
  int row = f.version == 1 ? f.layer - 1 : (f.layer == 1 ? 3 : 4);
  f.bitrate = (uint32_t)kBr[row][bi] * 1000;
  f.rate = kRates[si] >> (f.version == 1 ? 0 : f.version == 2 ? 1 : 2);
  f.channels = (h[3] >> 6) == 3 ? 1 : 2;
  uint32_t pad = (h[2] >> 1) & 1;
  if (f.layer == 1) {
    f.samples = 384;
    f.length = (12 * f.bitrate / f.rate + pad) * 4;
  } else {
    f.samples = (f.layer == 3 && f.version != 1) ? 576 : 1152;
    f.length = (f.samples / 8) * f.bitrate / f.rate + pad;
  }
  return f.length >= 24;
}

bool probeMp3(ReadAtFn rd, void *ctx, uint32_t fileSize, uint32_t from, Mp3Info &mi) {
  memset(&mi, 0, sizeof(mi));
  uint32_t audioEnd = fileSize;
  uint8_t tag[3];
  if (fileSize >= 128 && rd(ctx, fileSize - 128, tag, 3) == 3 && !memcmp(tag, "TAG", 3)) audioEnd -= 128;
  static constexpr size_t kWin = 2048;
  uint8_t buf[kWin];
  uint32_t limit = from + 256 * 1024 < audioEnd ? from + 256 * 1024 : audioEnd;
  for (uint32_t base = from; base + 4 <= limit; base += kWin - 4) {
    size_t n = rd(ctx, base, buf, kWin);
    if (n < 4) break;
    for (size_t i = 0; i + 4 <= n; ++i) {
      Mp3Frame f;
      if (buf[i] != 0xFF || !parseMp3Header(buf + i, f)) continue;
      uint32_t at = base + (uint32_t)i;
      if (at + f.length + 4 <= audioEnd) { // the next frame must agree
        uint8_t nh[4];
        Mp3Frame g;
        if (rd(ctx, at + f.length, nh, 4) != 4 || !parseMp3Header(nh, g) || g.version != f.version ||
            g.layer != f.layer || g.rate != f.rate)
          continue;
      }
      mi.audioStart = at;
      mi.audioBytes = audioEnd - at;
      mi.first = f;
      // Xing / Info / VBRI in the first frame
      uint8_t fr[200];
      size_t fn = rd(ctx, at, fr, sizeof(fr));
      size_t side = f.version == 1 ? (f.channels == 1 ? 17 : 32) : (f.channels == 1 ? 9 : 17);
      size_t x = 4 + side;
      if (fn >= x + 8 && (!memcmp(fr + x, "Xing", 4) || !memcmp(fr + x, "Info", 4))) {
        mi.vbr = !memcmp(fr + x, "Xing", 4);
        uint32_t flags = be32(fr + x + 4);
        size_t p = x + 8;
        if ((flags & 1) && fn >= p + 4) {
          mi.frames = be32(fr + p);
          p += 4;
        }
        if ((flags & 2) && fn >= p + 4) {
          uint32_t bytes = be32(fr + p);
          if (bytes > 0 && bytes <= mi.audioBytes) mi.audioBytes = bytes;
          p += 4;
        }
        if ((flags & 4) && fn >= p + 100) {
          memcpy(mi.toc, fr + p, 100);
          mi.hasToc = true;
        }
      } else if (fn >= 36 + 18 && !memcmp(fr + 36, "VBRI", 4)) {
        mi.vbr = true;
        uint32_t bytes = be32(fr + 36 + 10);
        if (bytes > 0 && bytes <= mi.audioBytes) mi.audioBytes = bytes;
        mi.frames = be32(fr + 36 + 14);
      }
      if (mi.frames) {
        uint64_t samples = (uint64_t)mi.frames * f.samples;
        mi.durationMs = (uint32_t)(samples * 1000 / f.rate);
        mi.avgBitrate = mi.durationMs ? (uint32_t)((uint64_t)mi.audioBytes * 8000 / mi.durationMs) : f.bitrate;
      } else {
        mi.avgBitrate = f.bitrate;
        mi.durationMs = f.bitrate ? (uint32_t)((uint64_t)mi.audioBytes * 8000 / f.bitrate) : 0;
      }
      return true;
    }
    if (n < kWin) break;
  }
  return false;
}

uint32_t mp3SeekOffset(const Mp3Info &mi, uint32_t ms) {
  if (!mi.durationMs || !mi.audioBytes) return mi.audioStart;
  if (ms >= mi.durationMs) ms = mi.durationMs - 1;
  double pct = (double)ms / (double)mi.durationMs;
  double frac;
  if (mi.hasToc) {
    double p = pct * 100.0;
    int i = (int)p;
    if (i > 99) i = 99;
    double a = mi.toc[i], b = i < 99 ? mi.toc[i + 1] : 256.0;
    frac = (a + (b - a) * (p - i)) / 256.0;
  } else {
    frac = pct;
  }
  return mi.audioStart + (uint32_t)(frac * mi.audioBytes);
}

} // namespace oslogic
