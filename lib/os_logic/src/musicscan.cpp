#include "os_logic/musicscan.h"

#include <ctype.h>
#include <string.h>

namespace oslogic {
namespace {

bool eqNoCase(const char *a, const char *b) {
  for (; *a && *b; ++a, ++b)
    if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
  return *a == *b;
}

} // namespace

MusicExt musicExt(const char *name) {
  if (!name || name[0] == '.') return MusicExt::None; // "._x.mp3" and hidden files
  const char *dot = strrchr(name, '.');
  if (!dot || dot == name) return MusicExt::None;
  ++dot;
  if (eqNoCase(dot, "mp3")) return MusicExt::Mp3;
  if (eqNoCase(dot, "wav")) return MusicExt::Wav;
  if (eqNoCase(dot, "aac")) return MusicExt::Aac;
  if (eqNoCase(dot, "m4a")) return MusicExt::M4a;
  return MusicExt::None;
}

bool skipScanDir(const char *name) {
  if (!name || !*name || name[0] == '.') return true;
  static const char *const kSkip[] = {"System Volume Information", "$RECYCLE.BIN", "LOST.DIR"};
  for (const char *s : kSkip)
    if (eqNoCase(name, s)) return true;
  return false;
}

int folderArtRank(const char *name) {
  if (!name) return 0;
  const char *dot = strrchr(name, '.');
  if (!dot) return 0;
  const char *ext = dot + 1;
  if (!eqNoCase(ext, "jpg") && !eqNoCase(ext, "jpeg") && !eqNoCase(ext, "png")) return 0;
  static const char *const kNames[] = {"cover", "folder", "front", "album"};
  size_t n = (size_t)(dot - name);
  for (int i = 0; i < 4; ++i) {
    size_t k = strlen(kNames[i]);
    if (n != k) continue;
    bool same = true;
    for (size_t j = 0; j < k && same; ++j) same = tolower((unsigned char)name[j]) == kNames[i][j];
    if (same) return i + 1;
  }
  return 0;
}

bool idsMoved(const int32_t *map, int oldCount, int newCount) {
  if (oldCount != newCount) return true;
  for (int i = 0; i < oldCount; ++i)
    if (map[i] != i) return true;
  return false;
}

int remapIds(int32_t *ids, int n, const int32_t *map, int oldCount) {
  for (int i = 0; i < n; ++i) {
    if (ids[i] < 0) continue;
    int32_t to = map && ids[i] < oldCount ? map[ids[i]] : -1;
    if (to < 0) return i;
    ids[i] = to;
  }
  return n;
}

} // namespace oslogic
