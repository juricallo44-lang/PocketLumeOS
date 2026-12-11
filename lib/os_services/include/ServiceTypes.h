// ServiceTypes — POD command/payload structs carried by the EventBus queues.
// Pointers inside a command are PSRAM allocations owned by the receiving task.
#pragma once
#include <stddef.h>
#include <stdint.h>

// ------------------------------------------------------------------ net
enum class NetOp : uint8_t { Get, Post, Scan, Connect, Disconnect, SetEnabled, Ping, SyncTime, Cancel };
enum class ParseKind : int32_t { Raw = 0, HtmlText = 1, Json = 2 };
struct NetRequest {
  NetOp op;
  ParseKind kind;
  uint32_t requestId;
  uint32_t maxBytes;
  char *url;      // Get/Post: URL; Ping: host (owned by net task)
  char *body;     // Post: JSON body (owned by net task)
  char *authName; // Post: optional auth header name (owned by net task)
  char *authVal;  // Post: optional auth header value (owned by net task)
  char ssid[33];
  char pass[65];
  int32_t arg;    // SetEnabled: 0/1; Cancel: reqId; Post: timeoutMs
};

struct WifiScanEntry {
  char ssid[33];
  int8_t rssi;
  uint8_t secured;
  uint8_t channel;
};

struct PingResult {
  char host[64];
  uint32_t sent;
  uint32_t received;
  uint32_t minMs;
  uint32_t avgMs;
  uint32_t maxMs;
  bool resolved;
};

// ------------------------------------------------------------------ audio
enum class AudioOp : uint8_t {
  Tone,        // freq, ms, vol, u8 = waveform (0 sine, 1 square)
  Dtmf,        // u8 = key char, ms
  Sequence,    // u8 = SoundId
  LoopSequence,// u8 = SoundId, repeats until Stop (alarm)
  PlayWav,     // ptr = path; i = start byte offset
  Chiptune,    // u8 = track id
  PlayPattern, // ptr = ChipPattern* (user sequencer), loops while i != 0
  Record,      // ptr = path
  StopRecord,
  SetVolume,   // u8 = 0..100
  Stop,
  Pause,
  Resume,
  SeekPct,     // u8 = 0..100
  MicMonitor,  // u8 = 1 on / 0 off (level meter only)
  CallStart,   // intercom: 8 kHz full path
  CallTalk,    // u8 = 1 talking (PTT down) / 0 listening
  CallFrame,   // ptr = 160 bytes mu-law, received from a peer
  CallEnd,
  SipStart,    // SIP call: 16 kHz full duplex with echo cancellation (SipService media)
  SipEnd,
  PlayMp3,     // ptr = path; i = start position in ms
  SetEq,       // ptr = oslogic::EqSettings copy
  SeekMs,      // i = position in ms (WAV and MP3)
  PlayDrums,   // ptr = DrumPattern copy
  UpdateDrums, // ptr = DrumPattern copy (live update without resetting beat)
  TriggerDrum, // u8 = voice (0=Kick, 1=Snare, 2=Hat, 3=Clap, 4=Bass), i = MIDI note for bass
  PlayFlac,    // ptr = path; i = start position in ms
};

enum class SoundId : uint8_t { Chime = 0, Alarm, Notification, KeyClick, Error, Ringtone, Success, Tick, AlarmSoft, AlarmBeep,
                               AlarmBell, CueIn, CueOut, Ringback, Count };

enum class AudioPlayState : int32_t { Idle = 0, Playing, Paused, Recording, Finished, Error, InCall };

struct AudioCmd {
  AudioOp op;
  uint8_t u8;
  uint8_t vol;
  uint16_t freq;
  uint16_t ms;
  int32_t i;
  void *ptr;
};

// 16-step, 4-voice user pattern for the chiptune sequencer
struct ChipPattern {
  uint8_t bpm;
  uint8_t notes[4][16]; // MIDI note, 0 = rest (voice 3 = noise: non-zero = hit)
};

// 16-step, 5-track pattern for the Drum Machine (0=Kick, 1=Snare, 2=HiHat, 3=Clap, 4=Bass MIDI)
struct DrumPattern {
  uint8_t bpm;
  uint8_t steps[5][16];
};

// ------------------------------------------------------------------ chat / intercom / mail
enum class ChatOp : uint8_t { SendText, SendMail, Ring, Accept, Decline, Hangup, AudioFrame, Beacon };
struct ChatTx {
  ChatOp op;
  uint8_t mac[6];   // all 0xFF = broadcast
  uint32_t requestId;
  void *data;       // owned by chat task
  size_t len;
};

struct ChatMessage {
  uint8_t mac[6];
  char nick[17];
  uint32_t seq;
  uint32_t ts;
  bool broadcast;
  bool outgoing;
  uint8_t state; // 0 sending, 1 delivered, 2 failed
  char text[201];
};

struct PeerInfo {
  uint8_t mac[6];
  char nick[17];
  int8_t rssi;
  uint32_t lastSeenMs;
  uint8_t via; // 0 ESP-NOW, 1 UDP
  uint32_t ip;
};

// ------------------------------------------------------------------ fs jobs
enum class FsOp : uint8_t { Copy, Move, Paginate, DeleteTree };
struct FsJob {
  FsOp op;
  uint32_t requestId;
  char *src;  // owned by fsjob task
  char *dst;
  int32_t arg0; // Paginate: chars per line
  int32_t arg1; // Paginate: lines per page
};

// Paginate result payload: page start byte offsets
struct PageTable {
  uint32_t fileSize;
  uint32_t count;
  uint32_t offsets[1]; // flexible
};
