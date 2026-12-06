#include "AudioService.h"

#include <Arduino.h>
#include <atomic>
#include <esp_heap_caps.h>
#include <math.h>
#include <new>
#include <stdio.h>
#include <string.h>

#include "AudioHal.h"
#include "ChatService.h"
#include "Es8311.h"
#include "EventBus.h"
#include "Log.h"
#include "RadioStream.h"
#include "Settings.h"
#include "SipService.h"
#include "Storage.h"
#include "SystemState.h"
#include "os_logic/eq.h"
#include "os_logic/media.h"
#include "os_logic/misc.h"
#include "os_logic/adts.h"
#include "os_logic/mp3meta.h"
#include "os_logic/mp4meta.h"
#include "os_logic/spectrum.h"

extern "C" {
#include "aacdec.h"
#include "esp_aec.h"
#include "mp3dec.h"
}

namespace {
constexpr int kChunk = 256; // frames per render chunk
constexpr int kSipFrame = 320; // SIP call: 20 ms at 16 kHz
constexpr int kFrameMax = kSipFrame > kChunk ? kSipFrame : kChunk;
constexpr uint32_t kToneRate = 16000;
constexpr uint32_t kCallRate = 8000;
constexpr uint32_t kChipRate = 22050;

int16_t s_sine[256];

// ---------------------------------------------------------------- published state
volatile AudioPlayState s_state = AudioPlayState::Idle;
volatile uint32_t s_posMs = 0, s_durMs = 0, s_recMs = 0;
volatile uint8_t s_outLevel = 0, s_inLevel = 0;
volatile uint8_t s_volume = 60, s_alarmVolume = 80;
volatile int8_t s_patStep = -1;

// ---------------------------------------------------------------- output power
bool s_ampOn = false;
uint32_t s_lastActiveMs = 0;
uint8_t s_dacNow = 0;
int16_t s_frame[kFrameMax * 2];
int16_t s_in[kFrameMax * 2];
int16_t s_mono[kChunk];

void writeZeros(uint32_t ms) {
  static int16_t zeros[kChunk * 2];
  uint32_t frames = AudioHal::rate() * ms / 1000;
  while (frames) {
    size_t n = frames > (uint32_t)kChunk ? (size_t)kChunk : (size_t)frames;
    AudioHal::writeFrames(zeros, n, 50);
    frames -= (uint32_t)n;
  }
}

void rampDac(uint8_t from, uint8_t to) {
  for (int i = 1; i <= 10; ++i) {
    int v = from + ((int)to - (int)from) * i / 10;
    Es8311::setVolume((uint8_t)v);
    writeZeros(10);
  }
  s_dacNow = to;
}

void ensureOutput(uint8_t target) {
  if (!s_ampOn) {
    writeZeros(50);
    Es8311::setMute(false);
    AudioHal::ampEnable(true);
    s_ampOn = true;
    rampDac(0, target);
  } else if (s_dacNow != target) {
    Es8311::setVolume(target);
    s_dacNow = target;
  }
}

void shutdownOutput() {
  if (!s_ampOn) return;
  rampDac(s_dacNow, 0);
  Es8311::setMute(true);
  AudioHal::ampEnable(false);
  s_ampOn = false;
}

// ---------------------------------------------------------------- tone voices (fx layer)
struct Note {
  uint16_t f1, f2; // two tones summed (DTMF); f2 = 0 for single tone
  uint16_t ms;
  uint8_t vol;     // 0..100
  uint8_t wave;    // 0 sine, 1 square, 2 decaying sine (bell)
};
constexpr int kFxMax = 48;
Note s_fx[kFxMax];
int s_fxHead = 0, s_fxCount = 0;
bool s_fxLoop = false;
SoundId s_loopId = SoundId::Alarm;
uint32_t s_ph1 = 0, s_ph2 = 0;
uint32_t s_noteLeft = 0, s_noteTotal = 0;
Note s_cur = {};
bool s_haveNote = false;
bool s_alarmLevel = false;

void fxPush(const Note &n) {
  if (s_fxCount >= kFxMax) return;
  s_fx[(s_fxHead + s_fxCount) % kFxMax] = n;
  ++s_fxCount;
}

void N(uint16_t f, uint16_t ms, uint8_t v = 80, uint8_t w = 0) { fxPush(Note{f, 0, ms, v, w}); }

void pushSequence(SoundId id) {
  switch (id) {
  case SoundId::Chime: N(1047, 110); N(1319, 110); N(1568, 220); break;
  case SoundId::Alarm:
    for (int i = 0; i < 4; ++i) {
      N(880, 180, 100);
      N(0, 120);
    }
    N(0, 400);
    break;
  case SoundId::Notification: N(1319, 80); N(0, 40); N(1760, 140); break;
  case SoundId::KeyClick: N(2200, 6, 35, 1); break;
  case SoundId::Error: N(440, 140, 90, 1); N(0, 30); N(330, 240, 90, 1); break;
  case SoundId::Ringtone:
    N(784, 140); N(988, 140); N(1175, 140); N(988, 140); N(784, 260); N(0, 160);
    N(784, 140); N(988, 140); N(1175, 280); N(0, 700);
    break;
  case SoundId::Success: N(1047, 80); N(1568, 180); break;
  case SoundId::Tick: N(1500, 6, 40, 1); break;
  case SoundId::AlarmSoft: N(523, 300, 60); N(659, 300, 70); N(784, 300, 80); N(1047, 500, 90); N(0, 600); break;
  case SoundId::AlarmBeep:
    for (int i = 0; i < 4; ++i) {
      N(1000, 100, 100, 1);
      N(0, 100);
    }
    N(0, 500);
    break;
  case SoundId::AlarmBell: N(1568, 700, 100, 2); N(1175, 700, 100, 2); N(0, 300); break;
  case SoundId::CueIn: N(523, 180, 60); N(659, 320, 60); break;
  case SoundId::CueOut: N(659, 180, 60); N(523, 320, 60); break;
  case SoundId::Ringback: N(425, 1000, 45); N(0, 3000); break;
  case SoundId::Count: break;
  }
}

void dtmfPair(char k, uint16_t &lo, uint16_t &hi) {
  static const char kKeys[4][4] = {{'1', '2', '3', 'A'}, {'4', '5', '6', 'B'}, {'7', '8', '9', 'C'}, {'*', '0', '#', 'D'}};
  static const uint16_t kRow[] = {697, 770, 852, 941};
  static const uint16_t kCol[] = {1209, 1336, 1477, 1633};
  lo = hi = 0;
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
      if (kKeys[r][c] == k) {
        lo = kRow[r];
        hi = kCol[c];
      }
}

bool fxActive() { return s_haveNote || s_fxCount > 0 || s_fxLoop; }

int16_t clamp16(int32_t v) { return (int16_t)(v > 32767 ? 32767 : (v < -32768 ? -32768 : v)); }

// Render the fx layer additively into buf (stereo)
void renderFx(int16_t *buf, int frames) {
  uint32_t rate = AudioHal::rate();
  for (int i = 0; i < frames; ++i) {
    if (!s_haveNote) {
      if (s_fxCount == 0 && s_fxLoop) pushSequence(s_loopId);
      if (s_fxCount == 0) break;
      s_cur = s_fx[s_fxHead];
      s_fxHead = (s_fxHead + 1) % kFxMax;
      --s_fxCount;
      s_noteTotal = s_noteLeft = rate * s_cur.ms / 1000;
      s_haveNote = s_noteLeft > 0;
      s_ph1 = s_ph2 = 0;
      if (!s_haveNote) continue;
    }
    int32_t v = 0;
    if (s_cur.f1) {
      uint32_t inc1 = (uint32_t)(((uint64_t)s_cur.f1 << 32) / rate);
      s_ph1 += inc1;
      int32_t a = (s_cur.wave == 1) ? ((s_ph1 & 0x80000000u) ? 9000 : -9000) : s_sine[s_ph1 >> 24] * 9 / 32;
      if (s_cur.f2) {
        uint32_t inc2 = (uint32_t)(((uint64_t)s_cur.f2 << 32) / rate);
        s_ph2 += inc2;
        a = a * 6 / 10 + (s_sine[s_ph2 >> 24] * 9 / 32) * 6 / 10;
      }
      // 5 ms attack/release envelope (bell: linear decay over the note)
      uint32_t elapsed = s_noteTotal - s_noteLeft;
      uint32_t env5 = rate / 200;
      int32_t env = 256;
      if (elapsed < env5) env = (int32_t)(elapsed * 256 / env5);
      if (s_noteLeft < env5) env = (int32_t)(s_noteLeft * 256 / env5);
      if (s_cur.wave == 2) env = env * (int32_t)s_noteLeft / (int32_t)(s_noteTotal ? s_noteTotal : 1);
      v = a * env / 256 * s_cur.vol / 100;
    }
    buf[i * 2] = clamp16(buf[i * 2] + v);
    buf[i * 2 + 1] = clamp16(buf[i * 2 + 1] + v);
    if (--s_noteLeft == 0) s_haveNote = false;
  }
}

// ---------------------------------------------------------------- main sources
enum class Main { None, Wav, Chip, Pattern, Record, Monitor, Call, Sip, Mp3, Aac, Stream };
Main s_main = Main::None;
volatile bool s_streaming = false; // s_main == Main::Stream, for other tasks
bool s_paused = false;

// WAV streaming through a PSRAM ring buffer
FILE *s_wav = nullptr;
AudioService::WavInfo s_wi = {};
uint32_t s_wavRead = 0;   // data bytes read from file
uint32_t s_wavPlayed = 0; // data bytes consumed
uint8_t *s_ring = nullptr;
constexpr uint32_t kRing = 32 * 1024;
uint32_t s_ringR = 0, s_ringW = 0, s_ringFill = 0;
uint8_t s_tmp[2048];

void wavClose() {
  if (s_wav) {
    FsLock l;
    fclose(s_wav);
  }
  s_wav = nullptr;
}

void ringRefill() {
  if (!s_wav || !s_ring) return;
  while (s_ringFill < kRing - sizeof(s_tmp) && s_wavRead < s_wi.dataBytes) {
    size_t want = sizeof(s_tmp);
    if (want > s_wi.dataBytes - s_wavRead) want = s_wi.dataBytes - s_wavRead;
    size_t got;
    {
      FsLock l;
      got = fread(s_tmp, 1, want, s_wav);
    }
    if (got == 0) {
      s_wavRead = s_wi.dataBytes;
      break;
    }
    for (size_t i = 0; i < got; ++i) {
      s_ring[s_ringW] = s_tmp[i];
      s_ringW = (s_ringW + 1) % kRing;
    }
    s_ringFill += (uint32_t)got;
    s_wavRead += (uint32_t)got;
  }
}

uint8_t ringByte() {
  uint8_t b = s_ring[s_ringR];
  s_ringR = (s_ringR + 1) % kRing;
  --s_ringFill;
  return b;
}

// returns frames produced (0 = end)
int renderWav(int16_t *buf, int frames) {
  ringRefill();
  int frameBytes = (s_wi.bits / 8) * s_wi.channels;
  int n = 0;
  while (n < frames && s_ringFill >= (uint32_t)frameBytes) {
    int32_t l, r;
    if (s_wi.bits == 8) {
      l = ((int32_t)ringByte() - 128) << 8;
      r = s_wi.channels == 2 ? (((int32_t)ringByte() - 128) << 8) : l;
    } else {
      uint8_t a = ringByte(), b = ringByte();
      l = (int16_t)(a | (b << 8));
      if (s_wi.channels == 2) {
        uint8_t c = ringByte(), d = ringByte();
        r = (int16_t)(c | (d << 8));
      } else {
        r = l;
      }
    }
    buf[n * 2] = (int16_t)l;
    buf[n * 2 + 1] = (int16_t)r;
    s_wavPlayed += (uint32_t)frameBytes;
    ++n;
  }
  uint32_t byteRate = s_wi.rate * (uint32_t)frameBytes;
  if (byteRate) s_posMs = (uint32_t)((uint64_t)s_wavPlayed * 1000 / byteRate);
  return n;
}

// ---------------------------------------------------------------- music equalizer and format
oslogic::Equalizer s_eq;
oslogic::EqSettings s_eqSet = oslogic::eqDefaults();
uint32_t s_eqRate = 0;
volatile uint32_t s_fmtRate = 0, s_fmtBitrate = 0;
volatile uint8_t s_fmtCh = 0, s_fmtBits = 0;
volatile bool s_fmtMp3 = false, s_fmtVbr = false, s_fmtM4a = false;
volatile uint8_t s_fmtCodec = 0; // AudioService::Codec

// ---------------------------------------------------------------- spectrum (visualiser)
// Computed on the audio task from the post-EQ output; published through two
// buffers and a sequence counter, so neither side ever waits for the other.
oslogic::Spectrum *s_spec = nullptr;
std::atomic<bool> s_specOn{false};
bool s_specWas = false;
uint32_t s_specRate = 0;
uint8_t s_specBuf[2][oslogic::kSpecBands];
std::atomic<uint32_t> s_specSeq{0}; // 0 = no bands yet; the latest are in s_specBuf[seq & 1]

void feedSpectrum(const int16_t *pcm, int frames, uint32_t rate) {
  bool on = s_specOn.load(std::memory_order_relaxed);
  if (on != s_specWas) {
    s_specWas = on;
    if (on && !s_spec) {
      void *mem = heap_caps_malloc(sizeof(oslogic::Spectrum), MALLOC_CAP_SPIRAM);
      if (mem) s_spec = new (mem) oslogic::Spectrum();
      s_specRate = 0;
    }
    s_specSeq.store(0, std::memory_order_release);
    if (s_spec) s_spec->reset();
  }
  if (!on || !s_spec || frames <= 0 || !rate) return;
  if (rate != s_specRate) {
    s_specRate = rate;
    s_spec->begin(rate);
  }
  if (!s_spec->push(pcm, (size_t)frames, 2)) return;
  uint32_t seq = s_specSeq.load(std::memory_order_relaxed) + 1;
  memcpy(s_specBuf[seq & 1], s_spec->bands(), oslogic::kSpecBands);
  s_specSeq.store(seq, std::memory_order_release);
}

void eqForRate(uint32_t rate) {
  s_eqRate = rate;
  s_eq.configure(s_eqSet, rate);
}

// ---------------------------------------------------------------- MP3 (libhelix)
constexpr size_t kMp3In = 8 * 1024;
FILE *s_mp3 = nullptr;
HMP3Decoder s_hmp3 = nullptr;
oslogic::Mp3Info s_mi = {};
uint8_t *s_mIn = nullptr;     // input window
uint8_t *s_mPtr = nullptr;    // next byte to decode inside s_mIn
int s_mLen = 0;               // bytes left from s_mPtr
uint32_t s_mFilePos = 0;      // next file offset to read
uint32_t s_mEnd = 0;          // end of the audio data
int16_t *s_mPcm = nullptr;    // one decoded frame, stereo
int s_mPcmN = 0, s_mPcmR = 0; // frames in s_mPcm / frames already played
uint64_t s_mPlayed = 0;       // frames played since s_mBaseMs
uint32_t s_mBaseMs = 0;
uint32_t s_mRate = 44100;
bool s_mDone = false;
bool s_mStream = false;       // input comes from RadioStream, not a file

size_t fileReadAt(void *ctx, uint32_t off, uint8_t *buf, size_t len) {
  FILE *f = static_cast<FILE *>(ctx);
  FsLock l;
  if (fseek(f, (long)off, SEEK_SET) != 0) return 0;
  return fread(buf, 1, len, f);
}

void mp3Close() {
  if (s_mp3) {
    FsLock l;
    fclose(s_mp3);
  }
  s_mp3 = nullptr;
  if (s_hmp3) MP3FreeDecoder(s_hmp3);
  s_hmp3 = nullptr;
  if (s_mIn) heap_caps_free(s_mIn);
  if (s_mPcm) heap_caps_free(s_mPcm);
  s_mIn = nullptr;
  s_mPcm = nullptr;
  s_mStream = false;
}

void mp3SeekTo(uint32_t off, uint32_t ms) {
  s_mFilePos = off;
  s_mPtr = s_mIn;
  s_mLen = 0;
  s_mPcmN = s_mPcmR = 0;
  s_mPlayed = 0;
  s_mBaseMs = ms;
  s_posMs = ms;
  s_mDone = false;
  s_eq.reset();
}

// Tops up the input window; false when no more file data.
bool mp3Fill() {
  if (!s_mStream && s_mFilePos >= s_mEnd) return false;
  if (s_mLen > 0 && s_mPtr != s_mIn) memmove(s_mIn, s_mPtr, (size_t)s_mLen);
  s_mPtr = s_mIn;
  size_t room = kMp3In - (size_t)s_mLen;
  if (s_mStream) { // no data yet is not the end: the caller plays silence and tries again
    size_t got = room ? RadioStream::read(s_mIn + s_mLen, room) : 0;
    s_mLen += (int)got;
    return got > 0;
  }
  if (room > s_mEnd - s_mFilePos) room = s_mEnd - s_mFilePos;
  if (room == 0) return true;
  size_t got;
  {
    FsLock l;
    fseek(s_mp3, (long)s_mFilePos, SEEK_SET);
    got = fread(s_mIn + s_mLen, 1, room, s_mp3);
  }
  if (got == 0) {
    s_mFilePos = s_mEnd;
    return false;
  }
  s_mLen += (int)got;
  s_mFilePos += (uint32_t)got;
  return true;
}

// Decodes the next frame into s_mPcm; false at the end of the file.
bool mp3NextFrame() {
  int errors = 0;
  s_mPcmN = s_mPcmR = 0;
  for (int guard = 0; guard < 64; ++guard) {
    if (s_mLen < 2048) mp3Fill();
    if (s_mLen < 4) return false;
    int off = MP3FindSyncWord(s_mPtr, s_mLen);
    if (off < 0) {
      s_mPtr += s_mLen - 3; // keep a possible partial sync word
      s_mLen = 3;
      if (!mp3Fill()) return false;
      continue;
    }
    s_mPtr += off;
    s_mLen -= off;
    int err = MP3Decode(s_hmp3, &s_mPtr, &s_mLen, s_mPcm, 0);
    if (err == ERR_MP3_NONE) {
      MP3FrameInfo fi;
      MP3GetLastFrameInfo(s_hmp3, &fi);
      int ch = fi.nChans > 0 ? fi.nChans : 1;
      int frames = fi.outputSamps / ch;
      if (frames <= 0) continue;
      if (ch == 1)
        for (int i = frames - 1; i >= 0; --i) s_mPcm[i * 2] = s_mPcm[i * 2 + 1] = s_mPcm[i];
      if ((uint32_t)fi.samprate != s_mRate && fi.samprate > 0) {
        s_mRate = (uint32_t)fi.samprate;
        AudioHal::setRate(s_mRate);
        eqForRate(s_mRate);
        s_fmtRate = s_mRate;
      }
      s_mPcmN = frames;
      s_mPcmR = 0;
      return true;
    }
    if (err == ERR_MP3_INDATA_UNDERFLOW) {
      if (!mp3Fill()) return false;
      continue;
    }
    if (err == ERR_MP3_MAINDATA_UNDERFLOW) continue; // bit reservoir refills after a seek
    // damaged frame: step past this sync word
    if (s_mLen > 0) {
      ++s_mPtr;
      --s_mLen;
    }
    if (++errors > 32) return false;
  }
  return true; // nothing decoded this round, try again next chunk
}

// returns frames produced (0 = end)
int renderMp3(int16_t *buf, int frames) {
  int n = 0;
  while (n < frames) {
    if (s_mPcmR >= s_mPcmN) {
      if (!mp3NextFrame()) {
        s_mDone = true;
        break;
      }
      if (s_mPcmN == 0) break;
    }
    int take = s_mPcmN - s_mPcmR;
    if (take > frames - n) take = frames - n;
    memcpy(buf + n * 2, s_mPcm + s_mPcmR * 2, (size_t)take * 4);
    s_mPcmR += take;
    n += take;
  }
  s_mPlayed += (uint64_t)n;
  s_posMs = s_mBaseMs + (uint32_t)(s_mPlayed * 1000 / (s_mRate ? s_mRate : 44100));
  return n;
}

bool mp3Open(const char *path, uint32_t startMs) {
  uint32_t size = 0;
  {
    FsLock l;
    s_mp3 = fopen(path, "rb");
    if (s_mp3 && fseek(s_mp3, 0, SEEK_END) == 0) size = (uint32_t)ftell(s_mp3);
  }
  if (!s_mp3) return false;
  uint8_t h[10];
  uint32_t from = 0;
  if (fileReadAt(s_mp3, 0, h, sizeof(h)) == sizeof(h) && !memcmp(h, "ID3", 3))
    from = 10 + ((uint32_t)(h[6] & 0x7F) << 21 | (uint32_t)(h[7] & 0x7F) << 14 | (uint32_t)(h[8] & 0x7F) << 7 |
                 (uint32_t)(h[9] & 0x7F));
  if (!oslogic::probeMp3(fileReadAt, s_mp3, size, from, s_mi) || s_mi.first.layer != 3) {
    mp3Close();
    return false;
  }
  s_hmp3 = MP3InitDecoder();
  s_mIn = static_cast<uint8_t *>(heap_caps_malloc(kMp3In, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  if (!s_mIn) s_mIn = static_cast<uint8_t *>(heap_caps_malloc(kMp3In, MALLOC_CAP_SPIRAM));
  s_mPcm = static_cast<int16_t *>(heap_caps_malloc(1152 * 2 * sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  if (!s_hmp3 || !s_mIn || !s_mPcm) {
    mp3Close();
    return false;
  }
  s_mEnd = s_mi.audioStart + s_mi.audioBytes;
  s_mRate = s_mi.first.rate;
  if (startMs >= s_mi.durationMs) startMs = 0;
  mp3SeekTo(startMs ? oslogic::mp3SeekOffset(s_mi, startMs) : s_mi.audioStart, startMs);
  s_durMs = s_mi.durationMs;
  s_fmtRate = s_mRate;
  s_fmtBitrate = s_mi.avgBitrate;
  s_fmtCh = s_mi.first.channels;
  s_fmtBits = 16;
  s_fmtMp3 = true;
  s_fmtVbr = s_mi.vbr;
  s_fmtM4a = false;
  s_fmtCodec = (uint8_t)AudioService::Codec::Mp3;
  return true;
}

// ---------------------------------------------------------------- AAC: ADTS files and M4A (Helix AAC)
constexpr size_t kAacIn = 8 * 1024;
constexpr int kAacPcm = AAC_MAX_NSAMPS * 2 * 2; // 1024 frames, stereo, doubled by SBR
FILE *s_aac = nullptr;
HAACDecoder s_haac = nullptr;
bool s_aM4a = false;
oslogic::Mp4Samples s_aSmp;
uint32_t s_aSample = 0;       // M4A: next sample
uint8_t *s_aIn = nullptr;     // ADTS: input window; M4A: a window of the file
uint8_t *s_aPtr = nullptr;
int s_aLen = 0;
uint32_t s_aWinOff = 0, s_aWinLen = 0; // M4A: file range held in s_aIn
uint32_t s_aFilePos = 0, s_aStart = 0, s_aEnd = 0;
int16_t *s_aPcm = nullptr;
int s_aPcmN = 0, s_aPcmR = 0;
uint64_t s_aPlayed = 0;
uint32_t s_aBaseMs = 0;
uint32_t s_aRate = 44100;
uint32_t s_aDurMs = 0;
bool s_aDone = false;
bool s_aStream = false; // input comes from RadioStream (ADTS), not a file

void *psramAlloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); }
void psramFree(void *p) { heap_caps_free(p); }

void aacClose() {
  if (s_aac) {
    FsLock l;
    fclose(s_aac);
  }
  s_aac = nullptr;
  if (s_haac) AACFreeDecoder(s_haac);
  s_haac = nullptr;
  s_aSmp.release();
  if (s_aIn) heap_caps_free(s_aIn);
  if (s_aPcm) heap_caps_free(s_aPcm);
  s_aIn = nullptr;
  s_aPcm = nullptr;
  s_aStream = false;
}

void aacSeekTo(uint32_t ms) {
  if (s_aDurMs && ms >= s_aDurMs) ms = s_aDurMs - 1;
  if (s_aM4a) {
    s_aSample = s_aSmp.sampleForMs(ms);
    s_aWinLen = 0;
  } else {
    // ADTS: linear by byte offset, then the decoder finds the next sync word
    uint32_t span = s_aEnd - s_aStart;
    s_aFilePos = s_aStart + (s_aDurMs ? (uint32_t)((uint64_t)span * ms / s_aDurMs) : 0);
    s_aPtr = s_aIn;
    s_aLen = 0;
  }
  if (s_haac) AACFlushCodec(s_haac);
  s_aPcmN = s_aPcmR = 0;
  s_aPlayed = 0;
  s_aBaseMs = ms;
  s_posMs = ms;
  s_aDone = false;
  s_eq.reset();
}

bool aacFill() {
  if (!s_aStream && s_aFilePos >= s_aEnd) return false;
  if (s_aLen > 0 && s_aPtr != s_aIn) memmove(s_aIn, s_aPtr, (size_t)s_aLen);
  s_aPtr = s_aIn;
  size_t room = kAacIn - (size_t)s_aLen;
  if (s_aStream) {
    size_t got = room ? RadioStream::read(s_aIn + s_aLen, room) : 0;
    s_aLen += (int)got;
    return got > 0;
  }
  if (room > s_aEnd - s_aFilePos) room = s_aEnd - s_aFilePos;
  if (room == 0) return true;
  size_t got = fileReadAt(s_aac, s_aFilePos, s_aIn + s_aLen, room);
  if (got == 0) {
    s_aFilePos = s_aEnd;
    return false;
  }
  s_aLen += (int)got;
  s_aFilePos += (uint32_t)got;
  return true;
}

// M4A: points s_aPtr/s_aLen at the next sample's bytes (read in windows of the file).
bool m4aNextSample() {
  uint32_t off = 0, size = 0;
  if (!s_aSmp.sample(s_aSample, off, size) || size == 0 || size > kAacIn) return false;
  if (off < s_aWinOff || off + size > s_aWinOff + s_aWinLen) {
    size_t want = kAacIn;
    if (s_aEnd - off < want) want = s_aEnd > off ? s_aEnd - off : 0;
    if (want < size) return false;
    size_t got = fileReadAt(s_aac, off, s_aIn, want);
    if (got < size) return false;
    s_aWinOff = off;
    s_aWinLen = (uint32_t)got;
  }
  s_aPtr = s_aIn + (off - s_aWinOff);
  s_aLen = (int)size;
  ++s_aSample;
  return true;
}

// Takes the decoded frame into s_aPcm (stereo); false when it has no samples.
bool aacTakeFrame() {
  AACFrameInfo fi;
  AACGetLastFrameInfo(s_haac, &fi);
  int ch = fi.nChans > 0 ? fi.nChans : 1;
  int frames = fi.outputSamps / ch;
  if (frames <= 0 || ch > 2) return false;
  if (ch == 1)
    for (int i = frames - 1; i >= 0; --i) s_aPcm[i * 2] = s_aPcm[i * 2 + 1] = s_aPcm[i];
  if ((uint32_t)fi.sampRateOut != s_aRate && fi.sampRateOut > 0) {
    s_aRate = (uint32_t)fi.sampRateOut;
    AudioHal::setRate(s_aRate);
    eqForRate(s_aRate);
    s_fmtRate = s_aRate;
  }
  s_aPcmN = frames;
  s_aPcmR = 0;
  return true;
}

// Decodes the next frame; false at the end of the file.
bool aacNextFrame() {
  s_aPcmN = s_aPcmR = 0;
  int errors = 0;
  for (int guard = 0; guard < 64; ++guard) {
    if (s_aM4a) {
      if (!m4aNextSample()) return false;
      int err = AACDecode(s_haac, &s_aPtr, &s_aLen, s_aPcm);
      if (err == ERR_AAC_NONE && aacTakeFrame()) return true;
      if (++errors > 32) return false; // a damaged sample is skipped
      continue;
    }
    if (s_aLen < 2048) aacFill();
    if (s_aLen < 7) return false;
    int off = AACFindSyncWord(s_aPtr, s_aLen);
    if (off < 0) {
      s_aPtr += s_aLen - 1; // keep a possible first sync byte
      s_aLen = 1;
      if (!aacFill()) return false;
      continue;
    }
    s_aPtr += off;
    s_aLen -= off;
    int err = AACDecode(s_haac, &s_aPtr, &s_aLen, s_aPcm);
    if (err == ERR_AAC_NONE) {
      if (aacTakeFrame()) return true;
      continue;
    }
    if (err == ERR_AAC_INDATA_UNDERFLOW) {
      if (!aacFill()) return false;
      continue;
    }
    if (s_aLen > 0) { // damaged frame or false sync: step past it
      ++s_aPtr;
      --s_aLen;
    }
    if (++errors > 32) return false;
  }
  return true; // nothing decoded this round, try again next chunk
}

int renderAac(int16_t *buf, int frames) {
  int n = 0;
  while (n < frames) {
    if (s_aPcmR >= s_aPcmN) {
      if (!aacNextFrame()) {
        s_aDone = true;
        break;
      }
      if (s_aPcmN == 0) break;
    }
    int take = s_aPcmN - s_aPcmR;
    if (take > frames - n) take = frames - n;
    memcpy(buf + n * 2, s_aPcm + s_aPcmR * 2, (size_t)take * 4);
    s_aPcmR += take;
    n += take;
  }
  s_aPlayed += (uint64_t)n;
  s_posMs = s_aBaseMs + (uint32_t)(s_aPlayed * 1000 / (s_aRate ? s_aRate : 44100));
  return n;
}

// M4A decoder setup from the AudioSpecificConfig (raw blocks, no ADTS headers).
bool m4aConfigure(const oslogic::Mp4Info &mi) {
  static const int kRates[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
  if (!mi.aac || mi.ascLen < 2) return false;
  uint8_t objType = mi.asc[0] >> 3;
  if (objType != 2 && objType != 5 && objType != 29) return false; // LC, HE-AAC (SBR), HE-AAC v2 (core decoded)
  uint8_t sfi = (uint8_t)((mi.asc[0] & 7) << 1 | mi.asc[1] >> 7);
  uint8_t ch = (mi.asc[1] >> 3) & 0x0F;
  AACFrameInfo fi;
  memset(&fi, 0, sizeof(fi));
  fi.nChans = ch ? ch : mi.channels;
  fi.sampRateCore = sfi < 13 ? kRates[sfi] : (int)mi.rate;
  fi.profile = AAC_PROFILE_LC;
  if (fi.nChans < 1 || fi.nChans > 2 || !fi.sampRateCore) return false;
  return AACSetRawBlockParams(s_haac, 0, &fi) == ERR_AAC_NONE;
}

bool aacOpen(const char *path, uint32_t startMs) {
  uint32_t size = 0;
  {
    FsLock l;
    s_aac = fopen(path, "rb");
    if (s_aac && fseek(s_aac, 0, SEEK_END) == 0) size = (uint32_t)ftell(s_aac);
  }
  if (!s_aac) return false;
  s_aM4a = Storage::hasExt(path, "m4a");
  s_haac = AACInitDecoder();
  s_aIn = static_cast<uint8_t *>(heap_caps_malloc(kAacIn, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  if (!s_aIn) s_aIn = static_cast<uint8_t *>(heap_caps_malloc(kAacIn, MALLOC_CAP_SPIRAM));
  s_aPcm = static_cast<int16_t *>(heap_caps_malloc(kAacPcm * sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  if (!s_aPcm) s_aPcm = static_cast<int16_t *>(heap_caps_malloc(kAacPcm * sizeof(int16_t), MALLOC_CAP_SPIRAM));
  if (!s_haac || !s_aIn || !s_aPcm) {
    aacClose();
    return false;
  }
  uint32_t bitrate = 0;
  uint8_t channels = 0;
  s_aEnd = size;
  s_aWinOff = s_aWinLen = 0;
  if (s_aM4a) {
    oslogic::Mp4Info mi;
    if (!oslogic::probeMp4(fileReadAt, s_aac, size, mi) || !m4aConfigure(mi) ||
        !s_aSmp.load(fileReadAt, s_aac, size, psramAlloc, psramFree)) {
      aacClose();
      return false;
    }
    s_aDurMs = mi.durationMs;
    s_aRate = mi.rate;
    bitrate = mi.avgBitrate;
    channels = mi.channels;
  } else {
    oslogic::AdtsHeader h;
    uint32_t ms = 0;
    if (!oslogic::probeAdts(fileReadAt, s_aac, size, ms, bitrate, h)) {
      aacClose();
      return false;
    }
    uint8_t id3[10];
    s_aStart = 0;
    if (fileReadAt(s_aac, 0, id3, sizeof(id3)) == sizeof(id3) && !memcmp(id3, "ID3", 3))
      s_aStart = 10 + ((uint32_t)(id3[6] & 0x7F) << 21 | (uint32_t)(id3[7] & 0x7F) << 14 |
                       (uint32_t)(id3[8] & 0x7F) << 7 | (uint32_t)(id3[9] & 0x7F));
    s_aDurMs = ms;
    s_aRate = h.rate;
    channels = h.channels;
  }
  if (startMs >= s_aDurMs) startMs = 0;
  s_aFilePos = s_aStart;
  s_aSample = 0;
  s_aPtr = s_aIn;
  s_aLen = 0;
  aacSeekTo(startMs);
  s_durMs = s_aDurMs;
  s_fmtRate = s_aRate;
  s_fmtBitrate = bitrate;
  s_fmtCh = channels;
  s_fmtBits = 16;
  s_fmtMp3 = false;
  s_fmtVbr = false;
  s_fmtM4a = s_aM4a;
  s_fmtCodec = (uint8_t)AudioService::Codec::Aac;
  return true;
}

// ---------------------------------------------------------------- internet radio (RadioStream ring)
bool s_sMp3 = true; // which decoder the stream uses

bool streamOpen() {
  AudioService::Codec codec = RadioStream::codec();
  s_sMp3 = codec == AudioService::Codec::Mp3;
  if (codec != AudioService::Codec::Mp3 && codec != AudioService::Codec::Aac) return false;
  if (s_sMp3) {
    s_hmp3 = MP3InitDecoder();
    s_mIn = static_cast<uint8_t *>(heap_caps_malloc(kMp3In, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if (!s_mIn) s_mIn = static_cast<uint8_t *>(heap_caps_malloc(kMp3In, MALLOC_CAP_SPIRAM));
    s_mPcm = static_cast<int16_t *>(heap_caps_malloc(1152 * 2 * sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if (!s_hmp3 || !s_mIn || !s_mPcm) {
      mp3Close();
      return false;
    }
    s_mStream = true;
    s_mEnd = UINT32_MAX;
    s_mRate = 44100;
    mp3SeekTo(0, 0);
  } else {
    s_haac = AACInitDecoder();
    s_aIn = static_cast<uint8_t *>(heap_caps_malloc(kAacIn, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if (!s_aIn) s_aIn = static_cast<uint8_t *>(heap_caps_malloc(kAacIn, MALLOC_CAP_SPIRAM));
    s_aPcm = static_cast<int16_t *>(heap_caps_malloc(kAacPcm * sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if (!s_aPcm) s_aPcm = static_cast<int16_t *>(heap_caps_malloc(kAacPcm * sizeof(int16_t), MALLOC_CAP_SPIRAM));
    if (!s_haac || !s_aIn || !s_aPcm) {
      aacClose();
      return false;
    }
    s_aStream = true;
    s_aM4a = false;
    s_aStart = s_aFilePos = 0;
    s_aEnd = UINT32_MAX;
    s_aDurMs = 0;
    s_aRate = 44100;
    s_aPtr = s_aIn;
    s_aLen = 0;
    s_aPcmN = s_aPcmR = 0;
    s_aPlayed = 0;
    s_aBaseMs = 0;
    s_aDone = false;
  }
  s_durMs = 0;
  s_posMs = 0;
  s_fmtRate = 0; // known after the first frame
  s_fmtBitrate = RadioStream::bitrate();
  s_fmtCh = 0;
  s_fmtBits = 16;
  s_fmtMp3 = s_sMp3;
  s_fmtVbr = false;
  s_fmtM4a = false;
  s_fmtCodec = (uint8_t)codec;
  s_eq.reset();
  return true;
}

int renderStream(int16_t *buf, int frames) {
  int n = s_sMp3 ? renderMp3(buf, frames) : renderAac(buf, frames);
  s_mDone = s_aDone = false; // a live stream has no end: an empty buffer plays as silence
  if (n > 0 && !s_fmtCh) s_fmtCh = 2;
  return n;
}

void wavSeekBytes(uint32_t off) {
  if (!s_wav) return;
  uint32_t frameBytes = (uint32_t)(s_wi.bits / 8) * s_wi.channels;
  off -= off % frameBytes;
  if (off > s_wi.dataBytes) off = s_wi.dataBytes;
  {
    FsLock l;
    fseek(s_wav, (long)(s_wi.dataOffset + off), SEEK_SET);
  }
  s_wavRead = s_wavPlayed = off;
  s_ringR = s_ringW = s_ringFill = 0;
}

// ---------------------------------------------------------------- chiptune
struct ChipVoice {
  uint32_t phase = 0, inc = 0;
  uint8_t note = 0;
  uint32_t left = 0, len = 0;
};
ChipVoice s_cv[4];
uint16_t s_lfsr = 0xACE1;
uint32_t s_rowSamples = 0, s_rowLeft = 0;
int s_row = 0;
uint8_t s_track = 0;
ChipPattern s_pat = {};
bool s_patLoop = true;
bool s_patDone = false;

struct Song {
  const char *name;
  uint8_t bpm;
  uint8_t root;   // MIDI root of the key
  int8_t prog[8]; // scale degree (0..6) per bar
  uint8_t bars;
  uint8_t style;  // 0 bright, 1 march, 2 swing, 3 calm
  uint32_t seed;
};
// Original compositions: generated deterministically from these progressions
const Song kSongs[] = {
    {"Copper Sunrise", 132, 60, {0, 4, 5, 3, 0, 4, 3, 4}, 8, 0, 0x1F2E3D4Cu},
    {"Night Market", 112, 57, {0, 5, 3, 4, 0, 5, 1, 4}, 8, 1, 0x5A5A1234u},
    {"Paper Lanterns", 96, 62, {0, 3, 4, 0, 5, 3, 4, 4}, 8, 3, 0x0BADBEEFu},
    {"Pixel Harbor", 150, 64, {0, 0, 3, 4, 5, 3, 1, 4}, 8, 2, 0x13579BDFu},
};
constexpr int kSongCount = (int)(sizeof(kSongs) / sizeof(kSongs[0]));
const int kMajor[7] = {0, 2, 4, 5, 7, 9, 11};

uint32_t midiInc(uint8_t note, uint32_t rate) {
  if (!note) return 0;
  double f = 440.0 * pow(2.0, (note - 69) / 12.0);
  return (uint32_t)(f * 4294967296.0 / rate);
}

uint8_t degreeNote(uint8_t root, int degree, int octave) {
  int d = ((degree % 7) + 7) % 7;
  int o = octave + (degree < 0 ? -1 : degree / 7);
  return (uint8_t)(root + kMajor[d] + 12 * o);
}

// deterministic per-song note generator for row r (16 rows per bar)
void songRow(const Song &s, int r, uint8_t out[4]) {
  int bar = (r / 16) % s.bars;
  int step = r % 16;
  int chord = s.prog[bar];
  uint32_t h = s.seed ^ ((uint32_t)bar * 2654435761u) ^ ((uint32_t)step * 40503u);
  h ^= h >> 13;
  h *= 0x5bd1e995u;
  h ^= h >> 15;
  static const uint8_t kRhythm[4][16] = {{1, 0, 1, 0, 1, 1, 0, 1, 1, 0, 1, 0, 1, 1, 1, 0},
                                         {1, 0, 0, 1, 1, 0, 1, 0, 1, 0, 0, 1, 1, 0, 1, 0},
                                         {1, 0, 1, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 0},
                                         {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 0}};
  uint8_t mel = 0;
  if (kRhythm[s.style][step]) {
    static const int kChordTone[3] = {0, 2, 4};
    int deg = (step % 4 == 0) ? chord + kChordTone[(h >> 3) % 3] : chord + (int)((h >> 5) % 6) - 1;
    mel = degreeNote(s.root, deg, 1);
  }
  out[0] = mel;
  static const int kArp[4] = {0, 2, 4, 2};
  out[1] = (s.style == 3 && (step % 2)) ? 0 : degreeNote(s.root, chord + kArp[step % 4], 0);
  out[2] = (step % 4 == 0) ? degreeNote(s.root, chord, -1) : (step % 4 == 2 ? degreeNote(s.root, chord + 4, -1) : 0);
  uint8_t dr = 0;
  if (step == 0 || step == 8 || (s.style == 1 && step == 10)) dr = 1; // kick
  else if (step == 4 || step == 12) dr = 2;                            // snare
  else if (s.style != 3 && step % 2 == 0) dr = 3;                      // hat
  out[3] = dr;
}

void chipStartRow() {
  uint32_t rate = AudioHal::rate();
  uint8_t notes[4];
  if (s_main == Main::Chip) {
    songRow(kSongs[s_track], s_row, notes);
    int total = kSongs[s_track].bars * 16;
    if (++s_row >= total) s_row = 0;
  } else {
    for (int v = 0; v < 4; ++v) notes[v] = s_pat.notes[v][s_row];
    s_patStep = (int8_t)s_row;
    if (++s_row >= 16) {
      s_row = 0;
      if (!s_patLoop) s_patDone = true;
    }
  }
  for (int v = 0; v < 3; ++v) {
    if (notes[v]) {
      s_cv[v].note = notes[v];
      s_cv[v].inc = midiInc(notes[v], rate);
      s_cv[v].len = s_cv[v].left = s_rowSamples * (v == 2 ? 2u : 1u) * 9 / 10;
    }
  }
  if (notes[3]) {
    uint8_t kind = s_main == Main::Chip ? notes[3] : 2; // user pattern noise = snare
    s_cv[3].note = kind;
    s_cv[3].len = s_cv[3].left = rate / (kind == 1 ? 12 : (kind == 2 ? 10 : 40));
  }
}

int renderChip(int16_t *buf, int frames) {
  for (int i = 0; i < frames; ++i) {
    if (s_rowLeft == 0) {
      if (s_patDone) return i;
      chipStartRow();
      s_rowLeft = s_rowSamples;
    }
    --s_rowLeft;
    int32_t mix = 0;
    // pulse 1 (12.5% duty melody), pulse 2 (50%), triangle bass
    for (int v = 0; v < 3; ++v) {
      ChipVoice &c = s_cv[v];
      if (!c.left) continue;
      c.phase += c.inc;
      int32_t s;
      if (v == 0) {
        s = (c.phase >> 29) == 0 ? 5000 : -1200;
      } else if (v == 1) {
        s = (c.phase & 0x80000000u) ? 2200 : -2200;
      } else {
        uint32_t p = c.phase >> 16;
        s = (int32_t)(p < 32768 ? p : 65535 - p) / 3 - 5461;
      }
      if (c.left < 64) s = s * (int32_t)c.left / 64;
      mix += s;
      --c.left;
    }
    ChipVoice &nz = s_cv[3];
    if (nz.left) {
      if (nz.note == 3 || (i & 1) == 0) {
        uint16_t bit = (uint16_t)((s_lfsr ^ (s_lfsr >> 1)) & 1);
        s_lfsr = (uint16_t)((s_lfsr >> 1) | (bit << 14));
      }
      int32_t amp = nz.note == 1 ? 5200 : (nz.note == 2 ? 3800 : 1600);
      int32_t s = (s_lfsr & 1) ? amp : -amp;
      s = s * (int32_t)nz.left / (int32_t)(nz.len ? nz.len : 1);
      mix += s;
      --nz.left;
    }
    buf[i * 2] = buf[i * 2 + 1] = clamp16(mix);
  }
  return frames;
}

void chipBegin(uint8_t bpm) {
  uint32_t rate = AudioHal::rate();
  s_rowSamples = rate * 60 / (bpm ? bpm : 120) / 4;
  s_rowLeft = 0;
  s_row = 0;
  s_patDone = false;
  for (auto &v : s_cv) v = ChipVoice();
}

// ---------------------------------------------------------------- recorder
FILE *s_rec = nullptr;
uint32_t s_recBytes = 0;
char s_recPath[128];

void writeWavHeader(FILE *f, uint32_t rate, uint32_t dataBytes) {
  uint8_t h[44];
  auto u32 = [&](int o, uint32_t v) {
    h[o] = (uint8_t)v;
    h[o + 1] = (uint8_t)(v >> 8);
    h[o + 2] = (uint8_t)(v >> 16);
    h[o + 3] = (uint8_t)(v >> 24);
  };
  auto u16 = [&](int o, uint16_t v) {
    h[o] = (uint8_t)v;
    h[o + 1] = (uint8_t)(v >> 8);
  };
  memcpy(h, "RIFF", 4);
  u32(4, 36 + dataBytes);
  memcpy(h + 8, "WAVEfmt ", 8);
  u32(16, 16);
  u16(20, 1);
  u16(22, 1);
  u32(24, rate);
  u32(28, rate * 2);
  u16(32, 2);
  u16(34, 16);
  memcpy(h + 36, "data", 4);
  u32(40, dataBytes);
  fseek(f, 0, SEEK_SET);
  fwrite(h, 1, 44, f);
}

uint8_t levelOf(const int16_t *buf, int frames) {
  if (frames <= 0) return 0;
  uint64_t acc = 0;
  for (int i = 0; i < frames; ++i) {
    int32_t s = (buf[i * 2] + buf[i * 2 + 1]) / 2;
    acc += (uint64_t)((int64_t)s * s);
  }
  double rms = sqrt((double)acc / frames);
  if (rms < 1) return 0;
  double db = 20.0 * log10(rms / 32768.0);
  int v = (int)((db + 60.0) * 100.0 / 60.0);
  return (uint8_t)(v < 0 ? 0 : (v > 100 ? 100 : v));
}

void stopRecordInternal(bool notify) {
  if (!s_rec) return;
  {
    FsLock l;
    writeWavHeader(s_rec, 16000, s_recBytes);
    fclose(s_rec);
  }
  s_rec = nullptr;
  SystemState::update([](SystemStateData &d) { d.recording = false; });
  if (notify) {
    UiEvent ev;
    ev.type = EventType::RecordDone;
    ev.i0 = (int32_t)s_recMs;
    ev.payload = EventBus::dupString(s_recPath);
    EventBus::postUi(ev, 20);
  }
}

// ---------------------------------------------------------------- intercom
constexpr int kJitter = 8;
uint8_t s_jb[kJitter][160];
int s_jbR = 0, s_jbW = 0, s_jbCount = 0;
bool s_jbStarted = false;
bool s_talking = false;

void jbReset() {
  s_jbR = s_jbW = s_jbCount = 0;
  s_jbStarted = false;
}

// ---------------------------------------------------------------- SIP calls
// 16 kHz full duplex. Downlink: SipService jitter buffer (8 kHz) -> 2x up ->
// speaker. Uplink: mic -> esp-sr AEC (reference = what the speaker plays) ->
// 2x down -> SipService RTP. The AEC works in its own chunk size, so mic,
// reference and output go through small FIFOs (output pre-filled by one
// chunk so a 320-sample frame is always available).
constexpr int kAecFifo = 2048;
struct SipAudio {
  aec_handle_t *aec = nullptr;
  bool aecTried = false;
  int chunk = 0;
  int16_t *aecIn = nullptr, *aecRef = nullptr, *aecOut = nullptr; // aligned, chunk samples
  int16_t *mic = nullptr, *ref = nullptr, *out = nullptr;         // FIFOs, kAecFifo samples
  int micN = 0, refN = 0, outN = 0;
  int16_t net[160];
  int16_t wide[kSipFrame];
  bool pending = false; // a downlink frame was written: run the uplink half
};
SipAudio s_sip;
oslogic::Upsampler2x s_up;
oslogic::Downsampler2x s_down;

void sipAecInit() {
  if (s_sip.aecTried) return;
  s_sip.aecTried = true;
  s_sip.mic = static_cast<int16_t *>(heap_caps_malloc(kAecFifo * 2, MALLOC_CAP_SPIRAM));
  s_sip.ref = static_cast<int16_t *>(heap_caps_malloc(kAecFifo * 2, MALLOC_CAP_SPIRAM));
  s_sip.out = static_cast<int16_t *>(heap_caps_malloc(kAecFifo * 2, MALLOC_CAP_SPIRAM));
  if (!s_sip.mic || !s_sip.ref || !s_sip.out) return;
  s_sip.aec = aec_create(16000, 4, 1, AEC_MODE_VOIP_LOW_COST);
  if (!s_sip.aec) {
    Log::printf("audio: echo canceller unavailable, SIP calls run without it\n");
    return;
  }
  s_sip.chunk = aec_get_chunksize(s_sip.aec);
  if (s_sip.chunk <= 0 || s_sip.chunk > 512) {
    aec_destroy(s_sip.aec);
    s_sip.aec = nullptr;
    return;
  }
  size_t bytes = (size_t)s_sip.chunk * sizeof(int16_t);
  s_sip.aecIn = static_cast<int16_t *>(heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_SPIRAM));
  s_sip.aecRef = static_cast<int16_t *>(heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_SPIRAM));
  s_sip.aecOut = static_cast<int16_t *>(heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_SPIRAM));
  if (!s_sip.aecIn || !s_sip.aecRef || !s_sip.aecOut) {
    aec_destroy(s_sip.aec);
    s_sip.aec = nullptr;
    return;
  }
  Log::printf("audio: echo canceller ready (%d-sample chunks)\n", s_sip.chunk);
}

void sipReset() {
  s_up.reset();
  s_down.reset();
  s_sip.micN = s_sip.refN = 0;
  s_sip.outN = 0;
  if (s_sip.aec && s_sip.out) { // one chunk of silence keeps the output FIFO ahead
    memset(s_sip.out, 0, (size_t)s_sip.chunk * sizeof(int16_t));
    s_sip.outN = s_sip.chunk;
  }
  s_sip.pending = false;
}

void fifoPush(int16_t *fifo, int &n, const int16_t *src, int count) {
  if (n + count > kAecFifo) n = 0; // cannot happen at steady state; drop rather than overflow
  memcpy(fifo + n, src, (size_t)count * sizeof(int16_t));
  n += count;
}

void fifoPop(int16_t *fifo, int &n, int16_t *dst, int count) {
  memcpy(dst, fifo, (size_t)count * sizeof(int16_t));
  memmove(fifo, fifo + count, (size_t)(n - count) * sizeof(int16_t));
  n -= count;
}

// downlink half: read the mic frame and play the next network frame
void renderSip(bool &needOut) {
  size_t got = AudioHal::readFrames(s_in, kSipFrame);
  s_inLevel = levelOf(s_in, (int)got);
  for (int i = 0; i < kSipFrame; ++i)
    s_sip.wide[i] = i < (int)got ? (int16_t)((s_in[i * 2] + s_in[i * 2 + 1]) / 2) : (int16_t)0;
  SipService::mediaPull(s_sip.net);
  static int16_t spk[kSipFrame];
  s_up.process(s_sip.net, 160, spk);
  for (int i = 0; i < kSipFrame; ++i) s_frame[i * 2] = s_frame[i * 2 + 1] = spk[i];
  needOut = true;
  s_sip.pending = true;
}

// uplink half, after the fx layer was mixed in: s_frame is exactly what the
// speaker plays, so it is the echo reference
void sipUplink() {
  s_sip.pending = false;
  static int16_t clean[kSipFrame];
  if (s_sip.aec) {
    static int16_t ref[kSipFrame];
    for (int i = 0; i < kSipFrame; ++i) ref[i] = s_frame[i * 2];
    fifoPush(s_sip.mic, s_sip.micN, s_sip.wide, kSipFrame);
    fifoPush(s_sip.ref, s_sip.refN, ref, kSipFrame);
    while (s_sip.micN >= s_sip.chunk && s_sip.refN >= s_sip.chunk) {
      fifoPop(s_sip.mic, s_sip.micN, s_sip.aecIn, s_sip.chunk);
      fifoPop(s_sip.ref, s_sip.refN, s_sip.aecRef, s_sip.chunk);
      aec_process(s_sip.aec, s_sip.aecIn, s_sip.aecRef, s_sip.aecOut);
      fifoPush(s_sip.out, s_sip.outN, s_sip.aecOut, s_sip.chunk);
    }
    if (s_sip.outN >= kSipFrame) fifoPop(s_sip.out, s_sip.outN, clean, kSipFrame);
    else memset(clean, 0, sizeof(clean));
  } else {
    memcpy(clean, s_sip.wide, sizeof(clean));
  }
  static int16_t narrow[160];
  s_down.process(clean, kSipFrame, narrow);
  SipService::mediaPush(narrow);
}

// ---------------------------------------------------------------- command handling
void setMain(Main m) {
  if (s_main == Main::Wav && m != Main::Wav) wavClose();
  if (s_main == Main::Mp3 && m != Main::Mp3) mp3Close();
  if (s_main == Main::Aac && m != Main::Aac) aacClose();
  if (s_main == Main::Stream && m != Main::Stream) {
    mp3Close();
    aacClose();
  }
  s_streaming = m == Main::Stream;
  if (s_main == Main::Record && m != Main::Record) stopRecordInternal(true);
  s_main = m;
  s_paused = false;
  bool music = (m == Main::Wav || m == Main::Chip || m == Main::Pattern || m == Main::Mp3 || m == Main::Aac ||
                m == Main::Stream);
  if (m != Main::Wav && m != Main::Mp3 && m != Main::Aac && m != Main::Stream) {
    s_fmtRate = 0;
    s_fmtBitrate = 0;
    s_fmtCh = 0;
    s_fmtBits = 0;
    s_fmtMp3 = false;
    s_fmtVbr = false;
    s_fmtM4a = false;
    s_fmtCodec = 0;
  }
  SystemState::update([music](SystemStateData &d) { d.musicPlaying = music; });
  if (m == Main::None) {
    s_posMs = 0;
    s_patStep = -1;
    s_inLevel = 0;
  }
}

void postState(AudioPlayState st) {
  s_state = st;
  EventBus::postUi(EventType::AudioState, (int32_t)st, s_track);
}

uint8_t targetDac() { return s_alarmLevel ? s_alarmVolume : s_volume; }

void handle(AudioCmd &c) {
  switch (c.op) {
  case AudioOp::Tone:
    fxPush(Note{c.freq, 0, c.ms, c.vol, c.u8});
    break;
  case AudioOp::Dtmf: {
    uint16_t lo, hi;
    dtmfPair((char)c.u8, lo, hi);
    if (lo) fxPush(Note{lo, hi, c.ms, 90, 0});
    break;
  }
  case AudioOp::Sequence:
    pushSequence((SoundId)c.u8);
    break;
  case AudioOp::LoopSequence:
    s_fxCount = 0;
    s_haveNote = false;
    s_fxLoop = true;
    s_loopId = (SoundId)c.u8;
    s_alarmLevel = true;
    break;
  case AudioOp::PlayWav: {
    setMain(Main::None);
    const char *path = static_cast<const char *>(c.ptr);
    AudioService::WavInfo wi = {};
    if (path && s_ring && AudioService::probeWav(path, wi)) {
      FsLock l;
      s_wav = fopen(path, "rb");
    }
    if (!s_wav) {
      postState(AudioPlayState::Error);
      break;
    }
    s_wi = wi;
    s_ringR = s_ringW = s_ringFill = 0;
    {
      FsLock l;
      fseek(s_wav, (long)s_wi.dataOffset, SEEK_SET);
    }
    s_wavRead = s_wavPlayed = 0;
    if (c.i > 0) wavSeekBytes((uint32_t)c.i);
    uint32_t frameBytes = (uint32_t)(s_wi.bits / 8) * s_wi.channels;
    s_durMs = (uint32_t)((uint64_t)s_wi.dataBytes * 1000 / (s_wi.rate * frameBytes));
    AudioHal::setRate(s_wi.rate);
    setMain(Main::Wav);
    eqForRate(s_wi.rate);
    s_eq.reset();
    s_fmtRate = s_wi.rate;
    s_fmtCh = (uint8_t)s_wi.channels;
    s_fmtBits = (uint8_t)s_wi.bits;
    s_fmtBitrate = s_wi.rate * s_wi.channels * s_wi.bits;
    s_fmtMp3 = s_fmtVbr = s_fmtM4a = false;
    s_fmtCodec = (uint8_t)AudioService::Codec::Wav;
    postState(AudioPlayState::Playing);
    break;
  }
  case AudioOp::PlayMp3: {
    setMain(Main::None);
    const char *path = static_cast<const char *>(c.ptr);
    if (!path || !mp3Open(path, c.i > 0 ? (uint32_t)c.i : 0)) {
      postState(AudioPlayState::Error);
      break;
    }
    AudioHal::setRate(s_mRate);
    eqForRate(s_mRate);
    s_main = Main::Mp3; // setMain would reset the format fields set by mp3Open
    s_paused = false;
    SystemState::update([](SystemStateData &d) { d.musicPlaying = true; });
    postState(AudioPlayState::Playing);
    break;
  }
  case AudioOp::PlayAac: {
    setMain(Main::None);
    const char *path = static_cast<const char *>(c.ptr);
    if (!path || !aacOpen(path, c.i > 0 ? (uint32_t)c.i : 0)) {
      postState(AudioPlayState::Error);
      break;
    }
    AudioHal::setRate(s_aRate);
    eqForRate(s_aRate);
    s_main = Main::Aac; // setMain would reset the format fields set by aacOpen
    s_paused = false;
    SystemState::update([](SystemStateData &d) { d.musicPlaying = true; });
    postState(AudioPlayState::Playing);
    break;
  }
  case AudioOp::PlayStream: {
    setMain(Main::None);
    if (!streamOpen()) {
      postState(AudioPlayState::Error);
      break;
    }
    AudioHal::setRate(44100);
    eqForRate(44100);
    s_main = Main::Stream; // setMain would reset the format fields set by streamOpen
    s_streaming = true;
    s_paused = false;
    SystemState::update([](SystemStateData &d) { d.musicPlaying = true; });
    postState(AudioPlayState::Playing);
    break;
  }
  case AudioOp::SetEq:
    if (c.ptr) {
      memcpy(&s_eqSet, c.ptr, sizeof(s_eqSet));
      oslogic::eqSanitize(s_eqSet);
      eqForRate(s_eqRate ? s_eqRate : 44100);
    }
    break;
  case AudioOp::SeekMs:
    if (s_main == Main::Mp3) {
      uint32_t ms = c.i > 0 ? (uint32_t)c.i : 0;
      if (ms >= s_mi.durationMs) ms = s_mi.durationMs ? s_mi.durationMs - 1 : 0;
      mp3SeekTo(oslogic::mp3SeekOffset(s_mi, ms), ms);
    } else if (s_main == Main::Aac) {
      aacSeekTo(c.i > 0 ? (uint32_t)c.i : 0);
    } else if (s_main == Main::Wav && s_durMs) {
      uint32_t ms = c.i > 0 ? (uint32_t)c.i : 0;
      wavSeekBytes((uint32_t)((uint64_t)s_wi.dataBytes * ms / s_durMs));
      s_eq.reset();
    }
    break;
  case AudioOp::Chiptune:
    setMain(Main::None);
    AudioHal::setRate(kChipRate);
    s_track = (uint8_t)(c.u8 % kSongCount);
    chipBegin(kSongs[s_track].bpm);
    s_durMs = (uint32_t)kSongs[s_track].bars * 16 * 60000u / kSongs[s_track].bpm / 4;
    setMain(Main::Chip);
    postState(AudioPlayState::Playing);
    break;
  case AudioOp::PlayPattern: {
    setMain(Main::None);
    const ChipPattern *p = static_cast<const ChipPattern *>(c.ptr);
    if (p) s_pat = *p;
    s_patLoop = c.i != 0;
    AudioHal::setRate(kChipRate);
    chipBegin(s_pat.bpm);
    s_durMs = 16u * 60000u / (s_pat.bpm ? s_pat.bpm : 120) / 4;
    setMain(Main::Pattern);
    postState(AudioPlayState::Playing);
    break;
  }
  case AudioOp::Record: {
    setMain(Main::None);
    const char *path = static_cast<const char *>(c.ptr);
    AudioHal::setRate(16000);
    {
      FsLock l;
      s_rec = path ? fopen(path, "w+b") : nullptr;
      if (s_rec) writeWavHeader(s_rec, 16000, 0);
    }
    if (!s_rec) {
      postState(AudioPlayState::Error);
      break;
    }
    strlcpy(s_recPath, path, sizeof(s_recPath));
    s_recBytes = 0;
    s_recMs = 0;
    SystemState::update([](SystemStateData &d) { d.recording = true; });
    setMain(Main::Record);
    postState(AudioPlayState::Recording);
    break;
  }
  case AudioOp::StopRecord:
    if (s_main == Main::Record) {
      setMain(Main::None);
      postState(AudioPlayState::Idle);
    }
    break;
  case AudioOp::SetVolume:
    s_volume = c.u8;
    if (s_ampOn && !s_alarmLevel) {
      Es8311::setVolume(s_volume);
      s_dacNow = s_volume;
    }
    break;
  case AudioOp::Stop:
    s_fxCount = 0;
    s_haveNote = false;
    s_fxLoop = false;
    s_alarmLevel = false;
    if (s_main != Main::Call && s_main != Main::Sip && s_main != Main::Monitor && s_main != Main::Record &&
        s_main != Main::None) {
      setMain(Main::None);
      postState(AudioPlayState::Idle);
    }
    break;
  case AudioOp::Pause:
    if (s_main == Main::Wav || s_main == Main::Chip || s_main == Main::Pattern || s_main == Main::Mp3 ||
        s_main == Main::Aac || s_main == Main::Stream) {
      s_paused = true;
      postState(AudioPlayState::Paused);
    }
    break;
  case AudioOp::Resume:
    if (s_paused) {
      s_paused = false;
      postState(AudioPlayState::Playing);
    }
    break;
  case AudioOp::SeekPct:
    if (s_main == Main::Wav) wavSeekBytes((uint32_t)((uint64_t)s_wi.dataBytes * c.u8 / 100));
    if (s_main == Main::Mp3) {
      uint32_t ms = (uint32_t)((uint64_t)s_mi.durationMs * c.u8 / 100);
      if (ms >= s_mi.durationMs) ms = s_mi.durationMs ? s_mi.durationMs - 1 : 0;
      mp3SeekTo(oslogic::mp3SeekOffset(s_mi, ms), ms);
    }
    if (s_main == Main::Aac) aacSeekTo((uint32_t)((uint64_t)s_aDurMs * c.u8 / 100));
    s_eq.reset();
    break;
  case AudioOp::MicMonitor:
    if (c.u8) {
      if (s_main == Main::None) {
        AudioHal::setRate(16000);
        setMain(Main::Monitor);
      }
    } else if (s_main == Main::Monitor) {
      setMain(Main::None);
    }
    break;
  case AudioOp::CallStart:
    setMain(Main::None);
    AudioHal::setRate(kCallRate);
    jbReset();
    s_talking = false;
    setMain(Main::Call);
    postState(AudioPlayState::InCall);
    break;
  case AudioOp::CallTalk:
    s_talking = c.u8 != 0;
    jbReset();
    break;
  case AudioOp::CallFrame:
    if (s_main == Main::Call && c.ptr) {
      if (s_jbCount == kJitter) {
        s_jbR = (s_jbR + 1) % kJitter;
        --s_jbCount;
      }
      memcpy(s_jb[s_jbW], c.ptr, 160);
      s_jbW = (s_jbW + 1) % kJitter;
      ++s_jbCount;
    }
    break;
  case AudioOp::CallEnd:
    if (s_main == Main::Call) {
      setMain(Main::None);
      postState(AudioPlayState::Idle);
    }
    break;
  case AudioOp::SipStart:
    setMain(Main::None);
    AudioHal::setRate(16000);
    sipAecInit();
    sipReset();
    setMain(Main::Sip);
    postState(AudioPlayState::InCall);
    break;
  case AudioOp::SipEnd:
    if (s_main == Main::Sip) {
      setMain(Main::None);
      postState(AudioPlayState::Idle);
    }
    break;
  }
  if (c.ptr) heap_caps_free(c.ptr);
  c.ptr = nullptr;
}

bool send(AudioCmd &c) {
  if (xQueueSend(EventBus::audioQueue(), &c, pdMS_TO_TICKS(10)) == pdTRUE) return true;
  if (c.ptr) heap_caps_free(c.ptr);
  return false;
}

AudioCmd cmd(AudioOp op) {
  AudioCmd c = {};
  c.op = op;
  return c;
}

bool isActive() { return fxActive() || (s_main != Main::None && !s_paused); }

void renderCall(bool &needOut) {
  if (s_talking) {
    size_t got = AudioHal::readFrames(s_in, 160);
    s_inLevel = levelOf(s_in, (int)got);
    uint8_t *enc = static_cast<uint8_t *>(EventBus::alloc(160));
    if (!enc) return;
    for (int i = 0; i < 160; ++i)
      enc[i] = oslogic::mulawEncode(i < (int)got ? (int16_t)((s_in[i * 2] + s_in[i * 2 + 1]) / 2) : (int16_t)0);
    ChatService::sendAudioFrame(enc); // takes ownership
    return;
  }
  needOut = true;
  if (!s_jbStarted && s_jbCount >= 3) s_jbStarted = true;
  if (s_jbStarted && s_jbCount > 0) {
    for (int i = 0; i < 160; ++i) {
      int16_t v = oslogic::mulawDecode(s_jb[s_jbR][i]);
      s_frame[i * 2] = s_frame[i * 2 + 1] = v;
    }
    s_jbR = (s_jbR + 1) % kJitter;
    --s_jbCount;
  } else if (s_jbStarted) {
    s_jbStarted = false; // underrun: re-buffer 3 frames
  }
}

void renderInput() {
  size_t got = AudioHal::readFrames(s_in, kChunk);
  s_inLevel = levelOf(s_in, (int)got);
  if (s_main != Main::Record || !s_rec || !got) return;
  for (size_t i = 0; i < got; ++i) s_mono[i] = (int16_t)((s_in[i * 2] + s_in[i * 2 + 1]) / 2);
  size_t wrote;
  {
    FsLock l;
    fseek(s_rec, 0, SEEK_END);
    wrote = fwrite(s_mono, 2, got, s_rec);
  }
  if (wrote != got) {
    setMain(Main::None);
    EventBus::toast(ToastKind::Error, "Recording stopped: storage full");
    postState(AudioPlayState::Idle);
    return;
  }
  s_recBytes += (uint32_t)got * 2;
  s_recMs = s_recBytes / 32;
}
} // namespace

namespace AudioService {

void begin(uint8_t volume) {
  for (int i = 0; i < 256; ++i) s_sine[i] = (int16_t)(32767.0 * sin(2.0 * M_PI * i / 256.0));
  s_volume = volume;
  s_alarmVolume = Settings::get().alarmvol;
  s_ring = static_cast<uint8_t *>(heap_caps_malloc(kRing, MALLOC_CAP_SPIRAM));
  s_eqSet = savedEq();
  eqForRate(44100);
  AudioHal::begin(kToneRate);
}

void task(void *) {
  for (;;) {
    TickType_t wait = isActive() ? 0 : pdMS_TO_TICKS(100);
    AudioCmd c;
    while (xQueueReceive(EventBus::audioQueue(), &c, wait) == pdTRUE) {
      handle(c);
      wait = 0;
    }
    uint32_t now = millis();
    if (!isActive()) {
      s_outLevel = 0;
      if (s_ampOn && now - s_lastActiveMs > 2000) shutdownOutput();
      if (!s_ampOn && AudioHal::rate() != kToneRate) AudioHal::setRate(kToneRate);
      continue;
    }
    s_lastActiveMs = now;
    memset(s_frame, 0, sizeof(s_frame));
    int frames = kChunk;
    bool needOut = fxActive();
    switch (s_main) {
    case Main::Wav:
      if (!s_paused) {
        needOut = true;
        int n = renderWav(s_frame, kChunk);
        if (n > 0) s_eq.process(s_frame, n);
        feedSpectrum(s_frame, n, s_wi.rate);
        if (n == 0 && s_wavRead >= s_wi.dataBytes) {
          setMain(Main::None);
          postState(AudioPlayState::Finished);
        }
      }
      break;
    case Main::Mp3:
      if (!s_paused) {
        needOut = true;
        int n = renderMp3(s_frame, kChunk);
        if (n > 0) s_eq.process(s_frame, n);
        feedSpectrum(s_frame, n, s_mRate);
        if (n == 0 && s_mDone) {
          setMain(Main::None);
          postState(AudioPlayState::Finished);
        }
      }
      break;
    case Main::Aac:
      if (!s_paused) {
        needOut = true;
        int n = renderAac(s_frame, kChunk);
        if (n > 0) s_eq.process(s_frame, n);
        feedSpectrum(s_frame, n, s_aRate);
        if (n == 0 && s_aDone) {
          setMain(Main::None);
          postState(AudioPlayState::Finished);
        }
      }
      break;
    case Main::Stream:
      if (!s_paused) {
        needOut = true;
        int n = renderStream(s_frame, kChunk);
        if (n > 0) s_eq.process(s_frame, n);
        feedSpectrum(s_frame, n, s_sMp3 ? s_mRate : s_aRate);
      }
      break;
    case Main::Chip:
    case Main::Pattern:
      if (!s_paused) {
        needOut = true;
        int n = renderChip(s_frame, kChunk);
        if (s_main == Main::Chip) s_posMs = (uint32_t)s_row * 60000u / kSongs[s_track].bpm / 4;
        if (n < kChunk && s_main == Main::Pattern) {
          setMain(Main::None);
          postState(AudioPlayState::Finished);
        }
      }
      break;
    case Main::Record:
    case Main::Monitor:
      renderInput();
      break;
    case Main::Call:
      frames = 160;
      renderCall(needOut);
      break;
    case Main::Sip:
      frames = kSipFrame;
      renderSip(needOut);
      break;
    case Main::None:
      break;
    }
    if (needOut) {
      renderFx(s_frame, frames);
      ensureOutput(targetDac());
      s_outLevel = levelOf(s_frame, frames);
      AudioHal::writeFrames(s_frame, (size_t)frames, 100);
    } else if (s_ampOn) {
      AudioHal::writeFrames(s_frame, (size_t)frames, 100); // keep TX fed (silence) while the amp is on
    }
    if (s_main == Main::Sip && s_sip.pending) sipUplink();
    if (!fxActive() && s_alarmLevel) s_alarmLevel = false;
  }
}

void playTone(uint16_t freq, uint16_t ms, uint8_t vol, bool square) {
  AudioCmd c = cmd(AudioOp::Tone);
  c.freq = freq;
  c.ms = ms;
  c.vol = vol > 100 ? 100 : vol;
  c.u8 = square ? 1 : 0;
  send(c);
}

void playDtmf(char key, uint16_t ms) {
  AudioCmd c = cmd(AudioOp::Dtmf);
  c.u8 = (uint8_t)key;
  c.ms = ms;
  send(c);
}

void playSequence(SoundId id) {
  if (Settings::get().dnd && (id == SoundId::Notification || id == SoundId::Ringtone)) return;
  AudioCmd c = cmd(AudioOp::Sequence);
  c.u8 = (uint8_t)id;
  send(c);
}

void loopSequence(SoundId id) {
  AudioCmd c = cmd(AudioOp::LoopSequence);
  c.u8 = (uint8_t)id;
  send(c);
}

void playWav(const char *path, uint32_t startByte) {
  AudioCmd c = cmd(AudioOp::PlayWav);
  c.ptr = EventBus::dupString(path);
  c.i = (int32_t)startByte;
  send(c);
}

bool isPlayable(const char *path) {
  return Storage::hasExt(path, "mp3") || Storage::hasExt(path, "wav") || Storage::hasExt(path, "aac") ||
         Storage::hasExt(path, "m4a");
}

void playFile(const char *path, uint32_t startMs) {
  bool aac = Storage::hasExt(path, "aac") || Storage::hasExt(path, "m4a");
  if (!aac && !Storage::hasExt(path, "mp3")) {
    playWav(path, 0);
    if (startMs) seekMs(startMs);
    return;
  }
  AudioCmd c = cmd(aac ? AudioOp::PlayAac : AudioOp::PlayMp3);
  c.ptr = EventBus::dupString(path);
  c.i = (int32_t)startMs;
  send(c);
}

void setEq(const oslogic::EqSettings &s) {
  auto *copy = static_cast<oslogic::EqSettings *>(EventBus::alloc(sizeof(oslogic::EqSettings)));
  if (!copy) return;
  *copy = s;
  AudioCmd c = cmd(AudioOp::SetEq);
  c.ptr = copy;
  send(c);
}

oslogic::EqSettings savedEq() {
  oslogic::EqSettings s = oslogic::eqDefaults();
  if (Settings::getBlob("music", "eq", &s, sizeof(s)) != sizeof(s)) s = oslogic::eqDefaults();
  oslogic::eqSanitize(s);
  return s;
}

void seekMs(uint32_t ms) {
  AudioCmd c = cmd(AudioOp::SeekMs);
  c.i = (int32_t)ms;
  send(c);
}

TrackFormat trackFormat() {
  TrackFormat f;
  f.rate = s_fmtRate;
  f.bitrate = s_fmtBitrate;
  f.channels = s_fmtCh;
  f.bits = s_fmtBits;
  f.mp3 = s_fmtMp3;
  f.vbr = s_fmtVbr;
  f.codec = (Codec)s_fmtCodec;
  f.m4a = s_fmtM4a;
  return f;
}

void playChiptune(uint8_t track) {
  AudioCmd c = cmd(AudioOp::Chiptune);
  c.u8 = track;
  send(c);
}

void playPattern(const ChipPattern &p, bool loop) {
  ChipPattern *copy = static_cast<ChipPattern *>(EventBus::alloc(sizeof(ChipPattern)));
  if (!copy) return;
  *copy = p;
  AudioCmd c = cmd(AudioOp::PlayPattern);
  c.ptr = copy;
  c.i = loop ? 1 : 0;
  send(c);
}

void startRecord(const char *path) {
  AudioCmd c = cmd(AudioOp::Record);
  c.ptr = EventBus::dupString(path);
  send(c);
}

void stopRecord() {
  AudioCmd c = cmd(AudioOp::StopRecord);
  send(c);
}

void setVolume(uint8_t pct) {
  AudioCmd c = cmd(AudioOp::SetVolume);
  c.u8 = pct > 100 ? 100 : pct;
  send(c);
}

void setAlarmVolume(uint8_t pct) { s_alarmVolume = pct > 100 ? 100 : pct; }

void stop() {
  AudioCmd c = cmd(AudioOp::Stop);
  send(c);
}

void pause() {
  AudioCmd c = cmd(AudioOp::Pause);
  send(c);
}

void resume() {
  AudioCmd c = cmd(AudioOp::Resume);
  send(c);
}

void seekPct(uint8_t pct) {
  AudioCmd c = cmd(AudioOp::SeekPct);
  c.u8 = pct > 100 ? 100 : pct;
  send(c);
}

void micMonitor(bool on) {
  AudioCmd c = cmd(AudioOp::MicMonitor);
  c.u8 = on ? 1 : 0;
  send(c);
}

void keyClick() {
  if (Settings::get().clicks) playSequence(SoundId::KeyClick);
}

void callStart() {
  AudioCmd c = cmd(AudioOp::CallStart);
  send(c);
}

void callTalk(bool talking) {
  AudioCmd c = cmd(AudioOp::CallTalk);
  c.u8 = talking ? 1 : 0;
  send(c);
}

void callFrame(const uint8_t *mulaw160) {
  uint8_t *copy = static_cast<uint8_t *>(EventBus::alloc(160));
  if (!copy) return;
  memcpy(copy, mulaw160, 160);
  AudioCmd c = cmd(AudioOp::CallFrame);
  c.ptr = copy;
  send(c);
}

void callEnd() {
  AudioCmd c = cmd(AudioOp::CallEnd);
  send(c);
}

void sipStart() {
  AudioCmd c = cmd(AudioOp::SipStart);
  send(c);
}

void sipEnd() {
  AudioCmd c = cmd(AudioOp::SipEnd);
  send(c);
}

AudioPlayState state() { return s_state; }
bool mainActive() {
  return s_main == Main::Wav || s_main == Main::Chip || s_main == Main::Pattern || s_main == Main::Mp3 ||
         s_main == Main::Aac || s_main == Main::Stream;
}
uint32_t positionMs() { return s_posMs; }
uint32_t durationMs() { return s_durMs; }
uint8_t outputLevel() { return s_outLevel; }
uint8_t inputLevel() { return s_inLevel; }
uint32_t recordedMs() { return s_recMs; }
uint8_t volume() { return s_volume; }
int chiptuneCount() { return kSongCount; }
const char *chiptuneName(int idx) { return kSongs[((idx % kSongCount) + kSongCount) % kSongCount].name; }
int8_t patternStep() { return s_patStep; }

bool probeWav(const char *path, WavInfo &out) {
  FsLock l;
  FILE *f = fopen(path, "rb");
  if (!f) return false;
  uint8_t h[12];
  bool ok = fread(h, 1, 12, f) == 12 && !memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVE", 4);
  bool fmt = false, data = false;
  while (ok && !(fmt && data)) {
    uint8_t ch[8];
    if (fread(ch, 1, 8, f) != 8) break;
    uint32_t sz = (uint32_t)ch[4] | ((uint32_t)ch[5] << 8) | ((uint32_t)ch[6] << 16) | ((uint32_t)ch[7] << 24);
    if (!memcmp(ch, "fmt ", 4)) {
      uint8_t fm[16];
      if (sz < 16 || fread(fm, 1, 16, f) != 16) {
        ok = false;
        break;
      }
      uint16_t format = (uint16_t)(fm[0] | (fm[1] << 8));
      out.channels = (uint16_t)(fm[2] | (fm[3] << 8));
      out.rate = (uint32_t)fm[4] | ((uint32_t)fm[5] << 8) | ((uint32_t)fm[6] << 16) | ((uint32_t)fm[7] << 24);
      out.bits = (uint16_t)(fm[14] | (fm[15] << 8));
      ok = format == 1 && (out.channels == 1 || out.channels == 2) && (out.bits == 8 || out.bits == 16) &&
           out.rate >= 8000 && out.rate <= 48000;
      if (sz > 16) fseek(f, (long)(sz - 16 + (sz & 1)), SEEK_CUR);
      fmt = true;
    } else if (!memcmp(ch, "data", 4)) {
      out.dataOffset = (uint32_t)ftell(f);
      out.dataBytes = sz;
      data = true;
    } else {
      fseek(f, (long)(sz + (sz & 1)), SEEK_CUR);
    }
  }
  if (ok && data) {
    fseek(f, 0, SEEK_END);
    uint32_t fileSize = (uint32_t)ftell(f);
    if (out.dataOffset + out.dataBytes > fileSize) out.dataBytes = fileSize - out.dataOffset;
  }
  fclose(f);
  return ok && fmt && data;
}

void playStream() {
  AudioCmd c = cmd(AudioOp::PlayStream);
  send(c);
}

bool streaming() { return s_streaming; }

void spectrumEnable(bool on) { s_specOn.store(on, std::memory_order_relaxed); }

bool spectrumBands(uint8_t out[oslogic::kSpecBands]) {
  for (int tries = 0; tries < 3; ++tries) {
    uint32_t a = s_specSeq.load(std::memory_order_acquire);
    if (!a) return false;
    memcpy(out, s_specBuf[a & 1], oslogic::kSpecBands);
    std::atomic_thread_fence(std::memory_order_acquire);
    if (s_specSeq.load(std::memory_order_relaxed) == a) return true;
  }
  return false;
}

} // namespace AudioService
