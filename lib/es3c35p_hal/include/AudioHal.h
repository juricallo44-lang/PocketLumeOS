// AudioHal — I2S (ESP_I2S I2SClass) + SC8002B amplifier enable. Owned by the
// AudioService task; never touch from the UI task.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace AudioHal {
void ampMuteEarly();            // first line of setup(): IO1 HIGH = amp off
bool begin(uint32_t rate);      // stereo 16-bit Philips, MCLK 256 x fs
bool setRate(uint32_t rate);
uint32_t rate();
size_t writeFrames(const int16_t *stereo, size_t frames, uint32_t timeoutMs);
size_t readFrames(int16_t *stereo, size_t frames);
void ampEnable(bool on);
bool ampOn();

#ifdef DEVTOOLS
// Simultaneous speaker + USB audio capture tap (DEVTOOLS builds only; 0 bytes in release).
// channels: 1 = mono 16-bit PCM (default, lowest USB bandwidth), 2 = stereo 16-bit PCM.
void usbTapEnable(bool on, uint8_t channels = 1);
bool usbTapEnabled();
uint8_t usbTapChannels();
// Drains buffered 16-bit PCM samples into dst (up to maxSamples).
size_t usbTapPop(int16_t *dst, size_t maxSamples, uint32_t &outRate, uint8_t &outCh);
#endif
} // namespace AudioHal
