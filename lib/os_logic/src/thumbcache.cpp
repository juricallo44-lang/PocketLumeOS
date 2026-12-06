#include "os_logic/thumbcache.h"

namespace oslogic {

int pickThumbSlot(const ThumbSlot *slots, int n, uint8_t size, int cap) {
  int have = 0, freeSlot = -1, lru = -1;
  for (int i = 0; i < n; ++i) {
    const ThumbSlot &e = slots[i];
    if (!e.live) {
      if (freeSlot < 0) freeSlot = i;
      continue;
    }
    if (e.size != size) continue;
    ++have;
    if (e.refs <= 0 && (lru < 0 || (int32_t)(e.used - slots[lru].used) < 0)) lru = i;
  }
  if (have >= cap) return lru; // -1 when every thumbnail of this size is on screen: never past the cap
  return freeSlot;
}

bool nearView(int32_t y1, int32_t y2, int32_t vy1, int32_t vy2) {
  int32_t h = vy2 - vy1 + 1;
  return y2 >= vy1 - h && y1 <= vy2 + h;
}

} // namespace oslogic
