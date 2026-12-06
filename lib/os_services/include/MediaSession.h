// MediaSession — what is playing, for system-wide media controls (the Control
// Center tile and the lock-screen card): the source, title, subtitle,
// position, a small cover, and a way to send play/pause, next, previous and
// seek back to whoever plays. The Music player publishes; the shell reads.
//
// UI task only.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace MediaSession {

enum class Source : uint8_t { None, File, Radio };
enum class Cmd : uint8_t { PlayPause, Next, Prev, Seek };

struct Info {
  Source source;
  bool playing;
  char title[72];
  char sub[64];   // artist for files, the station name or stream title for radio
  uint32_t posMs; // 0 for radio
  uint32_t durMs; // 0 for radio
};

constexpr int kCover = 96; // cover side in pixels (RGB565)

using Handler = void (*)(Cmd c, uint32_t arg);
void setHandler(Handler h);
void publish(const Info &i);           // bumps generation() when anything but posMs changed
void setCover(const uint16_t *rgb565); // kCover x kCover, copied into PSRAM; nullptr = none
Info info();
const uint16_t *cover();               // nullptr when none
uint32_t generation();
void command(Cmd c, uint32_t arg = 0); // forwards to the handler (seek: arg = ms)

} // namespace MediaSession
