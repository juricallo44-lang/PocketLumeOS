// RadioStream — internet radio: a task on core 0 that fetches an MP3 or AAC
// stream over HTTP(S) into a 256 KB PSRAM ring, strips the ICY metadata
// (keeping the song title), follows .m3u/.pls playlist links (3 levels at
// most), starts AudioService's stream source once 2 s of audio are buffered,
// and reconnects after drops (1, 2, 4 ... 30 s). A phone or SIP call pauses
// the stream; it starts again when the call ends.
//
// play()/stop() and the getters may be called from any task; read() is for
// the audio task only (single producer, single consumer, no locks).
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "AudioService.h"

namespace RadioStream {

enum class State : uint8_t { Idle, Connecting, Buffering, Playing, Reconnecting, Error };

void begin();                  // creates the task and the ring (idempotent)
void play(const char *url);    // replaces what is playing
void stop();
State state();
uint8_t bufferPct();           // ring fill 0..100
uint32_t bitrate();            // from icy-br or the stream, bit/s (0 = unknown)
AudioService::Codec codec();   // Mp3 or Aac once connected
bool title(char *out, size_t cap); // latest StreamTitle; false (and "") when none
uint32_t generation();         // bumps on a state or title change
const char *errorText();       // last error, e.g. "Not an audio stream (text/html)"

// Audio task only: up to len bytes of compressed audio, 0 when the ring is empty.
size_t read(uint8_t *buf, size_t len);

} // namespace RadioStream
