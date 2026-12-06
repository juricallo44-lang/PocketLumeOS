#include "os_logic/stations.h"

#include <ctype.h>
#include <string.h>

namespace oslogic {

namespace {

void copyStr(char *dst, size_t cap, const char *src) {
  size_t n = strlen(src);
  if (n > cap - 1) n = cap - 1;
  memcpy(dst, src, n);
  dst[n] = 0;
}

bool sameUrl(const char *a, const char *b) {
  for (; *a && *b; ++a, ++b)
    if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
  return *a == *b;
}

} // namespace

bool validStreamUrl(const char *url) {
  if (!url) return false;
  size_t n = strlen(url);
  if (n >= sizeof(Station{}.url)) return false;
  size_t p;
  if (!strncmp(url, "http://", 7)) p = 7;
  else if (!strncmp(url, "https://", 8)) p = 8;
  else return false;
  if (p >= n || url[p] == '/' || url[p] == ':' || url[p] == '?') return false;
  for (size_t i = 0; i < n; ++i)
    if ((unsigned char)url[i] <= ' ') return false;
  return true;
}

int StationList::find(const char *url, int skip) const {
  for (int i = 0; i < n_; ++i)
    if (i != skip && sameUrl(st_[i].url, url)) return i;
  return -1;
}

int StationList::favCount() const {
  int f = 0;
  while (f < n_ && st_[f].fav) ++f;
  return f;
}

int StationList::add(const char *name, const char *url, bool builtIn) {
  if (n_ >= kMaxStations || !name || !*name || !validStreamUrl(url) || find(url, -1) >= 0) return -1;
  Station &s = st_[n_];
  copyStr(s.name, sizeof(s.name), name);
  copyStr(s.url, sizeof(s.url), url);
  s.fav = false;
  s.builtIn = builtIn;
  return n_++;
}

bool StationList::edit(int i, const char *name, const char *url) {
  if (i < 0 || i >= n_ || st_[i].builtIn || !name || !*name || !validStreamUrl(url) || find(url, i) >= 0) return false;
  copyStr(st_[i].name, sizeof(st_[i].name), name);
  copyStr(st_[i].url, sizeof(st_[i].url), url);
  return true;
}

bool StationList::remove(int i) {
  if (i < 0 || i >= n_ || st_[i].builtIn) return false;
  memmove(&st_[i], &st_[i + 1], sizeof(Station) * (size_t)(n_ - i - 1));
  --n_;
  return true;
}

bool StationList::setFav(int i, bool on) {
  if (i < 0 || i >= n_) return false;
  if (st_[i].fav == on) return true;
  Station s = st_[i];
  s.fav = on;
  memmove(&st_[i], &st_[i + 1], sizeof(Station) * (size_t)(n_ - i - 1));
  --n_;
  // Favourites go to the end of the favourite group; others back to the top of the rest.
  int at = favCount();
  memmove(&st_[at + 1], &st_[at], sizeof(Station) * (size_t)(n_ - at));
  st_[at] = s;
  ++n_;
  return true;
}

bool StationList::move(int from, int to) {
  if (from < 0 || from >= n_ || to < 0 || to >= n_) return false;
  if (st_[from].fav != st_[to].fav) return false;
  if (from == to) return true;
  Station s = st_[from];
  if (from < to) memmove(&st_[from], &st_[from + 1], sizeof(Station) * (size_t)(to - from));
  else memmove(&st_[to + 1], &st_[to], sizeof(Station) * (size_t)(from - to));
  st_[to] = s;
  return true;
}

RadioLines radioLines(RadioPhase p, const char *streamTitle, const char *station, const char *error) {
  if (p == RadioPhase::Playing && streamTitle && streamTitle[0]) return {streamTitle, station};
  const char *sub = p == RadioPhase::Connecting     ? "Connecting..."
                    : p == RadioPhase::Buffering    ? "Buffering..."
                    : p == RadioPhase::Reconnecting ? "Reconnecting..."
                    : p == RadioPhase::Error        ? (error ? error : "")
                    : p == RadioPhase::Playing      ? "Live radio"
                                                    : "Stopped";
  return {station, sub};
}

HttpVerdict httpVerdict(int status) {
  if (status == 200) return HttpVerdict::Stream;
  if (status <= 0 || status == 408 || status == 429 || status >= 500) return HttpVerdict::Retry;
  return HttpVerdict::Fail;
}

} // namespace oslogic
