#include "os_logic/lrc.h"

#include <ctype.h>
#include <string.h>

namespace oslogic {

namespace {
// Parses "[mm:ss]", "[mm:ss.f]", "[mm:ss.ff]", "[mm:ss.fff]" at p (p[0] == '[').
// Returns the bytes consumed, 0 when it is not a time stamp.
size_t parseStamp(const char *p, size_t n, uint32_t &ms) {
  size_t i = 1;
  uint32_t mm = 0, ss = 0, frac = 0;
  int digits = 0;
  while (i < n && isdigit((unsigned char)p[i]) && digits < 4) mm = mm * 10 + (uint32_t)(p[i++] - '0'), ++digits;
  if (!digits || i >= n || p[i] != ':') return 0;
  ++i;
  digits = 0;
  while (i < n && isdigit((unsigned char)p[i]) && digits < 2) ss = ss * 10 + (uint32_t)(p[i++] - '0'), ++digits;
  if (!digits) return 0;
  if (i < n && (p[i] == '.' || p[i] == ':')) {
    ++i;
    int fd = 0;
    while (i < n && isdigit((unsigned char)p[i]) && fd < 3) frac = frac * 10 + (uint32_t)(p[i++] - '0'), ++fd;
    if (!fd) return 0;
    while (fd < 3) frac *= 10, ++fd;
  }
  if (i >= n || p[i] != ']') return 0;
  ms = (mm * 60 + ss) * 1000 + frac;
  return i + 1;
}

bool parseOffset(const char *p, size_t n, int32_t &offset) {
  const char *k = "[offset:";
  size_t kl = strlen(k);
  if (n < kl || strncmp(p, k, kl) != 0) return false;
  size_t i = kl;
  int sign = 1;
  if (i < n && (p[i] == '+' || p[i] == '-')) sign = p[i++] == '-' ? -1 : 1;
  int32_t v = 0;
  while (i < n && isdigit((unsigned char)p[i])) v = v * 10 + (p[i++] - '0');
  offset = sign * v;
  return true;
}
} // namespace

int parseLrc(const char *text, size_t len, LrcLine *out, int max) {
  if (!text || !out || max <= 0) return 0;
  int32_t offset = 0;
  // Offset first (it may come after some lines)
  for (size_t i = 0; i < len;) {
    size_t e = i;
    while (e < len && text[e] != '\n') ++e;
    int32_t o;
    if (parseOffset(text + i, e - i, o)) offset = o;
    i = e + 1;
  }
  int count = 0;
  for (size_t i = 0; i < len;) {
    size_t e = i;
    while (e < len && text[e] != '\n') ++e;
    size_t p = i;
    uint32_t stamps[16];
    int ns = 0;
    while (p < e && text[p] == '[') {
      uint32_t ms;
      size_t used = parseStamp(text + p, e - p, ms);
      if (!used) break;
      if (ns < 16) stamps[ns++] = ms;
      p += used;
    }
    if (ns) {
      size_t tl = e - p;
      if (tl && text[p + tl - 1] == '\r') --tl;
      if (tl > 0xFFFF) tl = 0xFFFF;
      for (int s = 0; s < ns && count < max; ++s) {
        int64_t t = (int64_t)stamps[s] - offset;
        if (t < 0) t = 0;
        LrcLine l = {(uint32_t)t, (uint32_t)p, (uint16_t)tl};
        // insertion sort, stable for equal times
        int k = count++;
        while (k > 0 && out[k - 1].ms > l.ms) {
          out[k] = out[k - 1];
          --k;
        }
        out[k] = l;
      }
    }
    i = e + 1;
  }
  return count;
}

int lrcIndexAt(const LrcLine *lines, int n, uint32_t ms) {
  int lo = 0, hi = n - 1, best = -1;
  while (lo <= hi) {
    int mid = (lo + hi) / 2;
    if (lines[mid].ms <= ms) {
      best = mid;
      lo = mid + 1;
    } else {
      hi = mid - 1;
    }
  }
  return best;
}

} // namespace oslogic
