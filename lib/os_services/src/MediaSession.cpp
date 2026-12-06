#include "MediaSession.h"

#include <esp_heap_caps.h>
#include <string.h>

namespace MediaSession {
namespace {

Info s_info = {};
Handler s_handler = nullptr;
uint16_t *s_cover = nullptr; // PSRAM, kCover x kCover
bool s_hasCover = false;
uint32_t s_gen = 1;

bool sameButPosition(const Info &a, const Info &b) {
  return a.source == b.source && a.playing == b.playing && a.durMs == b.durMs && !strcmp(a.title, b.title) &&
         !strcmp(a.sub, b.sub);
}

} // namespace

void setHandler(Handler h) { s_handler = h; }

void publish(const Info &i) {
  Info n = i;
  n.title[sizeof(n.title) - 1] = 0;
  n.sub[sizeof(n.sub) - 1] = 0;
  bool changed = !sameButPosition(s_info, n);
  s_info = n;
  if (changed) ++s_gen;
}

void setCover(const uint16_t *rgb565) {
  if (!rgb565) {
    if (s_hasCover) ++s_gen;
    s_hasCover = false;
    return;
  }
  if (!s_cover) {
    s_cover = static_cast<uint16_t *>(heap_caps_malloc(kCover * kCover * sizeof(uint16_t), MALLOC_CAP_SPIRAM));
    if (!s_cover) return;
  }
  memcpy(s_cover, rgb565, kCover * kCover * sizeof(uint16_t));
  s_hasCover = true;
  ++s_gen;
}

Info info() { return s_info; }
const uint16_t *cover() { return s_hasCover ? s_cover : nullptr; }
uint32_t generation() { return s_gen; }

void command(Cmd c, uint32_t arg) {
  if (s_handler) s_handler(c, arg);
}

} // namespace MediaSession
