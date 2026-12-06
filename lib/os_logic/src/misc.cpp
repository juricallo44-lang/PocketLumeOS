#include "os_logic/misc.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace oslogic {

uint32_t uniformBelow(Rng32 rng, void *ctx, uint32_t n) {
  if (n <= 1) return 0;
  uint32_t limit = (uint32_t)(0x100000000ull - (0x100000000ull % n)); // largest multiple of n
  for (;;) {
    uint32_t r = rng(ctx);
    if (limit == 0 || r < limit) return r % n;
  }
}

int32_t uniformRange(Rng32 rng, void *ctx, int32_t lo, int32_t hi) {
  if (hi < lo) {
    int32_t t = lo;
    lo = hi;
    hi = t;
  }
  uint32_t span = (uint32_t)((int64_t)hi - (int64_t)lo + 1);
  if (span == 0) return (int32_t)rng(ctx); // full 32-bit range
  return (int32_t)((int64_t)lo + uniformBelow(rng, ctx, span));
}

double passwordEntropyBits(size_t length, size_t pool) {
  if (!length || pool < 2) return 0;
  return (double)length * log2((double)pool);
}

int passwordStrengthLevel(double bits) {
  if (bits < 40) return 0;
  if (bits < 60) return 1;
  if (bits < 100) return 2;
  return 3;
}

const char *passwordStrength(double bits) {
  static const char *const kNames[] = {"Weak", "Fair", "Strong", "Very strong"};
  return kNames[passwordStrengthLevel(bits)];
}

size_t buildCharPool(bool upper, bool lower, bool digits, bool symbols, bool excl, char *pool, size_t cap) {
  size_t n = 0;
  auto add = [&](const char *set) {
    for (const char *p = set; *p && n + 1 < cap; ++p) {
      if (excl && strchr("0O1lI", *p)) continue;
      pool[n++] = *p;
    }
  };
  if (upper) add("ABCDEFGHIJKLMNOPQRSTUVWXYZ");
  if (lower) add("abcdefghijklmnopqrstuvwxyz");
  if (digits) add("0123456789");
  if (symbols) add("!@#$%^&*()-_=+[]{};:,.<>?/~");
  pool[n] = 0;
  return n;
}

bool parseCents(const char *s, int64_t &cents) {
  while (*s == ' ') ++s;
  bool neg = false;
  if (*s == '-') {
    neg = true;
    ++s;
  } else if (*s == '+') {
    ++s;
  }
  int64_t whole = 0;
  int frac = 0, fd = 0;
  bool any = false, dot = false;
  for (; *s; ++s) {
    if (*s == ',' && !dot) continue;
    if (*s == '.' && !dot) {
      dot = true;
      continue;
    }
    if (!isdigit((unsigned char)*s)) {
      if (*s == ' ') continue;
      return false;
    }
    any = true;
    if (!dot) {
      whole = whole * 10 + (*s - '0');
      if (whole > 900000000000000LL) return false;
    } else if (fd < 2) {
      frac = frac * 10 + (*s - '0');
      ++fd;
    }
  }
  if (!any) return false;
  if (fd == 1) frac *= 10;
  cents = whole * 100 + frac;
  if (neg) cents = -cents;
  return true;
}

void formatCents(int64_t cents, char *out, size_t cap, bool thousands) {
  bool neg = cents < 0;
  uint64_t a = neg ? (uint64_t)(-cents) : (uint64_t)cents;
  uint64_t whole = a / 100;
  unsigned frac = (unsigned)(a % 100);
  char w[32];
  snprintf(w, sizeof(w), "%llu", (unsigned long long)whole);
  char g[48];
  size_t gl = 0, wl = strlen(w);
  for (size_t i = 0; i < wl; ++i) {
    g[gl++] = w[i];
    size_t rem = wl - i - 1;
    if (thousands && rem && rem % 3 == 0) g[gl++] = ',';
  }
  g[gl] = 0;
  snprintf(out, cap, "%s%s.%02u", neg ? "-" : "", g, frac);
}

int64_t percentOfCents(int64_t cents, int32_t bp) {
  // cents * bp / 10000 with rounding half away from zero, without a 128-bit
  // type (Xtensa has none): split cents into a multiple of 10000 plus remainder.
  int64_t hi = cents / 10000;          // exact part
  int64_t lo = cents % 10000;          // |lo| < 10000, same sign as cents
  int64_t q = hi * bp;                 // hi*bp*10000/10000
  int64_t p = lo * (int64_t)bp;        // < 1e4 * 2^31: fits
  int64_t pq = p / 10000;
  int64_t pr = p % 10000;
  q += pq;
  if (pr * 2 >= 10000) ++q;
  else if (pr * 2 <= -10000) --q;
  return q;
}

int habitCurrentStreak(uint64_t h) {
  int i = (h & 1) ? 0 : 1; // today not done yet: streak may continue from yesterday
  int n = 0;
  while (i < 64 && (h >> i) & 1) {
    ++n;
    ++i;
  }
  return n;
}

int habitBestStreak(uint64_t h) {
  int best = 0, cur = 0;
  for (int i = 0; i < 64; ++i) {
    if ((h >> i) & 1) {
      if (++cur > best) best = cur;
    } else {
      cur = 0;
    }
  }
  return best;
}

uint64_t habitShiftDays(uint64_t h, int days) {
  if (days <= 0) return h;
  if (days >= 64) return 0;
  return h << days;
}

uint8_t mulawEncode(int16_t pcm) {
  const int kBias = 0x84, kClip = 32635;
  int s = pcm;
  int sign = (s >> 8) & 0x80;
  if (sign) s = -s;
  if (s > kClip) s = kClip;
  s += kBias;
  int exponent = 7;
  for (int mask = 0x4000; (s & mask) == 0 && exponent > 0; mask >>= 1) --exponent;
  int mantissa = (s >> (exponent + 3)) & 0x0F;
  return (uint8_t)(~(sign | (exponent << 4) | mantissa));
}

int16_t mulawDecode(uint8_t u) {
  u = (uint8_t)~u;
  int sign = u & 0x80;
  int exponent = (u >> 4) & 0x07;
  int mantissa = u & 0x0F;
  int s = ((mantissa << 3) + 0x84) << exponent;
  s -= 0x84;
  return (int16_t)(sign ? -s : s);
}

WeatherGroup weatherGroup(int c) {
  if (c == 0) return WeatherGroup::Clear;
  if (c == 1 || c == 2) return WeatherGroup::PartlyCloudy;
  if (c == 3) return WeatherGroup::Cloudy;
  if (c == 45 || c == 48) return WeatherGroup::Fog;
  if (c >= 51 && c <= 57) return WeatherGroup::Drizzle;
  if ((c >= 61 && c <= 67)) return WeatherGroup::Rain;
  if ((c >= 71 && c <= 77) || c == 85 || c == 86) return WeatherGroup::Snow;
  if (c >= 80 && c <= 82) return WeatherGroup::Showers;
  if (c >= 95) return WeatherGroup::Thunder;
  return WeatherGroup::Cloudy;
}

const char *weatherGroupName(WeatherGroup g) {
  static const char *const kNames[] = {"Clear", "Partly cloudy", "Cloudy", "Fog", "Drizzle", "Rain", "Snow", "Showers", "Thunderstorm"};
  return kNames[(int)g];
}

uint32_t fnv1a32(const char *s) {
  uint32_t h = 2166136261u;
  for (; *s; ++s) {
    h ^= (uint8_t)*s;
    h *= 16777619u;
  }
  return h;
}

void fnvHex8(const char *s, char out[9]) { snprintf(out, 9, "%08x", (unsigned)fnv1a32(s)); }

namespace {
char foldLatin1(uint32_t cp) {
  // U+00C0..U+00FF
  static const char kMap[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
  if (cp >= 0xC0 && cp <= 0xFF) return kMap[cp - 0xC0];
  return 0;
}
char foldExtA(uint32_t cp) {
  // Latin Extended-A U+0100..U+017F: pairs upper/lower; fold to the base letter
  static const char kBase[] = "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiJjJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
  if (cp >= 0x100 && cp < 0x100 + sizeof(kBase) - 1) return kBase[cp - 0x100];
  return 0;
}
} // namespace

size_t sanitizeText(const char *in, char *out, size_t cap) {
  size_t n = 0;
  if (!cap) return 0;
  const unsigned char *p = reinterpret_cast<const unsigned char *>(in);
  auto put = [&](const char *s) {
    while (*s && n + 1 < cap) out[n++] = *s++;
  };
  while (*p && n + 1 < cap) {
    uint32_t cp;
    int len;
    if (*p < 0x80) {
      cp = *p;
      len = 1;
    } else if ((*p & 0xE0) == 0xC0 && p[1]) {
      cp = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
      len = 2;
    } else if ((*p & 0xF0) == 0xE0 && p[1] && p[2]) {
      cp = ((uint32_t)(p[0] & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
      len = 3;
    } else if ((*p & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
      cp = ((uint32_t)(p[0] & 0x07) << 18) | ((uint32_t)(p[1] & 0x3F) << 12) | ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
      len = 4;
    } else {
      cp = '?';
      len = 1;
    }
    p += len;
    if (cp == '\t') cp = ' ';
    if (cp == '\n' || (cp >= 0x20 && cp < 0x7F)) {
      out[n++] = (char)cp;
      continue;
    }
    if (cp == '\r' || cp < 0x20 || cp == 0x7F) continue;
    switch (cp) {
    case 0xB0: put("\xC2\xB0"); continue;     // degree sign (in Montserrat)
    case 0x2022: put("\xE2\x80\xA2"); continue; // bullet (in Montserrat)
    case 0x20AC: put("\xE2\x82\xAC"); continue; // euro sign (in LatinExtFonts)
    // Albanian (Ç, Ë, ç, ë) and common European Latin-1 letters (in LatinExtFonts)
    case 0xC0: case 0xC1: case 0xC2: case 0xC4: case 0xC7: case 0xC8: case 0xC9: case 0xCA: case 0xCB:
    case 0xCC: case 0xCD: case 0xCE: case 0xCF: case 0xD1: case 0xD2: case 0xD3: case 0xD4: case 0xD6:
    case 0xD9: case 0xDA: case 0xDB: case 0xDC:
    case 0xE0: case 0xE1: case 0xE2: case 0xE4: case 0xE7: case 0xE8: case 0xE9: case 0xEA: case 0xEB:
    case 0xEC: case 0xED: case 0xEE: case 0xEF: case 0xF1: case 0xF2: case 0xF3: case 0xF4: case 0xF6:
    case 0xF9: case 0xFA: case 0xFB: case 0xFC: {
      char u8[3] = {(char)(0xC0 | (cp >> 6)), (char)(0x80 | (cp & 0x3F)), 0};
      put(u8);
      continue;
    }
    case 0xA0: put(" "); continue;
    case 0x2018: case 0x2019: case 0x201A: case 0x2032: put("'"); continue;
    case 0x201C: case 0x201D: case 0x201E: case 0x2033: case 0xAB: case 0xBB: put("\""); continue;
    case 0x2013: case 0x2014: case 0x2212: case 0x2010: case 0x2011: put("-"); continue;
    case 0x2026: put("..."); continue;
    case 0xD7: put("x"); continue;
    case 0xF7: put("/"); continue;
    case 0x2190: put("<-"); continue;
    case 0x2192: put("->"); continue;
    case 0xA9: put("(c)"); continue;
    case 0xAE: put("(R)"); continue;
    case 0x2122: put("(TM)"); continue;
    case 0xA3: put("GBP"); continue;
    case 0xDF: put("ss"); continue;
    case 0x200B: case 0x200C: case 0x200D: case 0xFEFF: continue;
    case 0xB7: case 0x2027: case 0x2219: case 0x2023: case 0x2043: case 0x25CF: case 0x25E6:
      put("\xE2\x80\xA2"); continue; // middle dots and round bullets -> bullet
    case 0x2713: case 0x2714: case 0x2705: put("\xEF\x80\x8C"); continue; // check marks -> LV_SYMBOL_OK
    case 0x2717: case 0x2718: case 0x274C: put("\xEF\x80\x8D"); continue; // crosses -> LV_SYMBOL_CLOSE
    case 0x2605: put("*"); continue; // black star (ratings)
    default: break;
    }
    // Pure decoration the fonts can't draw is dropped instead of shown as '?':
    // combining accents (the base letter stays), arrows, technical symbols,
    // box drawing, shapes, dingbats, icon-font private use, variation
    // selectors and emoji. Letters of other scripts still become '?'.
    if ((cp >= 0x300 && cp <= 0x36F) || (cp >= 0x2190 && cp <= 0x23FF) || (cp >= 0x2460 && cp <= 0x27BF) ||
        (cp >= 0x2900 && cp <= 0x2BFF) || (cp >= 0xE000 && cp <= 0xF8FF) || (cp >= 0xFE00 && cp <= 0xFE0F) ||
        (cp >= 0x1F000 && cp <= 0x1FAFF))
      continue;
    char f = foldLatin1(cp);
    if (!f) f = foldExtA(cp);
    out[n++] = f ? f : '?';
  }
  out[n] = 0;
  return n;
}

size_t nextPageBreak(const char *buf, size_t len, int cols, int rows) {
  if (cols < 4) cols = 4;
  if (rows < 1) rows = 1;
  size_t pos = 0;
  for (int line = 0; line < rows && pos < len; ++line) {
    // one visual line starting at pos
    size_t lineEnd = pos;
    size_t lastSpace = (size_t)-1;
    int col = 0;
    while (lineEnd < len) {
      char c = buf[lineEnd];
      if (c == '\n') {
        ++lineEnd;
        goto next_line;
      }
      // UTF-8 continuation bytes don't take a column
      if (((unsigned char)c & 0xC0) != 0x80) {
        if (col >= cols) break;
        ++col;
      }
      if (c == ' ') lastSpace = lineEnd;
      ++lineEnd;
    }
    if (lineEnd < len && lastSpace != (size_t)-1 && lastSpace > pos) lineEnd = lastSpace + 1;
  next_line:
    pos = lineEnd;
  }
  return pos;
}

} // namespace oslogic
