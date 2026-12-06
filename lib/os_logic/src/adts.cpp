#include "os_logic/adts.h"

namespace oslogic {

bool parseAdtsHeader(const uint8_t *h, size_t len, AdtsHeader &out) {
  static const uint32_t kRates[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000,
                                      22050, 16000, 12000, 11025, 8000, 7350};
  if (!h || len < 7) return false;
  if (h[0] != 0xFF || (h[1] & 0xF6) != 0xF0) return false; // sync, layer 0
  uint8_t sf = (h[2] >> 2) & 0x0F;
  if (sf >= 13) return false;
  uint8_t ch = (uint8_t)(((h[2] & 1) << 2) | (h[3] >> 6));
  uint16_t fl = (uint16_t)(((h[3] & 3) << 11) | (h[4] << 3) | (h[5] >> 5));
  uint8_t hdr = (h[1] & 1) ? 7 : 9;
  if (fl < hdr) return false;
  out.rate = kRates[sf];
  out.channels = ch;
  out.frameLen = fl;
  out.profile = (uint8_t)((h[2] >> 6) + 1);
  return true;
}

bool probeAdts(ReadAtFn rd, void *ctx, uint32_t fileSize, uint32_t &durationMs, uint32_t &bitrate, AdtsHeader &first) {
  if (!rd || fileSize < 7) return false;
  uint8_t h[7];
  uint32_t off = 0;
  // Skip an ID3v2 tag in front of the frames.
  uint8_t id3[10];
  if (rd(ctx, 0, id3, 10) == 10 && id3[0] == 'I' && id3[1] == 'D' && id3[2] == '3') {
    off = 10u + (((uint32_t)id3[6] & 0x7F) << 21 | ((uint32_t)id3[7] & 0x7F) << 14 |
                 ((uint32_t)id3[8] & 0x7F) << 7 | ((uint32_t)id3[9] & 0x7F));
  }
  uint32_t start = off;
  uint32_t frames = 0, bytes = 0;
  while (frames < 64 && off + 7 <= fileSize) {
    AdtsHeader a;
    if (rd(ctx, off, h, 7) != 7 || !parseAdtsHeader(h, 7, a)) break;
    if (frames == 0) first = a;
    else if (a.rate != first.rate) break;
    ++frames;
    bytes += a.frameLen;
    off += a.frameLen;
  }
  if (!frames || !first.rate) return false;
  uint32_t avg = bytes / frames;
  uint64_t total = (uint64_t)(fileSize - start) / avg;
  durationMs = (uint32_t)(total * 1024u * 1000u / first.rate);
  bitrate = (uint32_t)((uint64_t)avg * 8u * first.rate / 1024u);
  return true;
}

} // namespace oslogic
