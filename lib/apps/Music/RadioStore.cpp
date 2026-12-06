#include "RadioStore.h"

#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <new>
#include <string.h>

#include "MusicPlayer.h"
#include "Storage.h"

namespace RadioStore {
namespace {

constexpr const char *kPath = FS_ROOT "/radio.json";

struct BuiltIn {
  const char *name, *url;
};
// Public streams checked to answer with audio/mpeg or audio/aac (2026-12-06).
const BuiltIn kBuiltIns[] = {
    {"SomaFM Groove Salad", "http://ice1.somafm.com/groovesalad-128-mp3"},
    {"SomaFM Groove Salad (AAC)", "http://ice1.somafm.com/groovesalad-128-aac"},
    {"SomaFM Drone Zone", "http://ice1.somafm.com/dronezone-128-mp3"},
    {"SomaFM Secret Agent", "http://ice1.somafm.com/secretagent-128-mp3"},
    {"SomaFM Indie Pop Rocks", "http://ice1.somafm.com/indiepop-128-mp3"},
    {"SomaFM DEF CON Radio", "http://ice1.somafm.com/defcon-128-mp3"},
    {"Radio Paradise", "http://stream.radioparadise.com/mp3-128"},
    {"Radio Paradise (AAC)", "http://stream.radioparadise.com/aac-128"},
    {"BBC World Service", "http://stream.live.vc.bbcmedia.co.uk/bbc_world_service"},
    {"KEXP Seattle", "https://kexp-mp3-128.streamguys1.com/kexp128.mp3"},
    {"FIP", "http://icecast.radiofrance.fr/fip-midfi.mp3"},
};

oslogic::StationList *s_list = nullptr;
char s_last[sizeof(oslogic::Station{}.url)] = "";

int indexOf(const char *url) {
  for (int i = 0; url && url[0] && i < s_list->count(); ++i)
    if (!strcmp(s_list->at(i).url, url)) return i;
  return -1;
}

// Runs a change and points MusicPlayer at the playing station's new index.
template <typename F> bool change(F fn) {
  char playing[sizeof(oslogic::Station{}.url)] = "";
  const oslogic::Station *cur = MusicPlayer::currentStation();
  if (cur) strlcpy(playing, cur->url, sizeof(playing));
  bool ok = fn();
  if (ok) {
    if (playing[0]) MusicPlayer::stationMoved(indexOf(playing));
    save();
  }
  return ok;
}

} // namespace

void begin() {
  if (s_list) return;
  void *mem = heap_caps_malloc(sizeof(oslogic::StationList), MALLOC_CAP_SPIRAM);
  if (!mem) return;
  s_list = new (mem) oslogic::StationList();
  for (const BuiltIn &b : kBuiltIns) s_list->add(b.name, b.url, true);
  JsonDocument doc(Json::psram());
  if (Storage::loadJson(kPath, doc)) {
    for (JsonObject o : doc["own"].as<JsonArray>()) s_list->add(o["name"] | "", o["url"] | "", false);
    for (JsonVariant v : doc["fav"].as<JsonArray>()) {
      int i = indexOf(v | "");
      if (i >= 0) s_list->setFav(i, true);
    }
    strlcpy(s_last, doc["last"] | "", sizeof(s_last));
  }
  MusicPlayer::setStations(s_list);
}

const oslogic::StationList *list() { return s_list; }

bool save() {
  if (!s_list) return false;
  JsonDocument doc(Json::psram());
  JsonArray own = doc["own"].to<JsonArray>();
  JsonArray fav = doc["fav"].to<JsonArray>();
  for (int i = 0; i < s_list->count(); ++i) {
    const oslogic::Station &s = s_list->at(i);
    if (!s.builtIn) {
      JsonObject o = own.add<JsonObject>();
      o["name"] = s.name;
      o["url"] = s.url;
    }
    if (s.fav) fav.add(s.url);
  }
  doc["last"] = s_last;
  return Storage::saveJson(kPath, doc);
}

int lastStation() { return s_list ? indexOf(s_last) : -1; }

void setLastStation(int i) {
  if (!s_list || i < 0 || i >= s_list->count() || !strcmp(s_last, s_list->at(i).url)) return;
  strlcpy(s_last, s_list->at(i).url, sizeof(s_last));
  save();
}

int add(const char *name, const char *url) {
  if (!s_list) return -1;
  int i = -1;
  change([&] {
    i = s_list->add(name, url, false);
    return i >= 0;
  });
  return i;
}

bool edit(int i, const char *name, const char *url) {
  return s_list && change([&] { return s_list->edit(i, name, url); });
}

bool remove(int i) {
  return s_list && change([&] { return s_list->remove(i); });
}

bool setFav(int i, bool on) {
  return s_list && change([&] { return s_list->setFav(i, on); });
}

bool move(int from, int to) {
  return s_list && change([&] { return s_list->move(from, to); });
}

} // namespace RadioStore
