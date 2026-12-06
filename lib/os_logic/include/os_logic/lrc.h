// LRC lyrics: "[mm:ss.xx]text" lines (several stamps per line allowed),
// "[offset:+/-ms]", metadata tags ([ar:], [ti:], ...) skipped. Lines point
// into the caller's text buffer. Pure C++17, no allocations.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace oslogic {

struct LrcLine {
  uint32_t ms;  // when the line starts (offset applied)
  uint32_t off; // text = buffer + off
  uint16_t len; // bytes, not NUL-terminated (no trailing CR)
};

// Timed lines sorted by time (stable); returns the count, 0 = no timed lines.
int parseLrc(const char *text, size_t len, LrcLine *out, int max);
// Index of the last line starting at or before ms, -1 before the first.
int lrcIndexAt(const LrcLine *lines, int n, uint32_t ms);

} // namespace oslogic
