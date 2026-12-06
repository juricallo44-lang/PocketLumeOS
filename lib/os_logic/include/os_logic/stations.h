// Internet radio station list: built-in and user stations, favourites first.
// Pure C++17, fixed storage.
#pragma once
#include <stdint.h>

namespace oslogic {

constexpr int kMaxStations = 64;

struct Station {
  char name[48];
  char url[200];
  bool fav;
  bool builtIn;
};

bool validStreamUrl(const char *url); // http:// or https://, host present, < 200 chars, no spaces

// What a player shows for a station. The stream's song title only while it
// plays; otherwise the station name over what is happening ("Reconnecting...").
enum class RadioPhase : uint8_t { Idle, Connecting, Buffering, Playing, Reconnecting, Error };
struct RadioLines {
  const char *title;
  const char *sub;
};
RadioLines radioLines(RadioPhase p, const char *streamTitle, const char *station, const char *error);

// A station's HTTP answer: play it, try again later (no answer, busy, server
// trouble) or give up with a message.
enum class HttpVerdict : uint8_t { Stream, Retry, Fail };
HttpVerdict httpVerdict(int status);

class StationList {
public:
  int count() const { return n_; }
  const Station &at(int i) const { return st_[i]; } // favourites first, then insertion order
  int add(const char *name, const char *url, bool builtIn); // index, -1 when invalid, duplicate URL or full
  bool edit(int i, const char *name, const char *url);     // built-in stations cannot be edited
  bool remove(int i);                                      // built-in stations cannot be removed
  bool setFav(int i, bool on);
  bool move(int from, int to); // within the same group (fav / non-fav)
  void clear() { n_ = 0; }

private:
  int find(const char *url, int skip) const;
  int favCount() const;
  Station st_[kMaxStations] = {};
  int n_ = 0;
};

} // namespace oslogic
