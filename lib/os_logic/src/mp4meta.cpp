#include "os_logic/mp4meta.h"

#include <string.h>

namespace oslogic {
namespace {

uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
uint64_t be64(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }

struct Atom {
  uint32_t body; // payload offset
  uint32_t end;  // clamped to the parent
  char type[4];
};

bool readAtom(ReadAtFn rd, void *ctx, uint32_t off, uint32_t limit, Atom &a) {
  uint8_t h[16];
  if (limit < 8 || off > limit - 8 || rd(ctx, off, h, 8) != 8) return false;
  uint64_t size = be32(h);
  uint32_t hdr = 8;
  if (size == 1) {
    if (off > limit - 16 || rd(ctx, off + 8, h + 8, 8) != 8) return false;
    size = be64(h + 8);
    hdr = 16;
  } else if (size == 0) {
    size = limit - off;
  }
  if (size < hdr) return false;
  uint64_t end = (uint64_t)off + size;
  a.body = off + hdr;
  a.end = end > limit ? limit : (uint32_t)end;
  memcpy(a.type, h + 4, 4);
  return true;
}

bool is(const Atom &a, const char *t) { return memcmp(a.type, t, 4) == 0; }

struct Loc {
  uint32_t off = 0, len = 0;
};

struct Track {
  bool audio = false;
  uint32_t timescale = 0;
  uint64_t duration = 0;
  uint8_t channels = 0;
  uint32_t rate = 0;
  uint8_t oti = 0;
  uint32_t avgBitrate = 0;
  uint8_t asc[16] = {};
  uint8_t ascLen = 0;
  Loc stsz, stco, stsc, stts;
  bool co64 = false;
};

struct Walk {
  ReadAtFn rd;
  void *ctx;
  Track cur;
  Track audio;
  bool haveAudio = false;
  uint32_t mvTimescale = 0;
  uint64_t mvDuration = 0;
  Mp4Info *tags = nullptr;
};

size_t readBody(Walk &w, const Atom &a, uint8_t *buf, size_t cap) {
  size_t n = a.end - a.body;
  if (n > cap) n = cap;
  return w.rd(w.ctx, a.body, buf, n);
}

// Media/movie header: version 0 (32-bit times) or 1 (64-bit).
void readHeader(Walk &w, const Atom &a, uint32_t &ts, uint64_t &dur) {
  uint8_t b[32];
  size_t n = readBody(w, a, b, sizeof(b));
  if (n >= 32 && b[0] == 1) {
    ts = be32(b + 20);
    dur = be64(b + 24);
  } else if (n >= 20) {
    ts = be32(b + 12);
    dur = be32(b + 16);
  }
}

bool descLen(const uint8_t *b, size_t n, size_t &p, uint8_t &tag, uint32_t &len) {
  if (p >= n) return false;
  tag = b[p++];
  len = 0;
  for (int k = 0; k < 4; ++k) {
    if (p >= n) return false;
    uint8_t c = b[p++];
    len = len << 7 | (c & 0x7F);
    if (!(c & 0x80)) break;
  }
  return true;
}

void readEsds(Walk &w, const Atom &a) {
  uint8_t b[128];
  size_t n = readBody(w, a, b, sizeof(b));
  size_t p = 4; // version + flags
  uint8_t tag;
  uint32_t len;
  while (descLen(b, n, p, tag, len)) {
    if (tag == 3) { // ES_Descriptor: its children follow its fixed fields
      if (p + 3 > n) return;
      uint8_t flags = b[p + 2];
      p += 3;
      if (flags & 0x80) p += 2;
      if (flags & 0x40) p += p < n ? 1u + b[p] : 0u;
      if (flags & 0x20) p += 2;
    } else if (tag == 4) { // DecoderConfigDescriptor
      if (p + 13 > n) return;
      w.cur.oti = b[p];
      w.cur.avgBitrate = be32(b + p + 9);
      p += 13;
    } else if (tag == 5) { // DecoderSpecificInfo = AudioSpecificConfig
      size_t k = len < sizeof(w.cur.asc) ? len : sizeof(w.cur.asc);
      if (p + k > n) return;
      memcpy(w.cur.asc, b + p, k);
      w.cur.ascLen = (uint8_t)k;
      return;
    } else {
      p += len;
    }
  }
}

void walk(Walk &w, uint32_t off, uint32_t end, int depth);

void readSampleEntry(Walk &w, const Atom &e, int depth) {
  uint8_t b[36];
  if (w.rd(w.ctx, e.body - 8, b, sizeof(b)) != sizeof(b)) return;
  w.cur.audio = true;
  uint16_t ver = be16(b + 16);
  if (ver < 2) {
    w.cur.channels = (uint8_t)be16(b + 24);
    w.cur.rate = be32(b + 32) >> 16;
  }
  uint32_t kids = e.body - 8 + 36 + (ver == 1 ? 16u : ver == 2 ? 36u : 0u);
  walk(w, kids, e.end, depth + 1);
}

void readStsd(Walk &w, const Atom &a, int depth) {
  Atom e;
  if (!readAtom(w.rd, w.ctx, a.body + 8, a.end, e)) return;
  if (is(e, "mp4a")) readSampleEntry(w, e, depth);
}

void copyText(char *dst, size_t cap, const uint8_t *src, size_t n) {
  if (n > cap - 1) {
    n = cap - 1;
    while (n && (src[n] & 0xC0) == 0x80) --n; // don't split a UTF-8 sequence
  }
  memcpy(dst, src, n);
  dst[n] = 0;
}

void readItem(Walk &w, const Atom &item) {
  Mp4Info &o = *w.tags;
  Atom d;
  if (!readAtom(w.rd, w.ctx, item.body, item.end, d) || !is(d, "data")) return;
  uint8_t h[8];
  if (d.end - d.body < 8 || w.rd(w.ctx, d.body, h, 8) != 8) return;
  uint32_t type = be32(h) & 0xFFFFFF;
  uint32_t voff = d.body + 8, vlen = d.end - voff;
  uint8_t v[96];
  size_t n = vlen < sizeof(v) ? vlen : sizeof(v);
  if (is(item, "covr")) {
    if (!o.artLen && (type == 13 || type == 14) && vlen) {
      o.artOffset = voff;
      o.artLen = vlen;
      o.artPng = type == 14;
    }
    return;
  }
  if (w.rd(w.ctx, voff, v, n) != n) return;
  char *dst = nullptr;
  size_t cap = 0;
  if (is(item, "\xA9" "nam")) dst = o.title, cap = sizeof(o.title);
  else if (is(item, "\xA9" "ART")) dst = o.artist, cap = sizeof(o.artist);
  else if (is(item, "\xA9" "alb")) dst = o.album, cap = sizeof(o.album);
  else if (is(item, "aART")) dst = o.albumArtist, cap = sizeof(o.albumArtist);
  else if (is(item, "\xA9" "gen")) dst = o.genre, cap = sizeof(o.genre);
  if (dst && type == 1) {
    copyText(dst, cap, v, n);
  } else if (is(item, "trkn") && n >= 4) {
    o.track = be16(v + 2);
  } else if (is(item, "\xA9" "day") && n >= 4) {
    uint16_t y = 0;
    for (int i = 0; i < 4 && v[i] >= '0' && v[i] <= '9'; ++i) y = (uint16_t)(y * 10 + (v[i] - '0'));
    if (y >= 1000) o.year = y;
  } else if (is(item, "gnre") && n >= 2 && !o.genre[0]) {
    const char *g = id3GenreName((int)be16(v) - 1);
    if (g) copyText(o.genre, sizeof(o.genre), (const uint8_t *)g, strlen(g));
  }
}

Loc locOf(const Atom &a) {
  Loc l;
  l.off = a.body;
  l.len = a.end - a.body;
  return l;
}

void walk(Walk &w, uint32_t off, uint32_t end, int depth) {
  if (depth > 10) return;
  Atom a;
  while (off < end && readAtom(w.rd, w.ctx, off, end, a)) {
    if (is(a, "moov") || is(a, "mdia") || is(a, "minf") || is(a, "stbl") || is(a, "udta") || is(a, "wave")) {
      walk(w, a.body, a.end, depth + 1);
    } else if (is(a, "trak")) {
      w.cur = Track();
      walk(w, a.body, a.end, depth + 1);
      if (w.cur.audio && !w.haveAudio) {
        w.audio = w.cur;
        w.haveAudio = true;
      }
    } else if (is(a, "meta")) {
      // ISO meta is a full box (4-byte version); QuickTime meta is not.
      uint8_t b[8];
      uint32_t skip = 4;
      if (w.rd(w.ctx, a.body, b, 8) == 8 && !memcmp(b + 4, "hdlr", 4)) skip = 0;
      walk(w, a.body + skip, a.end, depth + 1);
    } else if (is(a, "ilst")) {
      if (w.tags) {
        uint32_t p = a.body;
        Atom item;
        while (p < a.end && readAtom(w.rd, w.ctx, p, a.end, item)) {
          readItem(w, item);
          p = item.end;
        }
      }
    } else if (is(a, "mvhd")) {
      readHeader(w, a, w.mvTimescale, w.mvDuration);
    } else if (is(a, "mdhd")) {
      readHeader(w, a, w.cur.timescale, w.cur.duration);
    } else if (is(a, "stsd")) {
      readStsd(w, a, depth);
    } else if (is(a, "esds")) {
      readEsds(w, a);
    } else if (is(a, "stsz")) {
      w.cur.stsz = locOf(a);
    } else if (is(a, "stco")) {
      w.cur.stco = locOf(a);
      w.cur.co64 = false;
    } else if (is(a, "co64")) {
      w.cur.stco = locOf(a);
      w.cur.co64 = true;
    } else if (is(a, "stsc")) {
      w.cur.stsc = locOf(a);
    } else if (is(a, "stts")) {
      w.cur.stts = locOf(a);
    }
    off = a.end;
  }
}

bool findAudio(Walk &w, uint32_t fileSize) {
  Atom a;
  if (!readAtom(w.rd, w.ctx, 0, fileSize, a) || !is(a, "ftyp")) return false;
  uint32_t off = 0;
  while (off < fileSize && readAtom(w.rd, w.ctx, off, fileSize, a)) {
    if (is(a, "moov")) walk(w, a.body, a.end, 1);
    off = a.end;
  }
  return w.haveAudio;
}

// Reads `count` big-endian 32-bit words at off into dst.
bool readWords(ReadAtFn rd, void *ctx, uint32_t off, uint32_t count, uint32_t *dst) {
  size_t bytes = (size_t)count * 4;
  if (rd(ctx, off, (uint8_t *)dst, bytes) != bytes) return false;
  for (uint32_t i = 0; i < count; ++i) dst[i] = be32((const uint8_t *)&dst[i]);
  return true;
}

} // namespace

bool probeMp4(ReadAtFn rd, void *ctx, uint32_t fileSize, Mp4Info &out) {
  memset(&out, 0, sizeof(out));
  if (!rd) return false;
  Walk w;
  w.rd = rd;
  w.ctx = ctx;
  w.tags = &out;
  if (!findAudio(w, fileSize)) return false;
  const Track &t = w.audio;
  out.timescale = t.timescale;
  if (t.timescale) out.durationMs = (uint32_t)(t.duration * 1000u / t.timescale);
  else if (w.mvTimescale) out.durationMs = (uint32_t)(w.mvDuration * 1000u / w.mvTimescale);
  memcpy(out.asc, t.asc, sizeof(out.asc));
  out.ascLen = t.ascLen;
  out.rate = t.rate;
  out.channels = t.channels;
  if (t.ascLen >= 2) { // fill gaps from the AudioSpecificConfig
    static const uint32_t kRates[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000,
                                        22050, 16000, 12000, 11025, 8000, 7350};
    uint8_t fi = (uint8_t)((t.asc[0] & 7) << 1 | t.asc[1] >> 7);
    if (!out.rate && fi < 13) out.rate = kRates[fi];
    if (!out.channels) out.channels = (t.asc[1] >> 3) & 0x0F;
  }
  if (!out.rate) out.rate = t.timescale;
  bool aacOti = t.oti == 0x40 || t.oti == 0x66 || t.oti == 0x67 || t.oti == 0x68;
  out.aac = t.ascLen > 0 && aacOti;
  uint8_t sz[12];
  if (t.stsz.len >= 12 && rd(ctx, t.stsz.off, sz, 12) == 12) out.sampleCount = be32(sz + 8);
  out.avgBitrate = t.avgBitrate;
  if (!out.avgBitrate && out.durationMs) out.avgBitrate = (uint32_t)((uint64_t)fileSize * 8000u / out.durationMs);
  return true;
}

void Mp4Samples::release() {
  if (free_) {
    free_(sizes_);
    free_(chunkOff_);
    free_(chunkFirst_);
    free_(stts_);
  }
  sizes_ = chunkOff_ = chunkFirst_ = stts_ = nullptr;
  n_ = covered_ = constSize_ = chunks_ = runs_ = timescale_ = 0;
}

bool Mp4Samples::load(ReadAtFn rd, void *ctx, uint32_t fileSize, AllocFn a, FreeFn f) {
  release();
  if (!rd || !a || !f) return false;
  free_ = f;
  Walk w;
  w.rd = rd;
  w.ctx = ctx;
  if (!findAudio(w, fileSize)) return false;
  const Track &t = w.audio;
  timescale_ = t.timescale;
  uint8_t h[12];
  // stsz: version/flags, sample size (0 = table), count, sizes
  if (t.stsz.len < 12 || rd(ctx, t.stsz.off, h, 12) != 12) return false;
  constSize_ = be32(h + 4);
  uint32_t n = be32(h + 8);
  if (!n) return false;
  if (!constSize_) {
    if ((uint64_t)n * 4 > t.stsz.len - 12) return false;
    sizes_ = (uint32_t *)a((size_t)n * 4);
    if (!sizes_ || !readWords(rd, ctx, t.stsz.off + 12, n, sizes_)) { release(); return false; }
  }
  n_ = n;
  // stco / co64: version/flags, count, offsets
  if (t.stco.len < 8 || rd(ctx, t.stco.off, h, 8) != 8) { release(); return false; }
  uint32_t chunks = be32(h + 4);
  uint32_t width = t.co64 ? 2 : 1;
  if (!chunks || (uint64_t)chunks * 4 * width > t.stco.len - 8) { release(); return false; }
  chunkOff_ = (uint32_t *)a((size_t)chunks * 4 * width);
  chunkFirst_ = (uint32_t *)a((size_t)chunks * 4);
  if (!chunkOff_ || !chunkFirst_ || !readWords(rd, ctx, t.stco.off + 8, chunks * width, chunkOff_)) { release(); return false; }
  if (t.co64) {
    for (uint32_t i = 0; i < chunks; ++i) {
      if (chunkOff_[2 * i]) { release(); return false; } // beyond 4 GB
      chunkOff_[i] = chunkOff_[2 * i + 1];
    }
  }
  chunks_ = chunks;
  // stsc: version/flags, count, (first chunk 1-based, samples per chunk, description)
  if (t.stsc.len < 8 || rd(ctx, t.stsc.off, h, 8) != 8) { release(); return false; }
  uint32_t entries = be32(h + 4);
  if (!entries || (uint64_t)entries * 12 > t.stsc.len - 8) { release(); return false; }
  uint32_t *sc = (uint32_t *)a((size_t)entries * 12);
  if (!sc || !readWords(rd, ctx, t.stsc.off + 8, entries * 3, sc)) { f(sc); release(); return false; }
  uint32_t s = 0;
  bool ok = sc[0] == 1; // the first run must start at chunk 1
  for (uint32_t e = 0; e < entries && ok; ++e) {
    uint32_t first = sc[e * 3], spc = sc[e * 3 + 1];
    uint32_t next = e + 1 < entries ? sc[(e + 1) * 3] : chunks + 1;
    if (!first || !spc || next < first) { ok = false; break; }
    for (uint32_t c = first - 1; c + 1 < next && c < chunks; ++c) {
      chunkFirst_[c] = s;
      s += spc;
    }
  }
  f(sc);
  if (!ok) { release(); return false; }
  covered_ = s;
  // stts: version/flags, count, (sample count, delta)
  if (t.stts.len >= 8 && rd(ctx, t.stts.off, h, 8) == 8) {
    uint32_t r = be32(h + 4);
    if (r && (uint64_t)r * 8 <= t.stts.len - 8) {
      stts_ = (uint32_t *)a((size_t)r * 8);
      if (stts_ && readWords(rd, ctx, t.stts.off + 8, r * 2, stts_)) runs_ = r;
    }
  }
  return true;
}

bool Mp4Samples::sample(uint32_t i, uint32_t &offset, uint32_t &size) const {
  if (i >= n_ || i >= covered_ || !chunks_) return false;
  uint32_t lo = 0, hi = chunks_ - 1;
  while (lo < hi) { // last chunk whose first sample <= i
    uint32_t mid = (lo + hi + 1) / 2;
    if (chunkFirst_[mid] <= i) lo = mid;
    else hi = mid - 1;
  }
  uint32_t off = chunkOff_[lo];
  for (uint32_t k = chunkFirst_[lo]; k < i; ++k) off += sizeOf(k);
  offset = off;
  size = sizeOf(i);
  return true;
}

uint32_t Mp4Samples::sampleForMs(uint32_t ms) const {
  if (!n_) return 0;
  if (!runs_ || !timescale_) return 0;
  uint64_t t = (uint64_t)ms * timescale_ / 1000u;
  uint32_t idx = 0;
  for (uint32_t r = 0; r < runs_; ++r) {
    uint32_t cnt = stts_[r * 2], delta = stts_[r * 2 + 1];
    uint64_t span = (uint64_t)cnt * delta;
    if (delta && t < span) {
      uint64_t k = idx + t / delta;
      return k < n_ ? (uint32_t)k : n_ - 1;
    }
    t -= span;
    idx += cnt;
  }
  return n_ - 1;
}

} // namespace oslogic
