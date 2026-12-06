// EventBus — FreeRTOS queues between the UI task (Core 1) and the service
// tasks (Core 0). Producers allocate payloads in PSRAM (EventBus::alloc /
// dupString); the UI consumer frees them with EventBus::release().
#pragma once
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <stddef.h>
#include <stdint.h>

enum class EventType : uint16_t {
  None = 0,
  NetResult,      // requestId; i0 = HTTP status or <0 error; i1 = ParseKind; payload = char* body (NUL-terminated)
  NetStatus,      // Wi-Fi state changed (SystemState already updated)
  WifiScanDone,   // payload = WifiScanEntry[i0]
  PingDone,       // requestId; payload = PingResult*
  TimeSynced,
  AlarmFire,      // i0 = alarm index; payload = char* label
  TimerDone,      // countdown finished
  ReminderFire,   // i0 = reminder id; payload = char* title
  WaterRemind,
  Toast,          // i0 = ToastKind; payload = char* text
  ChatMessage,    // payload = ChatMessage*
  ChatAck,        // i0 = seq; i1 = 1 delivered / 0 failed; payload = uint8_t[6] mac
  PeerSeen,       // payload = PeerInfo*
  MailReceived,   // i0 = MailStore id
  MailSendResult, // requestId; i0 = 1 ok / 0 failed; i1 = MailStore id
  CallRing,       // payload = PeerInfo* caller
  CallAccepted,   // payload = uint8_t[6]
  CallDeclined,   // payload = uint8_t[6]
  CallEnded,      // payload = uint8_t[6]
  FsProgress,     // requestId; i0 = percent; i1 = bytes done (KB)
  FsDone,         // requestId; i0 = 1 ok / 0 failed / -1 cancelled; payload = job result (job specific)
  AudioState,     // i0 = AudioPlayState; i1 = track index
  RecordDone,     // payload = char* path; i0 = duration ms
  ButtonHome,
  ButtonLock,
  AutolockDim,
  AutolockLock,
  Midnight,
  ThemeChanged,
  SipRegState,    // i0 = SipService::RegState (text: SipService::regStatusText)
  SipCallState,   // i0 = SipService::CallState (details: SipService::callInfo)
  SipIncoming,    // payload = SipService::CallInfo* (caller)
  SipCallEnded,   // payload = SipService::CallEnd*
  CamState,       // camera link state changed (CameraLink::state(), CameraLink::nodes())
  CamFrame,       // i0 = frame buffer index, i1 = width | height << 16; call CameraLink::frameShown(i0)
  CamQr,          // payload = char* decoded QR text
  CamPairPrompt,  // payload = CameraLink::PairPrompt*
  CamSnapshot,    // i0 = 1 saved / 0 failed; payload = CameraLink::Snapshot* (null on failure)
  CamRecord,      // i0 = 1 started / 0 saved / -1 failed; i1 = length ms; payload = char* path, or the reason
  MusicTagsSaved, // i0 = track id; i1 = 0 saved / <0 error (MusicTags::errorText)
  MusicArt,       // i0 = track id; i1 = ArtSize (px): a cover thumbnail is ready (MusicWorker::art)
  MusicLyrics,    // i0 = track id; i1 = 1 synced / 0 plain / -1 none (MusicWorker::takeLyrics)
};

struct UiEvent {
  EventType type = EventType::None;
  uint32_t requestId = 0;
  int32_t i0 = 0;
  int32_t i1 = 0;
  void *payload = nullptr;
  size_t len = 0;
};

enum class ToastKind : int32_t { Info = 0, Success, Warning, Error };

namespace EventBus {
void begin();
QueueHandle_t uiQueue();
QueueHandle_t netQueue();
QueueHandle_t audioQueue();
QueueHandle_t chatTxQueue();
QueueHandle_t fsQueue();

bool postUi(const UiEvent &ev, uint32_t waitMs = 0); // frees payload if the queue is full
bool postUi(EventType t, int32_t i0 = 0, int32_t i1 = 0, uint32_t requestId = 0);
bool toast(ToastKind kind, const char *text);   // any task
uint32_t newRequestId();

void *alloc(size_t n);                          // PSRAM, zeroed
char *dupString(const char *s);                 // PSRAM copy
void release(UiEvent &ev);                      // free payload (consumer side)
} // namespace EventBus
