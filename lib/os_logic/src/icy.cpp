#include "os_logic/icy.h"

#include <string.h>

namespace oslogic {

void IcyReader::begin(uint32_t metaInt) {
  metaInt_ = metaInt;
  left_ = metaInt;
  metaLeft_ = 0;
  metaFill_ = 0;
  inMeta_ = false;
  fresh_ = false;
  title_[0] = 0;
}

size_t IcyReader::feed(const uint8_t *in, size_t len, uint8_t *audioOut) {
  if (!metaInt_) {
    memcpy(audioOut, in, len);
    return len;
  }
  size_t out = 0;
  size_t i = 0;
  while (i < len) {
    if (inMeta_) {
      size_t take = len - i;
      if (take > metaLeft_) take = metaLeft_;
      size_t room = sizeof(meta_) - 1 - metaFill_;
      size_t keep = take < room ? take : room;
      memcpy(meta_ + metaFill_, in + i, keep);
      metaFill_ = (uint16_t)(metaFill_ + keep);
      metaLeft_ = (uint16_t)(metaLeft_ - take);
      i += take;
      if (!metaLeft_) {
        inMeta_ = false;
        left_ = metaInt_;
        char t[sizeof(title_)];
        if (parseStreamTitle(meta_, metaFill_, t, sizeof(t)) && strcmp(t, title_) != 0) {
          strcpy(title_, t);
          fresh_ = true;
        }
      }
    } else if (left_ == 0) {
      uint16_t blk = (uint16_t)(in[i++] * 16u);
      left_ = metaInt_;
      if (blk) {
        inMeta_ = true;
        metaLeft_ = blk;
        metaFill_ = 0;
        left_ = 0;
      }
    } else {
      size_t take = len - i;
      if (take > left_) take = left_;
      memcpy(audioOut + out, in + i, take);
      out += take;
      i += take;
      left_ -= (uint32_t)take;
    }
  }
  return out;
}

bool IcyReader::takeTitle(char *out, size_t cap) {
  if (!fresh_ || !cap) return false;
  fresh_ = false;
  strncpy(out, title_, cap - 1);
  out[cap - 1] = 0;
  return true;
}

bool parseStreamTitle(const char *meta, size_t len, char *out, size_t cap) {
  const char *key = "StreamTitle='";
  size_t kl = strlen(key);
  if (!meta || !out || !cap) return false;
  for (size_t i = 0; i + kl <= len; ++i) {
    if (memcmp(meta + i, key, kl) != 0) continue;
    size_t s = i + kl, e = s;
    while (e < len && meta[e] && !(meta[e] == '\'' && (e + 1 >= len || meta[e + 1] == ';' || meta[e + 1] == 0))) ++e;
    size_t n = e - s;
    if (n > cap - 1) n = cap - 1;
    memcpy(out, meta + s, n);
    out[n] = 0;
    return true;
  }
  return false;
}

} // namespace oslogic
