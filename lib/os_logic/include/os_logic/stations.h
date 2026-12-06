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
