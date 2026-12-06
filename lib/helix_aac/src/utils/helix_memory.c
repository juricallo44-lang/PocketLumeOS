// PocketlumeOS: the decoder's state (tens of KB) goes to PSRAM when there is
// any, internal RAM otherwise (this file is ours, MIT).
#include "helix_memory.h"

#include <esp_heap_caps.h>
#include <string.h>

void *helix_malloc(int size) {
  if (size <= 0) return 0;
  void *p = heap_caps_malloc((size_t)size, MALLOC_CAP_SPIRAM);
  if (!p) p = heap_caps_malloc((size_t)size, MALLOC_CAP_8BIT);
  if (p) memset(p, 0, (size_t)size);
  return p;
}

void helix_free(void *ptr) { heap_caps_free(ptr); }
