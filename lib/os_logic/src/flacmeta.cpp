#include "os_logic/flacmeta.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

namespace oslogic {
namespace {

uint32_t be32(const uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

uint32_t le32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

bool eqTag(const char *a, size_t aLen, const char *b) {
  size_t i = 0;
  for (; i < aLen && b[i]; ++i) {
    if (toupper((unsigned char)a[i]) != toupper((unsigned char)b[i])) return false;
  }
  return i == aLen && b[i] == '\0';
}

void copyTrim(char *dst, size_t cap, const char *src, size_t len) {
  if (!cap) return;
  while (len && (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n')) {
    ++src;
    --len;
  }
  while (len && (src[len - 1] == ' ' || src[len - 1] == '\t' || src[len - 1] == '\r' || src[len - 1] == '\n')) {
    --len;
  }
  if (len >= cap) len = cap - 1;
  memcpy(dst, src, len);
  dst[len] = '\0';
}

void parseVorbisComment(ReadAtFn rd, void *ctx, uint32_t blockOff, uint32_t blockLen, FlacInfo &out) {
  uint32_t end = blockOff + blockLen;
  uint32_t pos = blockOff;
  uint8_t b4[4];
  if (pos + 4 > end || rd(ctx, pos, b4, 4) != 4) return;
  uint32_t vendorLen = le32(b4);
  pos += 4;
  if (vendorLen > end - pos) return;
  pos += vendorLen;
  if (pos + 4 > end || rd(ctx, pos, b4, 4) != 4) return;
  uint32_t count = le32(b4);
  pos += 4;
  if (count > 256) count = 256;

  char albumArtist[64] = {};
  char buf[256];
  for (uint32_t i = 0; i < count && pos + 4 <= end; ++i) {
    if (rd(ctx, pos, b4, 4) != 4) break;
    uint32_t clen = le32(b4);
    pos += 4;
    if (clen > end - pos) break;
    uint32_t toRead = clen < sizeof(buf) - 1 ? clen : sizeof(buf) - 1;
    if (toRead > 0 && rd(ctx, pos, reinterpret_cast<uint8_t *>(buf), toRead) == toRead) {
      buf[toRead] = '\0';
      const char *eq = static_cast<const char *>(memchr(buf, '=', toRead));
      if (eq && eq > buf) {
        size_t kLen = (size_t)(eq - buf);
        const char *val = eq + 1;
        size_t vLen = toRead - kLen - 1;
        if (eqTag(buf, kLen, "TITLE") && !out.title[0]) {
          copyTrim(out.title, sizeof(out.title), val, vLen);
        } else if (eqTag(buf, kLen, "ARTIST") && !out.artist[0]) {
          copyTrim(out.artist, sizeof(out.artist), val, vLen);
        } else if (eqTag(buf, kLen, "ALBUMARTIST") && !albumArtist[0]) {
          copyTrim(albumArtist, sizeof(albumArtist), val, vLen);
        } else if (eqTag(buf, kLen, "ALBUM") && !out.album[0]) {
          copyTrim(out.album, sizeof(out.album), val, vLen);
        } else if (eqTag(buf, kLen, "TRACKNUMBER") && !out.track) {
          char tmp[16];
          copyTrim(tmp, sizeof(tmp), val, vLen);
          int tr = atoi(tmp);
          if (tr > 0 && tr < 10000) out.track = (uint16_t)tr;
        } else if ((eqTag(buf, kLen, "DATE") || eqTag(buf, kLen, "YEAR")) && !out.year) {
          char tmp[16];
          copyTrim(tmp, sizeof(tmp), val, vLen);
          int yr = atoi(tmp);
          if (yr >= 1000 && yr <= 2999) out.year = (uint16_t)yr;
        }
      }
    }
    pos += clen;
  }
  if (!out.artist[0] && albumArtist[0]) {
    memcpy(out.artist, albumArtist, sizeof(out.artist));
  }
}

void parsePicture(ReadAtFn rd, void *ctx, uint32_t blockOff, uint32_t blockLen, FlacInfo &out, bool &hasFront) {
  uint32_t end = blockOff + blockLen;
  uint32_t pos = blockOff;
  uint8_t b4[4];
  if (pos + 8 > end || rd(ctx, pos, b4, 4) != 4) return;
  uint32_t picType = be32(b4);
  if (hasFront && picType != 3) return; // keep Front Cover if we already found one
  pos += 4;
  if (rd(ctx, pos, b4, 4) != 4) return;
  uint32_t mimeLen = be32(b4);
  pos += 4;
  if (mimeLen > end - pos || mimeLen > 64) return;
  char mime[65] = {};
  if (mimeLen > 0 && rd(ctx, pos, reinterpret_cast<uint8_t *>(mime), mimeLen) != mimeLen) return;
  mime[mimeLen] = '\0';
  pos += mimeLen;

  bool isPng = (strstr(mime, "png") != nullptr || strstr(mime, "PNG") != nullptr);
  bool isJpg = (strstr(mime, "jpeg") != nullptr || strstr(mime, "jpg") != nullptr ||
                strstr(mime, "JPEG") != nullptr || strstr(mime, "JPG") != nullptr);
  if (!isPng && !isJpg) return;

  if (pos + 4 > end || rd(ctx, pos, b4, 4) != 4) return;
  uint32_t descLen = be32(b4);
  pos += 4;
  if (descLen > end - pos) return;
  pos += descLen;

  // width(4) + height(4) + depth(4) + colors(4) + dataLen(4)
  if (pos + 20 > end) return;
  pos += 16;
  if (rd(ctx, pos, b4, 4) != 4) return;
  uint32_t dataLen = be32(b4);
  pos += 4;
  if (dataLen == 0 || dataLen > end - pos) return;

  out.artOffset = pos;
  out.artLen = dataLen;
  out.artPng = isPng;
  if (picType == 3) hasFront = true;
}

} // namespace

bool probeFlac(ReadAtFn rd, void *ctx, uint32_t fileSize, FlacInfo &out) {
  memset(&out, 0, sizeof(out));
  if (!rd || fileSize < 42) return false;

  uint32_t pos = 0;
  uint8_t hdr[10];
  if (rd(ctx, 0, hdr, 10) < 4) return false;

  // Skip optional prepended ID3v2 header
  if (memcmp(hdr, "ID3", 3) == 0 && fileSize > 14) {
    uint32_t sz = ((uint32_t)(hdr[6] & 0x7F) << 21) | ((uint32_t)(hdr[7] & 0x7F) << 14) |
                  ((uint32_t)(hdr[8] & 0x7F) << 7) | (uint32_t)(hdr[9] & 0x7F);
    pos = 10 + sz;
    if (hdr[5] & 0x10) pos += 10; // ID3v2 footer
    if (pos + 42 > fileSize) return false;
    if (rd(ctx, pos, hdr, 4) != 4) return false;
  }

  if (memcmp(hdr, "fLaC", 4) != 0) return false;
  pos += 4;

  bool gotStreamInfo = false;
  bool hasFrontArt = false;
  for (int blk = 0; blk < 64 && pos + 4 <= fileSize; ++blk) {
    uint8_t bh[4];
    if (rd(ctx, pos, bh, 4) != 4) break;
    bool isLast = (bh[0] & 0x80) != 0;
    uint8_t type = bh[0] & 0x7F;
    uint32_t len = ((uint32_t)bh[1] << 16) | ((uint32_t)bh[2] << 8) | bh[3];
    pos += 4;
    if (len > fileSize - pos) break;

    if (type == 0 && len >= 34) {
      uint8_t si[34];
      if (rd(ctx, pos, si, 34) == 34) {
        out.rate = ((uint32_t)si[10] << 12) | ((uint32_t)si[11] << 4) | ((uint32_t)si[12] >> 4);
        out.channels = (uint8_t)(((si[12] >> 1) & 0x07) + 1);
        out.bits = (uint8_t)((((si[12] & 0x01) << 4) | (si[13] >> 4)) + 1);
        out.totalSamples = ((uint64_t)(si[13] & 0x0F) << 32) | ((uint64_t)si[14] << 24) |
                           ((uint64_t)si[15] << 16) | ((uint64_t)si[16] << 8) | si[17];
        if (out.rate > 0 && out.channels > 0 && out.channels <= 8) {
          gotStreamInfo = true;
          if (out.totalSamples > 0) {
            out.durationMs = (uint32_t)((out.totalSamples * 1000ULL) / out.rate);
            if (out.durationMs > 0) {
              out.bitrate = (uint32_t)((uint64_t)fileSize * 8000ULL / out.durationMs);
            }
          }
        }
      }
    } else if (type == 4 && len >= 8) {
      parseVorbisComment(rd, ctx, pos, len, out);
    } else if (type == 6 && len >= 32) {
      parsePicture(rd, ctx, pos, len, out, hasFrontArt);
    }

    pos += len;
    if (isLast) break;
  }

  return gotStreamInfo;
}

} // namespace oslogic
