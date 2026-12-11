// AudioService — Core 0 task owning I2S + amp + codec volume. Message based:
// the UI enqueues AudioCmd; state/level/position are published as atomics.
// Clean (un)mute: codec muted -> I2S zeros 50 ms -> amp on -> 100 ms DAC ramp.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "ServiceTypes.h"
#include "os_logic/eq.h"

namespace AudioService {
void begin(uint8_t volume);
void task(void *);

void playTone(uint16_t freq, uint16_t ms, uint8_t vol = 100, bool square = false);
void playDtmf(char key, uint16_t ms = 150);
void playSequence(SoundId id);
void loopSequence(SoundId id);    // repeats until stop() (alarm)
void playWav(const char *path, uint32_t startByte = 0);
// Music file by extension: .mp3 (MPEG-1/2/2.5 layer III, libhelix), .flac (dr_flac), or .wav.
// The music equalizer applies to all three.
void playFile(const char *path, uint32_t startMs = 0);
bool isPlayable(const char *path);  // .mp3, .flac, or .wav name
void setEq(const oslogic::EqSettings &s); // applied at once; the caller saves it (NVS music/eq)
oslogic::EqSettings savedEq();             // music/eq from NVS (defaults when unset)
void seekMs(uint32_t ms);
void playChiptune(uint8_t track);
void playPattern(const ChipPattern &p, bool loop);
void playDrums(const DrumPattern &p);
void updateDrums(const DrumPattern &p);
void triggerDrum(uint8_t voice, uint8_t note = 36);
void startRecord(const char *path);
void stopRecord();
void setVolume(uint8_t pct);
void setAlarmVolume(uint8_t pct);
void stop();
void pause();
void resume();
void seekPct(uint8_t pct);
void micMonitor(bool on);
void keyClick();                  // honours the key-click setting
void callStart();
void callTalk(bool talking);
void callFrame(const uint8_t *mulaw160);
void callEnd();
void sipStart();                  // SIP call audio (SipService media), 16 kHz full duplex + AEC
void sipEnd();

AudioPlayState state();
bool mainActive();                // WAV / chiptune / pattern playing or paused
uint32_t positionMs();
uint32_t durationMs();
uint8_t outputLevel();            // 0..100
uint8_t inputLevel();             // 0..100 (mic)
uint32_t recordedMs();
uint8_t volume();
// Format of the music file being played (0s when none).
struct TrackFormat {
  uint32_t rate;
  uint32_t bitrate; // bit/s (average for VBR MP3 / FLAC)
  uint8_t channels;
  uint8_t bits;
  bool mp3;
  bool flac;
  bool vbr;
};
TrackFormat trackFormat();
int chiptuneCount();
const char *chiptuneName(int idx);
int8_t patternStep();             // current sequencer step (-1 if not playing)

// WAV header probe (any task; takes the FS lock)
struct WavInfo {
  uint32_t rate;
  uint16_t channels;
  uint16_t bits;
  uint32_t dataOffset;
  uint32_t dataBytes;
};
bool probeWav(const char *path, WavInfo &out);
} // namespace AudioService
