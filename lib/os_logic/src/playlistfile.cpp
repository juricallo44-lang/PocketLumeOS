#include "os_logic/playlistfile.h"

#include <ctype.h>
#include <string.h>

namespace oslogic {

namespace {

bool startsNoCase(const char *s, size_t n, const char *pre) {
  size_t k = strlen(pre);
  if (n < k) return false;
  for (size_t i = 0; i < k; ++i)
    if (tolower((unsigned char)s[i]) != tolower((unsigned char)pre[i])) return false;
  return true;
}

bool isHttp(const char *s, size_t n) { return startsNoCase(s, n, "http://") || startsNoCase(s, n, "https://"); }

} // namespace

bool looksLikePlaylist(const char *url, const char *contentType) {
  if (contentType) {
    const char *types[] = {"audio/x-mpegurl", "audio/mpegurl", "application/vnd.apple.mpegurl", "audio/x-scpls"};
    for (const char *t : types)
      if (startsNoCase(contentType, strlen(contentType), t)) return true;
  }
  if (!url) return false;
  size_t n = strcspn(url, "?#");
  const char *exts[] = {".m3u", ".m3u8", ".pls"};
  for (const char *e : exts) {
    size_t k = strlen(e);
    if (n >= k && startsNoCase(url + n - k, k, e)) return true;
  }
  return false;
}

bool firstStreamUrl(const char *text, size_t len, char *out, size_t cap) {
  if (!text || !out || !cap) return false;
  size_t i = 0;
  while (i < len) {
    size_t e = i;
    while (e < len && text[e] != '\n' && text[e] != '\r') ++e;
    const char *s = text + i;
    size_t n = e - i;
    while (n && isspace((unsigned char)*s)) { ++s; --n; }
    while (n && isspace((unsigned char)s[n - 1])) --n;
    if (startsNoCase(s, n, "file")) {
      size_t k = 4;
      while (k < n && isdigit((unsigned char)s[k])) ++k;
      if (k > 4 && k < n && s[k] == '=') { s += k + 1; n -= k + 1; }
    }
    if (isHttp(s, n)) {
      if (n > cap - 1) return false;
      memcpy(out, s, n);
      out[n] = 0;
      return true;
    }
    i = e + 1;
  }
  return false;
}

} // namespace oslogic
