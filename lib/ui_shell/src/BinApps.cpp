#include "BinApps.h"

#include <ArduinoJson.h>
#include <ctype.h>
#include <esp_heap_caps.h>
#include <string.h>

#include "Settings.h"
#include "Storage.h"

namespace BinApps {
namespace {

constexpr const char *kFile = FS_ROOT "/bin_apps.json";
Entry *s_entries = nullptr;
int s_count = 0;
bool s_loaded = false;

bool ensureStorage() {
  if (!s_entries) {
    s_entries = static_cast<Entry *>(heap_caps_calloc(kMax, sizeof(Entry), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  }
  return s_entries != nullptr;
}

void save() {
  if (!s_entries) return;
  JsonDocument doc(Json::psram());
  JsonArray arr = doc["apps"].to<JsonArray>();
  for (int i = 0; i < s_count; ++i) {
    JsonObject o = arr.add<JsonObject>();
    o["name"] = s_entries[i].name;
    o["path"] = s_entries[i].path;
    o["icon"] = (int)s_entries[i].icon;
    o["accent"] = s_entries[i].accent;
  }
  Storage::saveJson(kFile, doc);
}

} // namespace

void load() {
  s_count = 0;
  s_loaded = true;
  if (!ensureStorage()) return;
  JsonDocument doc(Json::psram());
  if (!Storage::loadJson(kFile, doc)) return;
  JsonArray arr = doc["apps"].as<JsonArray>();
  if (arr.isNull()) return;
  for (JsonObject o : arr) {
    if (s_count >= kMax) break;
    const char *name = o["name"] | "";
    const char *path = o["path"] | "";
    if (!name[0] || !path[0]) continue;
    int ic = o["icon"] | (int)IconId::Binary;
    if (ic < 0 || ic >= (int)IconId::Count) ic = (int)IconId::Binary;
    Entry &e = s_entries[s_count++];
    strlcpy(e.name, name, sizeof(e.name));
    strlcpy(e.path, path, sizeof(e.path));
    e.icon = (IconId)ic;
    e.accent = o["accent"] | true;
  }
}

int count() {
  if (!s_loaded) load();
  return s_count;
}

const Entry *at(int idx) {
  if (!s_loaded) load();
  if (!s_entries || idx < 0 || idx >= s_count) return nullptr;
  return &s_entries[idx];
}

int findByPath(const char *path) {
  if (!s_loaded) load();
  if (!s_entries || !path || !path[0]) return -1;
  for (int i = 0; i < s_count; ++i)
    if (strcmp(s_entries[i].path, path) == 0) return i;
  return -1;
}

bool upsert(const char *name, const char *path, IconId icon, bool accent) {
  if (!s_loaded) load();
  if (!ensureStorage() || !name || !name[0] || !path || !path[0]) return false;
  int idx = findByPath(path);
  if (idx < 0) {
    if (s_count >= kMax) return false;
    idx = s_count++;
  }
  Entry &e = s_entries[idx];
  strlcpy(e.name, name, sizeof(e.name));
  strlcpy(e.path, path, sizeof(e.path));
  e.icon = icon;
  e.accent = accent;
  save();
  return true;
}

bool removeAt(int idx) {
  if (!s_loaded) load();
  if (idx < 0 || idx >= s_count) return false;
  for (int i = idx; i + 1 < s_count; ++i) s_entries[i] = s_entries[i + 1];
  --s_count;
  save();
  return true;
}

bool removeByPath(const char *path) {
  int idx = findByPath(path);
  return idx >= 0 ? removeAt(idx) : false;
}

void suggestName(const char *path, char *out, size_t cap) {
  if (!out || cap == 0) return;
  const char *base = Storage::baseName(path ? path : "");
  char tmp[48];
  strlcpy(tmp, base, sizeof(tmp));
  // Strip .bin extension
  size_t len = strlen(tmp);
  if (len > 4 && strcasecmp(tmp + len - 4, ".bin") == 0) tmp[len - 4] = '\0';
  // Strip common esp32/s3 prefix for cleaner Home Screen labels
  const char *p = tmp;
  if (strncasecmp(p, "esp32s3_", 8) == 0 || strncasecmp(p, "esp32s3-", 8) == 0) p += 8;
  else if (strncasecmp(p, "esp32_", 6) == 0 || strncasecmp(p, "esp32-", 6) == 0) p += 6;
  if (!*p) p = tmp;

  size_t w = 0;
  bool capNext = true;
  for (; *p && w + 1 < cap && w < 18; ++p) {
    char ch = *p;
    if (ch == '_' || ch == '-') {
      if (w > 0 && out[w - 1] != ' ') out[w++] = ' ';
      capNext = true;
    } else {
      out[w++] = capNext ? (char)toupper((unsigned char)ch) : ch;
      capNext = false;
    }
  }
  while (w > 0 && out[w - 1] == ' ') --w;
  out[w] = '\0';
  if (w == 0) strlcpy(out, "SD App", cap);
}

void recordFlashed(const char *path, uint32_t size, const char *partLabel) {
  if (!path || !partLabel) return;
  Settings::setStr("binapp", "lpath", path);
  Settings::setInt("binapp", "lsize", (int32_t)size);
  Settings::setStr("binapp", "lpart", partLabel);
}

bool isAlreadyFlashed(const char *path, uint32_t size, const char *otherPartLabel) {
  if (!path || !otherPartLabel || size == 0) return false;
  char lp[128] = {0}, lpart[24] = {0};
  Settings::getStr("binapp", "lpath", lp, sizeof(lp), "");
  Settings::getStr("binapp", "lpart", lpart, sizeof(lpart), "");
  int32_t lsize = Settings::getInt("binapp", "lsize", 0);
  return strcmp(lp, path) == 0 && strcmp(lpart, otherPartLabel) == 0 && (uint32_t)lsize == size;
}

} // namespace BinApps
