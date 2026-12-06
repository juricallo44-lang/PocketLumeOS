// SipService — internet calls over SIP (RFC 3261) with G.711 audio, e.g. to
// Linphone users on sip.linphone.org. Its own task on Core 0 owns the
// signalling socket (UDP with TCP fallback, or TLS verified against the CA
// bundle), REGISTER with digest auth and refresh, NAT handling (rport, STUN,
// 25 s keep-alives) and the call dialog. RTP is sent and received here and
// handed to AudioService (16 kHz full duplex with echo cancellation) through
// mediaPull/mediaPush. The UI talks to it with non-blocking calls and gets
// UiEvents back (SipRegState, SipCallState, SipIncoming, SipCallEnded).
// The account password lives in NVS and in this task only: it is never
// logged, posted in an event or returned to the UI.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace SipService {

enum class Transport : uint8_t { Udp = 0, Tcp = 1, Tls = 2 }; // Udp falls back to TCP when UDP gets no answer
enum class RegState : uint8_t { Disabled = 0, NoNetwork, Connecting, Registered, Failed };
enum class CallState : uint8_t { Idle = 0, Calling, Ringing, Incoming, Active };

struct Account {
  bool enabled = false;
  char server[64] = "sip.linphone.org";
  char user[64] = "";
  Transport transport = Transport::Tcp; // UDP drops large INVITEs here (no IP reassembly)
};

struct CallInfo {
  CallState state = CallState::Idle;
  bool incoming = false;
  char peerUri[128] = "";
  char peerName[48] = "";
  uint32_t connectedMs = 0; // millis() when the call was answered (0 = not yet)
  char codec[8] = "";       // "PCMU" / "PCMA" once connected
};

// Payload of EventType::SipCallEnded (PSRAM; freed by EventBus::release)
struct CallEnd {
  bool incoming;
  bool answered;
  bool missed;       // incoming, never answered and not declined here
  uint32_t durationSec;
  char peerUri[128];
  char peerName[48];
  char reason[96];
};

// Payload of EventType::SipMessage (PSRAM; freed by EventBus::release)
struct TextMsg {
  char peerUri[128];
  char peerName[48];
  char text[512];
  uint32_t ts;
  uint32_t seq;
  bool outgoing;
  uint8_t state; // 0 sending, 1 delivered, 2 failed
};

void begin();       // loads the account from NVS
void task(void *);  // FreeRTOS entry (Core 0)

// ---- UI API (any task, non-blocking)
Account account();
bool hasPassword();
// Saves to NVS and (re-)registers. newPassword nullptr or "" keeps the stored one.
void saveAccount(const Account &a, const char *newPassword);
RegState regState();
void regStatusText(char *out, size_t cap);
const char *transportName(Transport t);

// false = refused right away (why says: busy, not set up, no Wi-Fi, bad address)
bool call(const char *target, char *why, size_t whyCap);
// RFC 3428 SIP MESSAGE texting (Linphone). Returns non-zero seq on queue, 0 on immediate refusal.
uint32_t sendMessage(const char *target, const char *text, char *why, size_t whyCap);
void answer();
void decline();
void hangup();
void sendDtmf(char key);
void setMute(bool on);
bool muted();
CallState callState();
bool busy(); // a SIP call is ringing or connected
bool callInfo(CallInfo &out);

// ---- audio task (AudioService SIP mode): one 20 ms frame at 8 kHz each way
void mediaPull(int16_t pcm[160]);
void mediaPush(const int16_t pcm[160]);

} // namespace SipService
