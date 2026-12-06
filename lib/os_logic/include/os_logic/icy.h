// SHOUTcast/Icecast "ICY" metadata: with "Icy-MetaData: 1" a server inserts
// a metadata block after every icy-metaint audio bytes (one length byte x 16,
// then text such as "StreamTitle='Artist - Song';"). IcyReader removes the
// blocks from the audio, whatever the read sizes, and keeps the latest title.
// Pure C++17, no allocations.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace oslogic {

class IcyReader {
public:
  void begin(uint32_t metaInt); // 0 = the stream carries no metadata
  // Copies the audio bytes of in[0..len) to audioOut (room for len bytes); returns how many.
  size_t feed(const uint8_t *in, size_t len, uint8_t *audioOut);
  // True once per new StreamTitle (UTF-8 as sent, up to 127 bytes).
  bool takeTitle(char *out, size_t cap);

private:
  uint32_t metaInt_ = 0;
  uint32_t left_ = 0;    // audio bytes until the next length byte
  uint16_t metaLeft_ = 0;
  uint16_t metaFill_ = 0;
  bool inMeta_ = false;
  bool fresh_ = false;
  char meta_[4096] = {};
  char title_[128] = {};
};

// Value of StreamTitle='...'; in a metadata block (false when absent).
bool parseStreamTitle(const char *meta, size_t len, char *out, size_t cap);

} // namespace oslogic
