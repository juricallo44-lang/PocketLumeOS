// Music cover cache rules: where a newly decoded thumbnail goes, and which
// list rows keep their covers. Pure C++17.
#pragma once
#include <stdint.h>

namespace oslogic {

struct ThumbSlot {
  bool live;
  uint8_t size; // edge in pixels (one cap per size)
  int16_t refs; // cover widgets showing it (pinned while > 0)
  uint32_t used; // last use, a wrapping clock
};

// Index for a new thumbnail of `size`: a free slot while fewer than `cap` of
// that size are live, else the least recently used unpinned one of that size
// (the caller frees it first). -1 when there is no room.
int pickThumbSlot(const ThumbSlot *slots, int n, uint8_t size, int cap);

// A row at y1..y2 keeps its cover while it is within one view height of the
// view vy1..vy2 (so a short scroll back finds it still there).
bool nearView(int32_t y1, int32_t y2, int32_t vy1, int32_t vy2);

} // namespace oslogic
