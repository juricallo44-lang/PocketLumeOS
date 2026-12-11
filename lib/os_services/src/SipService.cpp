#include "SipService.h"

#include <Arduino.h>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <esp_tls.h>
#include <fcntl.h>
#include <freertos/semphr.h>
#include <lwip/netdb.h>
#include <lwip/sockets.h>
#include <new>
#include <stdarg.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>

#include "AudioService.h"
#include "ChatService.h"
#include "EventBus.h"
#include "Log.h"
#include "MessageStores.h"
#include "Settings.h"
#include "SystemState.h"
#include "TimeService.h"
#include "os_logic/media.h"
#include "os_logic/misc.h"
#include "os_logic/rtp.h"
#include "os_logic/sdp.h"
#include "os_logic/sip.h"

namespace ol = oslogic;
using SipService::CallState;
using SipService::RegState;
using SipService::Transport;

namespace {
// ---------------------------------------------------------------- constants
constexpr const char *kNs = "sip";
constexpr const char *kUserAgent = "PocketlumeOS/1.0";
constexpr const char *kAllow = "INVITE, ACK, CANCEL, BYE, OPTIONS, INFO, MESSAGE";
constexpr const char *kStunHost = "stun.linphone.org";
constexpr uint16_t kStunPort = 3478;
constexpr uint16_t kRtpPortBase = 7078;
constexpr size_t kMsgMax = 12288;      // largest SIP message handled (Linphone INVITEs with ICE/SDP can exceed 4 KB)
constexpr size_t kStreamMax = 2 * kMsgMax;
constexpr uint32_t kRegExpires = 600;
constexpr uint32_t kKeepAliveMs = 15000;
constexpr uint32_t kT1 = 500, kT2 = 4000, kTimerB = 32000;
constexpr uint32_t kRingTimeoutMs = 60000;    // unanswered incoming call
constexpr uint32_t kAnswerTimeoutMs = 90000;  // outgoing call ringing without answer
constexpr uint32_t kNoMediaTimeoutMs = 30000; // connected but no RTP at all
constexpr uint32_t kRtcpIntervalMs = 5000;

uint32_t rng32(void *) { return esp_random(); }

// status / reason text; long server or user names are cut to fit
void textf(char *out, size_t cap, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
void textf(char *out, size_t cap, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(out, cap, fmt, ap);
  va_end(ap);
}

// ---------------------------------------------------------------- UI-visible state
SemaphoreHandle_t s_lock = nullptr;
struct Guard {
  Guard() { xSemaphoreTake(s_lock, portMAX_DELAY); }
  ~Guard() { xSemaphoreGive(s_lock); }
};
SipService::Account s_acct;
bool s_hasPass = false;
RegState s_reg = RegState::Disabled;
char s_regText[96] = "Off";
SipService::CallInfo s_info;
volatile bool s_muted = false;

// ---------------------------------------------------------------- commands
enum class Op : uint8_t { Apply, Call, Answer, Decline, Hangup, SendMsg };
struct Cmd {
  Op op;
  char arg[160];
  char *text; // PSRAM via EventBus::dupString; freed in drainCommands
  uint32_t seq;
};
QueueHandle_t s_cmdQ = nullptr;

void enqueue(Op op, const char *arg = nullptr, const char *text = nullptr, uint32_t seq = 0) {
  if (!s_cmdQ) return;
  Cmd c = {};
  c.op = op;
  c.seq = seq;
  if (arg) strlcpy(c.arg, arg, sizeof(c.arg));
  if (text && text[0]) c.text = EventBus::dupString(text);
  if (xQueueSend(s_cmdQ, &c, pdMS_TO_TICKS(20)) != pdTRUE && c.text) heap_caps_free(c.text);
}

// ---------------------------------------------------------------- task state
SipService::Account s_cur; // working copy (SIP task)
char s_pass[96] = "";      // SIP task only, never logged or posted

char *s_rx = nullptr;     // incoming message (kMsgMax + 1)
char *s_tx = nullptr;     // outgoing message scratch (kMsgMax)
char *s_stream = nullptr; // TCP/TLS reassembly (kStreamMax)

struct Conn {
  Transport tr = Transport::Udp;
  int fd = -1;
  esp_tls_t *tls = nullptr;
  sockaddr_in server = {};
  char localIp[16] = "";
  uint16_t localPort = 0;
  char pubIp[16] = "";  // our address as the registrar or STUN sees it
  uint16_t pubPort = 0;
  size_t streamLen = 0;
  uint32_t lastTxMs = 0;
  uint8_t stunTx[12] = {};
  bool stunPending = false;
};
Conn s_conn;

struct Tx { // client transaction (or our 2xx awaiting ACK) with UDP retransmission
  bool active = false;
  char *buf = nullptr; // kMsgMax, PSRAM
  size_t len = 0;
  uint32_t nextMs = 0, interval = 0, deadlineMs = 0;
  bool capT2 = true;   // non-INVITE and 2xx retransmits cap at T2
  bool provisional = false;
};
Tx s_regTx, s_invTx, s_byeTx, s_ansTx, s_msgTx;

struct MsgCtx {
  bool active = false;
  char callId[48] = "";
  char tag[20] = "";
  char ruri[160] = "";
  char text[512] = "";
  uint32_t seq = 0;
  uint32_t cseq = 1;
  bool authTried = false;
  ol::DigestChallenge ch = {};
  bool haveCh = false;
  bool proxy = false;
  uint32_t nc = 0;
};
MsgCtx s_msg;
char s_rxMsgKeys[4][80] = {};
int s_rxMsgKeyIdx = 0;

struct RegCtx {
  char callId[48];
  char tag[20];
  uint32_t cseq;
  ol::DigestChallenge ch;
  bool haveCh, proxy;
  uint32_t nc;
  int authFails;
  uint32_t expires;
  uint32_t refreshAtMs, retryAtMs, retryDelayMs;
  bool fellBack;      // UDP got no answer: now on TCP
  bool contactFixed;  // re-registered with the public address once
  bool wantRegister;
};
RegCtx s_regc;

struct CallCtx {
  CallState st;
  bool incoming, answered, declined;
  char callId[64];
  char localTag[20];
  char localHdr[200];  // our From (outgoing) / the INVITE's To + our tag (incoming)
  char remoteHdr[256]; // To with the peer's tag (outgoing) / the INVITE's From (incoming)
  char ruri[160];      // INVITE request URI (outgoing)
  char target[192];    // peer's Contact: request URI of in-dialog requests
  char routes[1024];   // route set ("" = none)
  char respHdrs[3072]; // incoming: Via/From/To/Call-ID/CSeq/Record-Route lines for our responses
  uint32_t invCseq, localCseq, inCseq;
  char invBranch[24];
  char invTo[200];     // To of a non-2xx final response (for its ACK)
  ol::DigestChallenge ch;
  bool haveCh, proxy;
  uint32_t nc;
  bool authTried;
  ol::SdpAudio offer;  // incoming: the peer's offer
  bool haveOffer;
  int pt, telPt;
  uint32_t startMs, answeredMs, ringDeadline;
  bool cancelPending, cancelSent;
  char peerUri[128];
  char peerName[48];
  uint32_t sdpSession, sdpVersion;
};
CallCtx *s_call = nullptr;
CallCtx *s_zombie = nullptr; // an outgoing call ended locally before its INVITE was answered
bool s_zombieOn = false;
uint32_t s_zombieUntil = 0;

char *s_lastResp = nullptr; // last final response to an INVITE (retransmissions)
size_t s_lastRespLen = 0;
char s_lastRespKey[80] = "";

// ---------------------------------------------------------------- media (shared with the audio task)
portMUX_TYPE s_mediaMux = portMUX_INITIALIZER_UNLOCKED;
ol::JitterBuffer *s_jb = nullptr;
struct Media {
  volatile bool on = false;
  int rtp = -1, rtcp = -1;
  uint16_t localPort = 0;
  char pubIp[16] = "";
  uint16_t pubPort = 0;
  sockaddr_in remote = {}, remoteRtcp = {};
  bool latched = false;
  int pt = 0, telPt = -1;
  // tx (audio task)
  uint32_t ssrc = 0;
  uint16_t seq = 0;
  uint32_t ts = 0;
  uint32_t txPackets = 0, txOctets = 0;
  volatile char dtmfKey = 0;
  int dtmfEvent = -1, dtmfStep = 0;
  uint32_t dtmfTs = 0;
  // rx (SIP task)
  bool rxInit = false;
  uint32_t rxSsrc = 0;
  uint16_t maxSeq = 0;
  uint32_t cycles = 0, baseSeq = 0, received = 0, expectedPrior = 0, receivedPrior = 0;
  uint32_t lastRtpMs = 0, startMs = 0, lastRtcpMs = 0;
  uint32_t lsr = 0, lsrRecvMs = 0;
  bool zrtpSeen = false;
  uint32_t rxOther = 0; // packets on the RTP port that are not RTP (diagnostics)
  uint32_t closeAtMs = 0; // deferred socket close (the audio task may still be sending)
};
Media s_media;
ol::Plc s_plc; // audio task only

// ================================================================ shared-state helpers
void setReg(RegState st, const char *text) {
  {
    Guard g;
    s_reg = st;
    strlcpy(s_regText, text, sizeof(s_regText));
  }
  EventBus::postUi(EventType::SipRegState, (int32_t)st);
}

void publishCall() {
  if (!s_call) return;
  {
    Guard g;
    s_info.state = s_call->st;
    s_info.incoming = s_call->incoming;
    strlcpy(s_info.peerUri, s_call->peerUri, sizeof(s_info.peerUri));
    strlcpy(s_info.peerName, s_call->peerName, sizeof(s_info.peerName));
    s_info.connectedMs = s_call->answeredMs;
    strlcpy(s_info.codec, s_call->st == CallState::Active ? (s_call->pt == 8 ? "PCMA" : "PCMU") : "",
            sizeof(s_info.codec));
  }
  EventBus::postUi(EventType::SipCallState, (int32_t)s_call->st);
}

// ================================================================ transport
bool resolve(const char *host, uint16_t port, sockaddr_in &out) {
  addrinfo hints = {};
  hints.ai_family = AF_INET;
  addrinfo *res = nullptr;
  if (getaddrinfo(host, nullptr, &hints, &res) != 0 || !res) return false;
  memcpy(&out, res->ai_addr, sizeof(sockaddr_in));
  out.sin_port = htons(port);
  freeaddrinfo(res);
  return true;
}

void setNonBlocking(int fd) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK); }

bool waitFd(int fd, bool write, uint32_t ms) {
  fd_set set;
  FD_ZERO(&set);
  FD_SET(fd, &set);
  timeval tv = {(long)(ms / 1000), (long)((ms % 1000) * 1000)};
  return select(fd + 1, write ? nullptr : &set, write ? &set : nullptr, nullptr, &tv) > 0;
}

uint16_t localPortOf(int fd) {
  sockaddr_in a = {};
  socklen_t l = sizeof(a);
  if (getsockname(fd, (sockaddr *)&a, &l) != 0) return 0;
  return ntohs(a.sin_port);
}

void connClose() {
  if (s_conn.tls) {
    esp_tls_conn_destroy(s_conn.tls);
    s_conn.tls = nullptr;
  } else if (s_conn.fd >= 0) {
    close(s_conn.fd);
  }
  s_conn.fd = -1;
  s_conn.streamLen = 0;
  s_conn.stunPending = false;
}

void sendStun(int fd, uint8_t txid[12], const sockaddr_in &to) {
  for (int i = 0; i < 12; i += 4) {
    uint32_t r = esp_random();
    memcpy(txid + i, &r, 4);
  }
  uint8_t req[ol::kStunRequestLen];
  ol::stunBindingRequest(txid, req);
  sendto(fd, req, sizeof(req), 0, (const sockaddr *)&to, sizeof(to));
}

const char *trName(Transport t) { return t == Transport::Tls ? "TLS" : (t == Transport::Tcp ? "TCP" : "UDP"); }

// Opens the signalling connection; on failure why says what went wrong.
bool connOpen(Transport t, char *why, size_t cap) {
  connClose();
  s_conn.tr = t;
  s_conn.pubIp[0] = 0;
  s_conn.pubPort = 0;
  uint16_t port = t == Transport::Tls ? 5061 : 5060;
  SystemStateData st = SystemState::snapshot();
  strlcpy(s_conn.localIp, st.ip, sizeof(s_conn.localIp));
  if (!resolve(s_cur.server, port, s_conn.server)) {
    textf(why, cap, "Server %s not found", s_cur.server);
    return false;
  }
  if (t == Transport::Udp) {
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) {
      strlcpy(why, "No free socket", cap);
      return false;
    }
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons(5060);
    if (bind(fd, (sockaddr *)&a, sizeof(a)) != 0) {
      a.sin_port = 0;
      bind(fd, (sockaddr *)&a, sizeof(a));
    }
    setNonBlocking(fd);
    s_conn.fd = fd;
    s_conn.localPort = localPortOf(fd);
    sockaddr_in stun;
    if (resolve(kStunHost, kStunPort, stun)) {
      sendStun(fd, s_conn.stunTx, stun);
      s_conn.stunPending = true;
    }
    return true;
  }
  if (t == Transport::Tcp) {
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) {
      strlcpy(why, "No free socket", cap);
      return false;
    }
    setNonBlocking(fd);
    int r = connect(fd, (sockaddr *)&s_conn.server, sizeof(s_conn.server));
    bool ok = r == 0;
    if (!ok && errno == EINPROGRESS && waitFd(fd, true, 6000)) {
      int err = 0;
      socklen_t l = sizeof(err);
      ok = getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &l) == 0 && err == 0;
    }
    if (!ok) {
      close(fd);
      textf(why, cap, "Could not connect to %s (TCP)", s_cur.server);
      return false;
    }
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
    s_conn.fd = fd;
    s_conn.localPort = localPortOf(fd);
    return true;
  }
  esp_tls_t *tls = esp_tls_init();
  if (!tls) {
    strlcpy(why, "Out of memory for TLS", cap);
    return false;
  }
  esp_tls_cfg_t cfg = {};
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.timeout_ms = 8000;
  if (esp_tls_conn_new_sync(s_cur.server, (int)strlen(s_cur.server), port, &cfg, tls) != 1) {
    esp_tls_conn_destroy(tls);
    textf(why, cap, "TLS to %s failed (certificate or port 5061)", s_cur.server);
    return false;
  }
  int fd = -1;
  esp_tls_get_conn_sockfd(tls, &fd);
  if (fd < 0) {
    esp_tls_conn_destroy(tls);
    strlcpy(why, "TLS socket error", cap);
    return false;
  }
  setNonBlocking(fd);
  s_conn.tls = tls;
  s_conn.fd = fd;
  s_conn.localPort = localPortOf(fd);
  return true;
}

bool connSend(const char *buf, size_t len) {
  if (s_conn.fd < 0) return false;
  if (s_conn.tr == Transport::Udp) {
    bool ok = sendto(s_conn.fd, buf, len, 0, (const sockaddr *)&s_conn.server, sizeof(s_conn.server)) == (int)len;
    if (ok) s_conn.lastTxMs = millis();
    return ok;
  }
  size_t off = 0;
  uint32_t t0 = millis();
  while (off < len) {
    int n;
    bool again;
    if (s_conn.tls) {
      n = (int)esp_tls_conn_write(s_conn.tls, buf + off, len - off);
      again = n == ESP_TLS_ERR_SSL_WANT_WRITE || n == ESP_TLS_ERR_SSL_WANT_READ;
    } else {
      n = send(s_conn.fd, buf + off, len - off, 0);
      again = n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
    }
    if (n > 0) {
      off += (size_t)n;
      continue;
    }
    if (!again || millis() - t0 > 3000) return false;
    waitFd(s_conn.fd, true, 100);
  }
  s_conn.lastTxMs = millis();
  return true;
}

void onSipStun(const uint8_t *p, size_t n) {
  uint32_t ip;
  uint16_t port;
  if (!s_conn.stunPending || !ol::stunParseBindingResponse(p, n, s_conn.stunTx, ip, port)) return;
  s_conn.stunPending = false;
  if (s_conn.pubIp[0]) return; // the registrar's view (Via received/rport) wins
  snprintf(s_conn.pubIp, sizeof(s_conn.pubIp), "%u.%u.%u.%u", (unsigned)(ip >> 24), (unsigned)((ip >> 16) & 255),
           (unsigned)((ip >> 8) & 255), (unsigned)(ip & 255));
  s_conn.pubPort = port;
}

// > 0: one complete message in s_rx; 0: nothing (yet); -1: connection lost
int connRecv() {
  if (s_conn.fd < 0) return 0;
  if (s_conn.tr == Transport::Udp) {
    sockaddr_in from;
    socklen_t fl = sizeof(from);
    int n = recvfrom(s_conn.fd, s_rx, kMsgMax, 0, (sockaddr *)&from, &fl);
    if (n <= 0) return 0;
    if (ol::stunIsMessage(reinterpret_cast<uint8_t *>(s_rx), (size_t)n)) {
      onSipStun(reinterpret_cast<uint8_t *>(s_rx), (size_t)n);
      return 0;
    }
    int i = 0;
    while (i < n && (s_rx[i] == '\r' || s_rx[i] == '\n')) ++i;
    return i == n ? 0 : n; // bare CRLFs are keep-alive pongs
  }
  if (s_conn.streamLen < kStreamMax) {
    int n;
    bool again;
    if (s_conn.tls) {
      n = (int)esp_tls_conn_read(s_conn.tls, s_stream + s_conn.streamLen, kStreamMax - s_conn.streamLen);
      again = n == ESP_TLS_ERR_SSL_WANT_READ || n == ESP_TLS_ERR_SSL_WANT_WRITE;
    } else {
      n = recv(s_conn.fd, s_stream + s_conn.streamLen, kStreamMax - s_conn.streamLen, 0);
      again = n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
    }
    if (n > 0) s_conn.streamLen += (size_t)n;
    else if (n == 0 || !again) return -1;
  }
  size_t skip = 0;
  while (skip < s_conn.streamLen && (s_stream[skip] == '\r' || s_stream[skip] == '\n')) ++skip;
  if (skip) {
    memmove(s_stream, s_stream + skip, s_conn.streamLen - skip);
    s_conn.streamLen -= skip;
  }
  int fl = ol::sipFrameLength(s_stream, s_conn.streamLen, kMsgMax);
  if (fl < 0) return -1;
  if (fl == 0) return 0;
  memcpy(s_rx, s_stream, (size_t)fl);
  memmove(s_stream, s_stream + fl, s_conn.streamLen - (size_t)fl);
  s_conn.streamLen -= (size_t)fl;
  return fl;
}

// ================================================================ transactions
void txStart(Tx &t, size_t len, bool invite, uint32_t timeoutMs) {
  t.len = len;
  t.active = true;
  t.provisional = false;
  t.capT2 = !invite;
  t.interval = kT1;
  uint32_t now = millis();
  t.nextMs = now + kT1;
  t.deadlineMs = now + timeoutMs;
  connSend(t.buf, t.len);
}

// returns true when the transaction timed out
bool txPoll(Tx &t, uint32_t now) {
  if (!t.active) return false;
  if ((int32_t)(now - t.deadlineMs) >= 0) {
    t.active = false;
    return true;
  }
  if (s_conn.tr == Transport::Udp && !t.provisional && (int32_t)(now - t.nextMs) >= 0) {
    connSend(t.buf, t.len);
    t.interval = t.capT2 && t.interval * 2 > kT2 ? kT2 : t.interval * 2;
    t.nextMs = now + t.interval;
  }
  return false;
}

// ================================================================ message helpers
const char *contactHost() { return s_conn.pubIp[0] ? s_conn.pubIp : s_conn.localIp; }
uint16_t contactPort() { return s_conn.pubIp[0] && s_conn.pubPort ? s_conn.pubPort : s_conn.localPort; }

void addVia(ol::SipWriter &w, const char *branch) {
  if (s_conn.tr == Transport::Udp)
    w.headerf("Via", "SIP/2.0/UDP %s:%u;branch=%s;rport", s_conn.localIp, (unsigned)s_conn.localPort, branch);
  else
    w.headerf("Via", "SIP/2.0/%s %s:%u;branch=%s;rport;alias", trName(s_conn.tr), s_conn.localIp,
              (unsigned)s_conn.localPort, branch);
}

void addContact(ol::SipWriter &w) {
  if (s_conn.tr == Transport::Udp)
    w.headerf("Contact", "<sip:%s@%s:%u>", s_cur.user, contactHost(), (unsigned)contactPort());
  else
    w.headerf("Contact", "<sip:%s@%s:%u;transport=%s>", s_cur.user, contactHost(), (unsigned)contactPort(),
              s_conn.tr == Transport::Tls ? "tls" : "tcp");
}

bool addAuth(ol::SipWriter &w, ol::DigestChallenge &ch, bool proxy, uint32_t &nc, const char *method,
             const char *uri) {
  char cnonce[17];
  ol::sipRandomHex(rng32, nullptr, cnonce, 16);
  char auth[640];
  if (!ol::buildDigestAuthorization(ch, s_cur.user, s_pass, method, uri, ++nc, cnonce, auth, sizeof(auth)))
    return false;
  w.header(proxy ? "Proxy-Authorization" : "Authorization", auth);
  return true;
}

// Picks the first MD5 challenge from WWW-/Proxy-Authenticate headers.
bool takeChallenge(const ol::SipMessage &m, ol::DigestChallenge &ch, bool &proxy) {
  const char *names[2] = {"WWW-Authenticate", "Proxy-Authenticate"};
  for (int k = 0; k < 2; ++k)
    for (int i = 0; i < m.headerCount(names[k]); ++i)
      if (ol::parseDigestChallenge(m.header(names[k], i), ch)) {
        proxy = k == 1;
        return true;
      }
  return false;
}

// Response to the request in m, built from its own headers.
size_t respondTo(const ol::SipMessage &m, int code, const char *toTag, char *out, size_t cap,
                 const char *const *extra = nullptr, int extraCount = 0) {
  ol::SipWriter w(out, cap);
  w.statusLine(code);
  for (int i = 0; i < m.headerCount("Via"); ++i) w.header("Via", m.header("Via", i));
  if (m.header("From")) w.header("From", m.header("From"));
  const char *to = m.header("To");
  char tag[8];
  if (to && toTag && code > 100 && !ol::sipParam(to, "tag", tag, sizeof(tag))) w.headerf("To", "%s;tag=%s", to, toTag);
  else if (to) w.header("To", to);
  if (m.callId()) w.header("Call-ID", m.callId());
  if (m.header("CSeq")) w.header("CSeq", m.header("CSeq"));
  for (int i = 0; i < extraCount; ++i) w.headerf(nullptr, "%s", extra[i]);
  w.header("User-Agent", kUserAgent);
  return w.finish();
}

void sendResponse(const ol::SipMessage &m, int code, const char *toTag = nullptr) {
  size_t n = respondTo(m, code, toTag, s_tx, kMsgMax);
  if (n) connSend(s_tx, n);
}

// ================================================================ registration
void scheduleRetry(uint32_t now) {
  s_regc.retryAtMs = now + s_regc.retryDelayMs;
  s_regc.retryDelayMs = s_regc.retryDelayMs >= 150000 ? 300000 : s_regc.retryDelayMs * 2;
}

void regFailed(const char *why, uint32_t now) {
  char t[96];
  snprintf(t, sizeof(t), "Failed: %s", why);
  setReg(RegState::Failed, t);
  Log::printf("sip: registration failed: %s\n", why);
  s_regTx.active = false;
  scheduleRetry(now);
}

void sendRegister(uint32_t expires) {
  char branch[24];
  ol::sipNewBranch(rng32, nullptr, branch);
  char ruri[80];
  snprintf(ruri, sizeof(ruri), "sip:%s", s_cur.server);
  ol::SipWriter w(s_regTx.buf, kMsgMax);
  w.requestLine("REGISTER", ruri);
  addVia(w, branch);
  w.header("Max-Forwards", "70");
  w.headerf("From", "<sip:%s@%s>;tag=%s", s_cur.user, s_cur.server, s_regc.tag);
  w.headerf("To", "<sip:%s@%s>", s_cur.user, s_cur.server);
  w.header("Call-ID", s_regc.callId);
  w.headerf("CSeq", "%u REGISTER", (unsigned)s_regc.cseq);
  addContact(w);
  w.headerf("Expires", "%u", (unsigned)expires);
  w.header("Allow", kAllow);
  w.header("User-Agent", kUserAgent);
  if (s_regc.haveCh) addAuth(w, s_regc.ch, s_regc.proxy, s_regc.nc, "REGISTER", ruri);
  size_t n = w.finish();
  if (!n) return;
  s_regc.expires = expires;
  bool udpTry = s_conn.tr == Transport::Udp && s_cur.transport == Transport::Udp && !s_regc.fellBack;
  txStart(s_regTx, n, false, udpTry ? 8000 : 16000);
}

void startRegistration(uint32_t now) {
  s_regTx.active = false;
  s_regc.wantRegister = false;
  if (!s_cur.enabled) {
    connClose();
    setReg(RegState::Disabled, "Off");
    return;
  }
  if (!s_cur.user[0] || !s_pass[0] || !s_cur.server[0]) {
    connClose();
    setReg(RegState::Failed, "Not set up: add username and password");
    return;
  }
  SystemStateData st = SystemState::snapshot();
  if (!st.wifiConnected) {
    connClose();
    setReg(RegState::NoNetwork, st.wifiEnabled ? "Waiting for Wi-Fi" : "Wi-Fi is off");
    return;
  }
  char t[96];
  snprintf(t, sizeof(t), "Connecting to %s...", s_cur.server);
  setReg(RegState::Connecting, t);
  Transport tr = s_regc.fellBack ? Transport::Tcp : s_cur.transport;
  char why[80];
  if (!connOpen(tr, why, sizeof(why))) {
    regFailed(why, now);
    return;
  }
  ol::sipRandomHex(rng32, nullptr, s_regc.callId, 32);
  ol::sipRandomHex(rng32, nullptr, s_regc.tag, 10);
  s_regc.cseq = 1;
  s_regc.haveCh = false;
  s_regc.nc = 0;
  s_regc.authFails = 0;
  s_regc.contactFixed = false;
  sendRegister(kRegExpires);
}

void onRegisterResponse(const ol::SipMessage &m, uint32_t now) {
  int code = m.status();
  if (code < 200 || !s_regTx.active) return;
  s_regTx.active = false;
  if (code == 401 || code == 407) {
    ol::DigestChallenge ch;
    bool proxy = false;
    if (!takeChallenge(m, ch, proxy)) {
      regFailed("server asks for an unsupported login method", now);
      return;
    }
    if (s_regc.authFails >= 1 && !ch.stale) {
      regFailed("Wrong username or password", now);
      return;
    }
    ++s_regc.authFails;
    s_regc.ch = ch;
    s_regc.proxy = proxy;
    s_regc.haveCh = true;
    s_regc.nc = 0;
    ++s_regc.cseq;
    sendRegister(s_regc.expires);
    return;
  }
  if (code == 423) {
    const char *min = m.header("Min-Expires");
    ++s_regc.cseq;
    sendRegister(min ? (uint32_t)atoi(min) : 3600);
    return;
  }
  if (code >= 300) {
    char t[80];
    snprintf(t, sizeof(t), "%s (%d)", ol::sipFailureText(code), code);
    regFailed(t, now);
    return;
  }
  s_regc.authFails = 0;
  s_regc.retryDelayMs = 30000;
  if (s_regc.expires == 0) return; // unregistered
  // where the registrar saw us from: re-register once with that contact (UDP, TCP, and TLS)
  ol::SipVia via;
  if (m.header("Via") && ol::parseVia(m.header("Via"), via) && via.received[0] &&
      via.rportValue > 0 && !s_regc.contactFixed) {
    s_regc.contactFixed = true;
    if (strcmp(via.received, contactHost()) || via.rportValue != contactPort()) {
      strlcpy(s_conn.pubIp, via.received, sizeof(s_conn.pubIp));
      s_conn.pubPort = (uint16_t)via.rportValue;
      Log::printf("sip: public address %s:%u\n", s_conn.pubIp, (unsigned)s_conn.pubPort);
      ++s_regc.cseq;
      sendRegister(kRegExpires);
      return;
    }
  }
  uint32_t exp = s_regc.expires;
  const char *e = m.header("Expires");
  if (e) exp = (uint32_t)atoi(e);
  for (int i = 0; i < m.headerCount("Contact"); ++i) {
    char v[16];
    if (ol::sipParam(m.header("Contact", i), "expires", v, sizeof(v))) {
      exp = (uint32_t)atoi(v);
      break;
    }
  }
  if (exp < 60) exp = 60;
  s_regc.refreshAtMs = now + exp * 800u; // refresh at 80 % of the lifetime
  char t[96];
  textf(t, sizeof(t), "Registered as %s@%s (%s)", s_cur.user, s_cur.server, trName(s_conn.tr));
  setReg(RegState::Registered, t);
  Log::printf("sip: registered (%s, %u s)\n", trName(s_conn.tr), (unsigned)exp);
}

// ================================================================ media
void mediaClose() {
  if (s_media.rtp >= 0) close(s_media.rtp);
  if (s_media.rtcp >= 0) close(s_media.rtcp);
  s_media.rtp = s_media.rtcp = -1;
  s_media.closeAtMs = 0;
}

// Binds the RTP/RTCP pair and learns its public address with STUN.
bool mediaOpen() {
  if (s_media.rtp >= 0) mediaClose();
  for (int i = 0; i < 20; ++i) {
    uint16_t port = (uint16_t)(kRtpPortBase + 2 * i);
    int a = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (a < 0) return false;
    sockaddr_in sa = {};
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    sa.sin_port = htons(port);
    if (bind(a, (sockaddr *)&sa, sizeof(sa)) != 0) {
      close(a);
      continue;
    }
    int b = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sa.sin_port = htons((uint16_t)(port + 1));
    if (b >= 0 && bind(b, (sockaddr *)&sa, sizeof(sa)) != 0) {
      close(b);
      b = -1;
    }
    setNonBlocking(a);
    if (b >= 0) setNonBlocking(b);
    s_media.rtp = a;
    s_media.rtcp = b;
    s_media.localPort = port;
    break;
  }
  if (s_media.rtp < 0) return false;
  strlcpy(s_media.pubIp, s_conn.pubIp[0] ? s_conn.pubIp : s_conn.localIp, sizeof(s_media.pubIp));
  s_media.pubPort = s_media.localPort;
  static sockaddr_in s_stunCache = {};
  static bool s_stunCached = false;
  if (!s_stunCached && resolve(kStunHost, kStunPort, s_stunCache)) s_stunCached = true;
  if (s_stunCached) {
    uint8_t tx[12], buf[256];
    sendStun(s_media.rtp, tx, s_stunCache);
    uint32_t t0 = millis();
    while (millis() - t0 < 180) {
      if (!waitFd(s_media.rtp, false, 180 - (millis() - t0))) break;
      int n = recv(s_media.rtp, buf, sizeof(buf), 0);
      uint32_t ip;
      uint16_t port;
      if (n > 0 && ol::stunParseBindingResponse(buf, (size_t)n, tx, ip, port)) {
        snprintf(s_media.pubIp, sizeof(s_media.pubIp), "%u.%u.%u.%u", (unsigned)(ip >> 24),
                 (unsigned)((ip >> 16) & 255), (unsigned)((ip >> 8) & 255), (unsigned)(ip & 255));
        s_media.pubPort = port;
        return true;
      }
    }
  }
  return true; // no STUN answer: offer the best address we know
}

void fmtAddr(const sockaddr_in &a, char *out, size_t cap) {
  uint32_t ip = ntohl(a.sin_addr.s_addr);
  snprintf(out, cap, "%u.%u.%u.%u:%u", (unsigned)(ip >> 24), (unsigned)((ip >> 16) & 255),
           (unsigned)((ip >> 8) & 255), (unsigned)(ip & 255), (unsigned)ntohs(a.sin_port));
}

void mediaStart(const char *ip, uint16_t port, uint16_t rtcpPort, int pt, int telPt) {
  sockaddr_in r = {};
  r.sin_family = AF_INET;
  r.sin_port = htons(port);
  inet_aton(ip, &r.sin_addr);
  sockaddr_in rc = r;
  rc.sin_port = htons(rtcpPort);
  portENTER_CRITICAL(&s_mediaMux);
  s_media.remote = r;
  s_media.remoteRtcp = rc;
  s_media.latched = false;
  s_media.pt = pt;
  s_media.telPt = telPt;
  s_media.ssrc = esp_random();
  s_media.seq = (uint16_t)esp_random();
  s_media.ts = esp_random();
  s_media.txPackets = s_media.txOctets = 0;
  s_media.dtmfKey = 0;
  s_media.dtmfEvent = -1;
  if (s_jb) s_jb->reset();
  s_media.on = true;
  portEXIT_CRITICAL(&s_mediaMux);
  s_media.rxInit = false;
  s_media.received = s_media.expectedPrior = s_media.receivedPrior = 0;
  s_media.cycles = 0;
  s_media.lsr = 0;
  s_media.zrtpSeen = false;
  s_media.rxOther = 0;
  Log::printf("sip: media: local %s:%u, offered %s:%u, sending to %s:%u\n", s_conn.localIp,
              (unsigned)s_media.localPort, s_media.pubIp, (unsigned)s_media.pubPort, ip, (unsigned)port);
  uint32_t now = millis();
  s_media.startMs = s_media.lastRtcpMs = now;
  s_media.lastRtpMs = 0;
  s_muted = false;
  AudioService::stop(); // ringback / ringtone
  AudioService::sipStart();
}

// re-INVITE: the peer moved its media; keep our stream running
void mediaRetarget(const char *ip, uint16_t port, uint16_t rtcpPort) {
  sockaddr_in r = {};
  r.sin_family = AF_INET;
  r.sin_port = htons(port);
  if (!inet_aton(ip, &r.sin_addr) || r.sin_addr.s_addr == 0) return; // 0.0.0.0 = hold: keep sending
  sockaddr_in rc = r;
  rc.sin_port = htons(rtcpPort);
  portENTER_CRITICAL(&s_mediaMux);
  s_media.remote = r;
  s_media.remoteRtcp = rc;
  s_media.latched = false;
  portEXIT_CRITICAL(&s_mediaMux);
}

void mediaStop() {
  bool was = s_media.on;
  portENTER_CRITICAL(&s_mediaMux);
  s_media.on = false;
  portEXIT_CRITICAL(&s_mediaMux);
  if (was) AudioService::sipEnd();
  if (s_media.rtp >= 0) s_media.closeAtMs = millis() + 120; // let an in-flight send finish
}

void onRtp(const uint8_t *p, size_t n, const sockaddr_in &from, uint32_t now) {
  ol::RtpHeader h;
  size_t off, len;
  if (n >= 16 && p[0] == 0x10 && !memcmp(p + 4, "ZRTP", 4)) {
    s_media.zrtpSeen = true; // the peer insists on ZRTP
    return;
  }
  if (!ol::rtpParse(p, n, h, off, len)) {
    if (s_media.on && s_media.rxOther++ == 0) {
      char a[24];
      fmtAddr(from, a, sizeof(a));
      Log::printf("sip: media: non-RTP packet (%u bytes) from %s\n", (unsigned)n, a);
    }
    return;
  }
  if (!s_media.on) return;
  if (!s_media.latched || from.sin_addr.s_addr != s_media.remote.sin_addr.s_addr ||
      from.sin_port != s_media.remote.sin_port) {
    // symmetric RTP: answer to where the peer's packets really come from (NAT)
    portENTER_CRITICAL(&s_mediaMux);
    s_media.remote = from;
    s_media.remoteRtcp = from;
    s_media.remoteRtcp.sin_port = htons((uint16_t)(ntohs(from.sin_port) + 1));
    s_media.latched = true;
    portEXIT_CRITICAL(&s_mediaMux);
    char a[24];
    fmtAddr(from, a, sizeof(a));
    Log::printf("sip: media: audio arriving from %s\n", a);
  }
  s_media.lastRtpMs = now;
  if (h.payloadType != s_media.pt) return; // telephone-events and comfort noise are not played
  // RFC 3550 A.1 sequence bookkeeping for the receiver report
  if (!s_media.rxInit || h.ssrc != s_media.rxSsrc) {
    s_media.rxInit = true;
    s_media.rxSsrc = h.ssrc;
    s_media.maxSeq = h.seq;
    s_media.baseSeq = h.seq;
    s_media.cycles = 0;
    s_media.received = 0;
    s_media.expectedPrior = s_media.receivedPrior = 0;
  } else {
    uint16_t delta = (uint16_t)(h.seq - s_media.maxSeq);
    if (delta < 3000) {
      if (h.seq < s_media.maxSeq) s_media.cycles += 65536;
      s_media.maxSeq = h.seq;
    }
  }
  ++s_media.received;
  portENTER_CRITICAL(&s_mediaMux);
  if (s_jb) s_jb->push(h.timestamp, p + off, len, now);
  portEXIT_CRITICAL(&s_mediaMux);
}

void sendRtcp(uint32_t now) {
  if (s_media.rtcp < 0 || !s_media.on) return;
  ol::RtcpReportBlock b = {};
  ol::RtcpReportBlock *bp = nullptr;
  if (s_media.rxInit) {
    uint32_t ext = s_media.cycles + s_media.maxSeq;
    uint32_t expected = ext - s_media.baseSeq + 1;
    uint32_t lost = expected > s_media.received ? expected - s_media.received : 0;
    uint32_t expInt = expected - s_media.expectedPrior, recInt = s_media.received - s_media.receivedPrior;
    s_media.expectedPrior = expected;
    s_media.receivedPrior = s_media.received;
    uint32_t lostInt = expInt > recInt ? expInt - recInt : 0;
    b.ssrc = s_media.rxSsrc;
    b.fractionLost = (uint8_t)(expInt ? (lostInt << 8) / expInt : 0);
    b.cumulativeLost = lost > 0x7fffff ? 0x7fffff : lost;
    b.highestSeq = ext;
    portENTER_CRITICAL(&s_mediaMux);
    b.jitter = s_jb ? s_jb->jitterSamples() : 0;
    portEXIT_CRITICAL(&s_mediaMux);
    b.lsr = s_media.lsr;
    b.dlsr = s_media.lsr ? (uint32_t)(((uint64_t)(now - s_media.lsrRecvMs) << 16) / 1000) : 0;
    bp = &b;
  }
  // NTP time from the wall clock (only used by the peer for round-trip estimates)
  timeval tv;
  gettimeofday(&tv, nullptr);
  uint64_t ntp = ((uint64_t)((uint32_t)tv.tv_sec + 2208988800u) << 32) | (((uint64_t)tv.tv_usec << 32) / 1000000u);
  char cname[80];
  textf(cname, sizeof(cname), "%s@%s", s_cur.user, s_cur.server);
  uint8_t pkt[160];
  size_t n = ol::rtcpBuildReport(pkt, sizeof(pkt), s_media.ssrc, s_media.txPackets > 0, ntp, s_media.ts,
                                 s_media.txPackets, s_media.txOctets, bp, cname);
  sockaddr_in to;
  portENTER_CRITICAL(&s_mediaMux);
  to = s_media.remoteRtcp;
  portEXIT_CRITICAL(&s_mediaMux);
  if (n) sendto(s_media.rtcp, pkt, n, 0, (const sockaddr *)&to, sizeof(to));
}

void readMedia(uint32_t now) {
  uint8_t buf[600];
  for (int i = 0; i < 16 && s_media.rtp >= 0; ++i) {
    sockaddr_in from;
    socklen_t fl = sizeof(from);
    int n = recvfrom(s_media.rtp, buf, sizeof(buf), 0, (sockaddr *)&from, &fl);
    if (n <= 0) break;
    if (ol::rtcpIsPacket(buf, (size_t)n)) {
      uint32_t ssrc, mid;
      if (ol::rtcpParseSr(buf, (size_t)n, ssrc, mid)) {
        s_media.lsr = mid;
        s_media.lsrRecvMs = now;
      }
      continue;
    }
    onRtp(buf, (size_t)n, from, now);
  }
  for (int i = 0; i < 4 && s_media.rtcp >= 0; ++i) {
    int n = recv(s_media.rtcp, buf, sizeof(buf), 0);
    if (n <= 0) break;
    uint32_t ssrc, mid;
    if (ol::rtcpParseSr(buf, (size_t)n, ssrc, mid)) {
      s_media.lsr = mid;
      s_media.lsrRecvMs = now;
    }
  }
}

// ================================================================ calls
void resetCall() {
  memset(s_call, 0, sizeof(CallCtx));
  s_call->st = CallState::Idle;
  s_call->pt = 0;
  s_call->telPt = -1;
}

void endCall(const char *reason) {
  if (!s_call || s_call->st == CallState::Idle) return;
  mediaStop();
  AudioService::stop();
  s_invTx.active = false;
  s_ansTx.active = false;
  SipService::CallEnd *e = static_cast<SipService::CallEnd *>(EventBus::alloc(sizeof(SipService::CallEnd)));
  if (e) {
    e->incoming = s_call->incoming;
    e->answered = s_call->answeredMs != 0;
    e->missed = s_call->incoming && !e->answered && !s_call->declined;
    e->durationSec = e->answered ? (millis() - s_call->answeredMs) / 1000 : 0;
    strlcpy(e->peerUri, s_call->peerUri, sizeof(e->peerUri));
    strlcpy(e->peerName, s_call->peerName, sizeof(e->peerName));
    strlcpy(e->reason, reason, sizeof(e->reason));
    UiEvent ev;
    ev.type = EventType::SipCallEnded;
    ev.payload = e;
    EventBus::postUi(ev, 20);
  }
  Log::printf("sip: call ended: %s\n", reason);
  if (!s_call->incoming && (s_call->st == CallState::Calling || s_call->st == CallState::Ringing) && s_zombie) {
    memcpy(s_zombie, s_call, sizeof(CallCtx));
    s_zombieOn = true;
    s_zombieUntil = millis() + kTimerB;
  }
  resetCall();
  publishCall();
}

void peerFromHeader(const char *hdr) {
  char uri[160];
  if (!ol::sipUriOf(hdr, uri, sizeof(uri))) uri[0] = 0;
  strlcpy(s_call->peerUri, uri, sizeof(s_call->peerUri));
  if (!ol::sipDisplayName(hdr, s_call->peerName, sizeof(s_call->peerName))) {
    ol::SipUri u;
    if (ol::parseSipUri(uri, u) && u.user[0]) strlcpy(s_call->peerName, u.user, sizeof(s_call->peerName));
    else strlcpy(s_call->peerName, uri, sizeof(s_call->peerName));
  }
  char clean[48];
  ol::sanitizeText(s_call->peerName, clean, sizeof(clean));
  strlcpy(s_call->peerName, clean, sizeof(s_call->peerName));
}

// Collects Record-Route entries; reverse = UAC order.
void buildRouteSet(const ol::SipMessage &m, bool reverse) {
  char entries[6][160];
  int n = 0;
  for (int i = 0; i < m.headerCount("Record-Route") && n < 6; ++i) {
    const char *v = m.header("Record-Route", i);
    while (v && *v && n < 6) {
      if (!ol::sipFirstValue(v, entries[n], sizeof(entries[n]))) break;
      ++n;
      // skip to the next top-level comma
      bool inAngle = false;
      while (*v && (inAngle || *v != ',')) {
        if (*v == '<') inAngle = true;
        else if (*v == '>') inAngle = false;
        ++v;
      }
      if (*v == ',') ++v;
    }
  }
  s_call->routes[0] = 0;
  for (int i = 0; i < n; ++i) {
    const char *e = entries[reverse ? n - 1 - i : i];
    if (i) strlcat(s_call->routes, ", ", sizeof(s_call->routes));
    strlcat(s_call->routes, e, sizeof(s_call->routes));
  }
}

size_t buildSdpFor(int pt, int telPt, char *out, size_t cap) {
  int pts[2];
  int count = 0;
  if (pt < 0) {
    pts[count++] = 0;
    pts[count++] = 8;
  } else {
    pts[count++] = pt;
  }
  return ol::buildSdp(out, cap, s_media.pubIp, s_media.pubPort, s_call->sdpSession, s_call->sdpVersion, pts, count,
                      telPt);
}

size_t buildInDialog(const char *method, uint32_t cseq, char *out) {
  char branch[24];
  ol::sipNewBranch(rng32, nullptr, branch);
  ol::SipWriter w(out, kMsgMax);
  w.requestLine(method, s_call->target[0] ? s_call->target : s_call->ruri);
  addVia(w, branch);
  w.header("Max-Forwards", "70");
  if (s_call->routes[0]) w.header("Route", s_call->routes);
  w.header("From", s_call->localHdr);
  w.header("To", s_call->remoteHdr);
  w.header("Call-ID", s_call->callId);
  w.headerf("CSeq", "%u %s", (unsigned)cseq, method);
  w.header("User-Agent", kUserAgent);
  return w.finish();
}

void sendBye(const char *reason) {
  s_call->localCseq = (s_call->localCseq > s_call->invCseq ? s_call->localCseq : s_call->invCseq) + 1;
  size_t n = buildInDialog("BYE", s_call->localCseq, s_byeTx.buf);
  if (n) txStart(s_byeTx, n, false, kTimerB);
  endCall(reason);
}

size_t buildInvite(char *out) {
  ol::sipNewBranch(rng32, nullptr, s_call->invBranch);
  char sdp[700];
  size_t sl = buildSdpFor(-1, 101, sdp, sizeof(sdp));
  ol::SipWriter w(out, kMsgMax);
  w.requestLine("INVITE", s_call->ruri);
  addVia(w, s_call->invBranch);
  w.header("Max-Forwards", "70");
  w.header("From", s_call->localHdr);
  w.headerf("To", "<%s>", s_call->ruri);
  w.header("Call-ID", s_call->callId);
  w.headerf("CSeq", "%u INVITE", (unsigned)s_call->invCseq);
  addContact(w);
  w.header("Allow", kAllow);
  w.header("User-Agent", kUserAgent);
  if (s_call->haveCh) addAuth(w, s_call->ch, s_call->proxy, s_call->nc, "INVITE", s_call->ruri);
  return w.finish("application/sdp", sdp, sl);
}

void startOutgoing(const char *target, uint32_t now) {
  resetCall();
  s_call->st = CallState::Calling;
  strlcpy(s_call->ruri, target, sizeof(s_call->ruri));
  strlcpy(s_call->peerUri, target, sizeof(s_call->peerUri));
  ol::SipUri u;
  strlcpy(s_call->peerName, ol::parseSipUri(target, u) && u.user[0] ? u.user : target, sizeof(s_call->peerName));
  publishCall();
  if (s_conn.fd < 0) {
    char why[80];
    if (!connOpen(s_regc.fellBack ? Transport::Tcp : s_cur.transport, why, sizeof(why))) {
      endCall(why);
      return;
    }
  }
  if (!mediaOpen()) {
    endCall("No free audio port");
    return;
  }
  ol::sipRandomHex(rng32, nullptr, s_call->callId, 32);
  ol::sipRandomHex(rng32, nullptr, s_call->localTag, 10);
  SysSettings set = Settings::get();
  char nick[20];
  ol::sanitizeText(set.nick, nick, sizeof(nick));
  for (char *c = nick; *c; ++c)
    if (*c == '"' || *c == '\\') *c = ' ';
  snprintf(s_call->localHdr, sizeof(s_call->localHdr), "\"%s\" <sip:%s@%s>;tag=%s", nick, s_cur.user,
           s_cur.server, s_call->localTag);
  s_call->invCseq = 1;
  s_call->sdpSession = esp_random() & 0x7fffffff;
  s_call->sdpVersion = 1;
  s_call->startMs = now;
  size_t n = buildInvite(s_invTx.buf);
  if (!n) {
    endCall("Address too long");
    return;
  }
  Log::printf("sip: calling %s\n", target);
  txStart(s_invTx, n, true, kTimerB);
}

void sendAck2xx() {
  size_t n = buildInDialog("ACK", s_call->invCseq, s_tx);
  if (n) connSend(s_tx, n);
}

// ACK for a non-2xx final response to one of our INVITEs (RFC 3261 17.1.1.3):
// the response carries everything needed (our Via with the INVITE's branch,
// From, To with the peer's tag, Call-ID, CSeq) and To's URI is the INVITE's
// request URI, so this also works after the call context is gone.
void ackNon2xx(const ol::SipMessage &m) {
  const char *to = m.header("To"), *from = m.header("From"), *via = m.header("Via"), *cid = m.callId();
  uint32_t cs = 0;
  char meth[16];
  char ruri[160];
  if (!to || !from || !via || !cid || !m.cseq(cs, meth, sizeof(meth)) || !ol::sipUriOf(to, ruri, sizeof(ruri))) return;
  char top[256];
  ol::sipFirstValue(via, top, sizeof(top));
  ol::SipWriter w(s_tx, kMsgMax);
  w.requestLine("ACK", ruri);
  w.header("Via", top);
  w.header("Max-Forwards", "70");
  w.header("From", from);
  w.header("To", to);
  w.header("Call-ID", cid);
  w.headerf("CSeq", "%u ACK", (unsigned)cs);
  size_t n = w.finish();
  if (n) connSend(s_tx, n);
}

void sendCancel() {
  ol::SipWriter w(s_byeTx.buf, kMsgMax);
  w.requestLine("CANCEL", s_call->ruri);
  addVia(w, s_call->invBranch);
  w.header("Max-Forwards", "70");
  w.header("From", s_call->localHdr);
  w.headerf("To", "<%s>", s_call->ruri);
  w.header("Call-ID", s_call->callId);
  w.headerf("CSeq", "%u CANCEL", (unsigned)s_call->invCseq);
  w.header("User-Agent", kUserAgent);
  size_t n = w.finish();
  if (n) txStart(s_byeTx, n, false, kTimerB);
  s_call->cancelSent = true;
}

// SDP checks shared by offers and answers; false + why if the call cannot go on.
bool acceptableSdp(const ol::SdpAudio &a, int &pt, char *why, size_t cap) {
  if (a.secureProfile) {
    strlcpy(why, "Peer requires encryption: set Media encryption to None in Linphone", cap);
    return false;
  }
  pt = ol::sdpChooseG711(a);
  if (pt < 0) {
    strlcpy(why, "Peer offers no G.711 codec: enable PCMU or PCMA in Linphone", cap);
    return false;
  }
  return true;
}

void onInviteResponse(const ol::SipMessage &m, uint32_t now) {
  uint32_t cs = 0;
  char meth[16];
  if (!m.cseq(cs, meth, sizeof(meth)) || cs != s_call->invCseq) return;
  int code = m.status();
  if (code < 200) {
    s_invTx.provisional = true; // stop retransmitting; wait for the final answer
    s_invTx.deadlineMs = now + kAnswerTimeoutMs + 10000;
    if (s_call->cancelPending && !s_call->cancelSent) {
      sendCancel();
      return;
    }
    if ((code == 180 || code == 183) && s_call->st == CallState::Calling) {
      s_call->st = CallState::Ringing;
      s_call->ringDeadline = now + kAnswerTimeoutMs;
      AudioService::loopSequence(SoundId::Ringback);
      publishCall();
    }
    return;
  }
  if (code < 300) {
    if (s_call->st == CallState::Active) { // retransmitted 2xx: our ACK got lost
      sendAck2xx();
      return;
    }
    s_invTx.active = false;
    const char *to = m.header("To");
    strlcpy(s_call->remoteHdr, to ? to : "", sizeof(s_call->remoteHdr));
    const char *contact = m.header("Contact");
    if (!contact || !ol::sipUriOf(contact, s_call->target, sizeof(s_call->target)))
      strlcpy(s_call->target, s_call->ruri, sizeof(s_call->target));
    buildRouteSet(m, true);
    sendAck2xx();
    if (s_call->cancelPending) {
      sendBye("Call cancelled");
      return;
    }
    ol::SdpAudio a;
    int pt = -1;
    char why[96];
    if (!m.body() || !ol::parseSdp(m.body(), m.bodyLen(), a)) {
      sendBye("Peer sent no audio description");
      return;
    }
    if (!acceptableSdp(a, pt, why, sizeof(why))) {
      sendBye(why);
      return;
    }
    s_call->pt = pt;
    s_call->telPt = a.telephoneEventPt;
    s_call->st = CallState::Active;
    s_call->answeredMs = now;
    mediaStart(a.addr, a.port, a.rtcpPort, pt, a.telephoneEventPt);
    publishCall();
    Log::printf("sip: connected (%s)\n", pt == 8 ? "PCMA" : "PCMU");
    return;
  }
  // final failure
  s_invTx.active = false;
  ackNon2xx(m);
  if ((code == 401 || code == 407) && !s_call->authTried) {
    ol::DigestChallenge ch;
    bool proxy = false;
    if (takeChallenge(m, ch, proxy)) {
      s_call->authTried = true;
      s_call->ch = ch;
      s_call->proxy = proxy;
      s_call->haveCh = true;
      s_call->nc = 0;
      ++s_call->invCseq;
      size_t n = buildInvite(s_invTx.buf);
      if (n) {
        txStart(s_invTx, n, true, kTimerB);
        return;
      }
    }
  }
  char why[96];
  if (code == 487 && s_call->cancelSent) strlcpy(why, "Call cancelled", sizeof(why));
  else snprintf(why, sizeof(why), "%s", ol::sipFailureText(code));
  endCall(why);
}

// Late answers to an INVITE the user already gave up on: cancel it once it is
// ringing, acknowledge a rejection, or ACK + BYE an answer that crossed our cancel.
void onZombieResponse(const ol::SipMessage &m) {
  CallCtx *live = s_call;
  s_call = s_zombie;
  int code = m.status();
  if (code < 200) {
    if (!s_call->cancelSent) sendCancel();
  } else if (code < 300) {
    const char *to = m.header("To");
    strlcpy(s_call->remoteHdr, to ? to : "", sizeof(s_call->remoteHdr));
    const char *contact = m.header("Contact");
    if (!contact || !ol::sipUriOf(contact, s_call->target, sizeof(s_call->target)))
      strlcpy(s_call->target, s_call->ruri, sizeof(s_call->target));
    buildRouteSet(m, true);
    sendAck2xx();
    size_t n = buildInDialog("BYE", s_call->invCseq + 1, s_byeTx.buf);
    if (n) txStart(s_byeTx, n, false, kTimerB);
    s_zombieOn = false;
  } else {
    ackNon2xx(m);
    s_zombieOn = false;
  }
  s_call = live;
}

void postMsgAck(const char *peerUri, uint32_t seq, bool ok) {
  SipChatStore::setState(peerUri, seq, ok ? 1 : 2);
  UiEvent ev;
  ev.type = EventType::SipMsgAck;
  ev.requestId = seq;
  ev.i0 = ok ? 1 : 0;
  ev.payload = EventBus::dupString(peerUri);
  EventBus::postUi(ev, 20);
}

void sendSipMessagePacket() {
  char branch[24];
  ol::sipNewBranch(rng32, nullptr, branch);
  ol::SipWriter w(s_msgTx.buf, kMsgMax);
  w.requestLine("MESSAGE", s_msg.ruri);
  addVia(w, branch);
  w.header("Max-Forwards", "70");
  w.headerf("From", "<sip:%s@%s>;tag=%s", s_cur.user, s_cur.server, s_msg.tag);
  w.headerf("To", "<%s>", s_msg.ruri);
  w.header("Call-ID", s_msg.callId);
  w.headerf("CSeq", "%u MESSAGE", (unsigned)s_msg.cseq);
  w.header("User-Agent", kUserAgent);
  if (s_msg.haveCh) addAuth(w, s_msg.ch, s_msg.proxy, s_msg.nc, "MESSAGE", s_msg.ruri);
  size_t n = w.finish("text/plain; charset=utf-8", s_msg.text, strlen(s_msg.text));
  if (!n) {
    s_msg.active = false;
    postMsgAck(s_msg.ruri, s_msg.seq, false);
    return;
  }
  txStart(s_msgTx, n, false, 12000);
}

void doSendMessage(const char *uri, const char *text, uint32_t seq) {
  if (s_msg.active) {
    postMsgAck(uri, seq, false);
    return;
  }
  if (s_reg != RegState::Registered || s_conn.fd < 0) {
    postMsgAck(uri, seq, false);
    return;
  }
  s_msg = MsgCtx{};
  s_msg.active = true;
  s_msg.seq = seq;
  s_msg.cseq = 1;
  strlcpy(s_msg.ruri, uri, sizeof(s_msg.ruri));
  strlcpy(s_msg.text, text, sizeof(s_msg.text));
  char rnd[24];
  ol::sipRandomHex(rng32, nullptr, rnd, 16);
  snprintf(s_msg.callId, sizeof(s_msg.callId), "%s@%s", rnd, s_conn.localIp[0] ? s_conn.localIp : "pocketlume");
  ol::sipRandomHex(rng32, nullptr, s_msg.tag, 10);
  sendSipMessagePacket();
}

void onMessageResponse(const ol::SipMessage &m) {
  if (!s_msg.active) return;
  int st = m.status();
  if (st < 200) return;
  s_msgTx.active = false;
  if ((st == 401 || st == 407) && !s_msg.authTried) {
    const char *hdr = st == 407 ? m.header("Proxy-Authenticate") : m.header("WWW-Authenticate");
    if (hdr && ol::parseDigestChallenge(hdr, s_msg.ch)) {
      s_msg.haveCh = true;
      s_msg.proxy = (st == 407);
      s_msg.nc = 1;
      s_msg.authTried = true;
      ++s_msg.cseq;
      sendSipMessagePacket();
      return;
    }
  }
  bool ok = (st >= 200 && st < 300);
  char uri[128];
  strlcpy(uri, s_msg.ruri, sizeof(uri));
  uint32_t seq = s_msg.seq;
  s_msg.active = false;
  postMsgAck(uri, seq, ok);
}

void onIncomingMessage(const ol::SipMessage &m) {
  sendResponse(m, 200);
  const char *cid = m.callId() ? m.callId() : "";
  uint32_t cs = 0;
  char cm[16] = "";
  m.cseq(cs, cm, sizeof(cm));
  char key[80];
  snprintf(key, sizeof(key), "%s/%u", cid, (unsigned)cs);
  for (int i = 0; i < 4; ++i)
    if (!strcmp(s_rxMsgKeys[i], key)) return; // retransmission
  strlcpy(s_rxMsgKeys[s_rxMsgKeyIdx], key, sizeof(s_rxMsgKeys[0]));
  s_rxMsgKeyIdx = (s_rxMsgKeyIdx + 1) & 3;

  const char *ct = m.header("Content-Type");
  Log::printf("sip: incoming MESSAGE ct=%s len=%u\n", ct ? ct : "(none)", (unsigned)m.bodyLen());
  if (!m.body() || m.bodyLen() == 0) return;

  const char *payload = m.body();
  size_t payloadLen = m.bodyLen();
  if (ct && strncasecmp(ct, "message/cpim", 12) == 0) {
    // RFC 3862 CPIM envelope (used by Linphone mobile/desktop):
    // <outer headers>\r\n\r\n<inner headers>\r\n\r\n<plain text body>
    const char *end = payload + payloadLen;
    auto findBlank = [](const char *p, const char *e) -> const char * {
      for (const char *q = p; q + 1 < e; ++q) {
        if (q + 3 < e && q[0] == '\r' && q[1] == '\n' && q[2] == '\r' && q[3] == '\n') return q + 4;
        if (q[0] == '\n' && q[1] == '\n') return q + 2;
      }
      return nullptr;
    };
    const char *inner = findBlank(payload, end);
    if (!inner || inner >= end) return;
    const char *body = findBlank(inner, end);
    if (!body || body >= end) return;
    // Check inner Content-Type: only accept text/plain (skip imdn delivery receipts, etc.)
    bool innerText = true;
    for (const char *line = inner; line < body; ) {
      const char *nl = static_cast<const char *>(memchr(line, '\n', (size_t)(body - line)));
      size_t ll = nl ? (size_t)(nl - line) : (size_t)(body - line);
      if (ll >= 13 && strncasecmp(line, "Content-Type:", 13) == 0) {
        const char *v = line + 13;
        while (v < line + ll && (*v == ' ' || *v == '\t')) ++v;
        innerText = (size_t)(line + ll - v) >= 10 && strncasecmp(v, "text/plain", 10) == 0;
        break;
      }
      if (!nl) break;
      line = nl + 1;
    }
    if (!innerText) return;
    payload = body;
    payloadLen = (size_t)(end - body);
  } else if (ct && strncasecmp(ct, "text/plain", 10) != 0) {
    return;
  }

  const char *from = m.header("From");
  if (!from) return;
  char rawUri[128] = "";
  if (!ol::sipUriOf(from, rawUri, sizeof(rawUri))) return;
  char normUri[128] = "";
  if (!ol::sipNormalizeTarget(rawUri, s_cur.server, normUri, sizeof(normUri))) strlcpy(normUri, rawUri, sizeof(normUri));

  char disp[48] = "";
  Contact c;
  if (ContactsStore::findBySip(normUri, c)) strlcpy(disp, c.name, sizeof(disp));
  else if (!ol::sipDisplayName(from, disp, sizeof(disp)) || !disp[0]) ol::sipShortAddress(normUri, disp, sizeof(disp));

  char rawBody[600];
  size_t bl = payloadLen < sizeof(rawBody) - 1 ? payloadLen : sizeof(rawBody) - 1;
  memcpy(rawBody, payload, bl);
  rawBody[bl] = '\0';
  char clean[512];
  ol::sanitizeText(rawBody, clean, sizeof(clean));
  if (!clean[0]) return;

  uint32_t ts = (uint32_t)TimeService::now();
  uint32_t seq = SipChatStore::nextSeq();
  SipChatMsg sm = {};
  strlcpy(sm.peerUri, normUri, sizeof(sm.peerUri));
  strlcpy(sm.peerName, disp, sizeof(sm.peerName));
  sm.seq = seq;
  sm.ts = ts;
  sm.outgoing = false;
  sm.state = 1;
  strlcpy(sm.text, clean, sizeof(sm.text));
  SipChatStore::append(sm);

  auto *evMsg = static_cast<SipService::TextMsg *>(EventBus::alloc(sizeof(SipService::TextMsg)));
  if (!evMsg) return;
  strlcpy(evMsg->peerUri, normUri, sizeof(evMsg->peerUri));
  strlcpy(evMsg->peerName, disp, sizeof(evMsg->peerName));
  strlcpy(evMsg->text, clean, sizeof(evMsg->text));
  evMsg->ts = ts;
  evMsg->seq = seq;
  evMsg->outgoing = false;
  evMsg->state = 1;
  UiEvent ev;
  ev.type = EventType::SipMessage;
  ev.payload = evMsg;
  ev.len = sizeof(SipService::TextMsg);
  EventBus::postUi(ev, 20);
}

void handleResponse(const ol::SipMessage &m, uint32_t now) {
  uint32_t cs = 0;
  char meth[16] = "";
  m.cseq(cs, meth, sizeof(meth));
  const char *cid = m.callId();
  if (!cid) return;
  if (!strcmp(cid, s_regc.callId) && !strcmp(meth, "REGISTER")) {
    onRegisterResponse(m, now);
    return;
  }
  if (s_msg.active && !strcmp(cid, s_msg.callId) && !strcmp(meth, "MESSAGE")) {
    onMessageResponse(m);
    return;
  }
  if (s_zombieOn && !strcmp(cid, s_zombie->callId) && !strcmp(meth, "INVITE")) {
    onZombieResponse(m);
    return;
  }
  if (!s_call || strcmp(cid, s_call->callId)) {
    if (m.status() >= 200 && (!strcmp(meth, "BYE") || !strcmp(meth, "CANCEL"))) s_byeTx.active = false;
    else if (m.status() >= 300 && !strcmp(meth, "INVITE")) ackNon2xx(m);
    return;
  }
  if (!strcmp(meth, "INVITE")) onInviteResponse(m, now);
  else if ((!strcmp(meth, "BYE") || !strcmp(meth, "CANCEL")) && m.status() >= 200) s_byeTx.active = false;
}

// ---- incoming requests
void rememberFinal(const ol::SipMessage &m, const char *buf, size_t n) {
  uint32_t cs = 0;
  char meth[16];
  m.cseq(cs, meth, sizeof(meth));
  snprintf(s_lastRespKey, sizeof(s_lastRespKey), "%s/%u", m.callId() ? m.callId() : "", (unsigned)cs);
  s_lastRespLen = n < kMsgMax ? n : 0;
  if (s_lastRespLen) memcpy(s_lastResp, buf, n);
}

void rejectInvite(const ol::SipMessage &m, int code) {
  char tag[12];
  ol::sipRandomHex(rng32, nullptr, tag, 10);
  size_t n = respondTo(m, code, tag, s_tx, kMsgMax);
  if (!n) return;
  connSend(s_tx, n);
  rememberFinal(m, s_tx, n);
}

// Response to the call's INVITE from the stored header block.
size_t buildCallResponse(int code, bool withSdp, char *out) {
  ol::SipWriter w(out, kMsgMax);
  w.statusLine(code);
  w.headerf(nullptr, "%s", s_call->respHdrs);
  if (code >= 180 && code < 300) addContact(w);
  if (code == 200) w.header("Allow", kAllow);
  w.header("User-Agent", kUserAgent);
  if (withSdp) {
    char sdp[700];
    size_t sl = buildSdpFor(s_call->pt, s_call->telPt, sdp, sizeof(sdp));
    return w.finish("application/sdp", sdp, sl);
  }
  return w.finish();
}

void sendCallResponse(int code) {
  bool sdp = code == 200;
  size_t n = buildCallResponse(code, sdp, code == 200 ? s_ansTx.buf : s_tx);
  if (!n) return;
  if (code == 200) {
    txStart(s_ansTx, n, false, kTimerB); // retransmitted until the ACK arrives
    memcpy(s_lastResp, s_ansTx.buf, n);
    s_lastRespLen = n;
  } else {
    connSend(s_tx, n);
    if (code >= 300) {
      memcpy(s_lastResp, s_tx, n);
      s_lastRespLen = n;
    }
  }
  if (code >= 200) snprintf(s_lastRespKey, sizeof(s_lastRespKey), "%s/%u", s_call->callId, (unsigned)s_call->inCseq);
}

void onNewInvite(const ol::SipMessage &m, uint32_t now) {
  // busy: another SIP call or an ESP-NOW intercom call
  if ((s_call && s_call->st != CallState::Idle) || ChatService::callState() != ChatService::CallState::Idle) {
    rejectInvite(m, 486);
    return;
  }
  resetCall();
  s_call->incoming = true;
  peerFromHeader(m.header("From") ? m.header("From") : "");
  strlcpy(s_call->callId, m.callId() ? m.callId() : "", sizeof(s_call->callId));
  char meth[16];
  m.cseq(s_call->inCseq, meth, sizeof(meth));
  ol::sipRandomHex(rng32, nullptr, s_call->localTag, 10);
  strlcpy(s_call->remoteHdr, m.header("From") ? m.header("From") : "", sizeof(s_call->remoteHdr));
  snprintf(s_call->localHdr, sizeof(s_call->localHdr), "%s;tag=%s", m.header("To") ? m.header("To") : "",
           s_call->localTag);
  const char *contact = m.header("Contact");
  if (!contact || !ol::sipUriOf(contact, s_call->target, sizeof(s_call->target))) s_call->target[0] = 0;
  buildRouteSet(m, false);
  // header block echoed in every response to this INVITE
  ol::SipWriter hw(s_call->respHdrs, sizeof(s_call->respHdrs));
  for (int i = 0; i < m.headerCount("Via"); ++i) hw.header("Via", m.header("Via", i));
  hw.header("From", s_call->remoteHdr);
  hw.header("To", s_call->localHdr);
  hw.header("Call-ID", s_call->callId);
  hw.headerf("CSeq", "%u INVITE", (unsigned)s_call->inCseq);
  for (int i = 0; i < m.headerCount("Record-Route"); ++i) hw.header("Record-Route", m.header("Record-Route", i));
  if (!hw.ok()) {
    Log::printf("sip: incoming INVITE rejected 500 (headers too large)\n");
    rejectInvite(m, 500);
    resetCall();
    return;
  }
  size_t hl = strlen(s_call->respHdrs);
  if (hl >= 2) s_call->respHdrs[hl - 2] = 0; // headerf(nullptr) adds the final CRLF back

  char why[96];
  int pt = -1;
  s_call->haveOffer = m.body() && m.bodyLen() && ol::parseSdp(m.body(), m.bodyLen(), s_call->offer);
  if (s_call->haveOffer && !acceptableSdp(s_call->offer, pt, why, sizeof(why))) {
    Log::printf("sip: incoming INVITE rejected 488: %s\n", why);
    s_call->st = CallState::Incoming; // so endCall reports it
    sendCallResponse(488);
    s_call->declined = true;
    endCall(why);
    return;
  }
  s_call->pt = s_call->haveOffer ? pt : -1;
  s_call->telPt = s_call->haveOffer ? s_call->offer.telephoneEventPt : 101;
  s_call->sdpSession = esp_random() & 0x7fffffff;
  s_call->sdpVersion = 1;
  s_call->startMs = now;
  s_call->ringDeadline = now + kRingTimeoutMs;
  s_call->st = CallState::Incoming;
  sendCallResponse(100);
  if (!mediaOpen()) {
    sendCallResponse(500);
    endCall("No free audio port");
    return;
  }
  sendCallResponse(180);
  Log::printf("sip: incoming call from %s\n", s_call->peerUri);
  publishCall();
  SipService::CallInfo *ci = static_cast<SipService::CallInfo *>(EventBus::alloc(sizeof(SipService::CallInfo)));
  if (ci) {
    ci->state = CallState::Incoming;
    ci->incoming = true;
    strlcpy(ci->peerUri, s_call->peerUri, sizeof(ci->peerUri));
    strlcpy(ci->peerName, s_call->peerName, sizeof(ci->peerName));
    UiEvent ev;
    ev.type = EventType::SipIncoming;
    ev.payload = ci;
    EventBus::postUi(ev, 20);
  }
}

void doAnswer(uint32_t now) {
  if (!s_call || s_call->st != CallState::Incoming) return; // (late offer: pt < 0, the 200 offers both)
  s_call->st = CallState::Active;
  s_call->answeredMs = now;
  sendCallResponse(200);
  if (s_call->haveOffer)
    mediaStart(s_call->offer.addr, s_call->offer.port, s_call->offer.rtcpPort, s_call->pt, s_call->telPt);
  publishCall();
}

void handleRequest(const ol::SipMessage &m, uint32_t now) {
  const char *meth = m.method();
  const char *cid = m.callId() ? m.callId() : "";
  bool ours = s_call && s_call->st != CallState::Idle && !strcmp(cid, s_call->callId);
  uint32_t cs = 0;
  char cm[16];
  m.cseq(cs, cm, sizeof(cm));
  if (!strcmp(meth, "INVITE")) {
    char key[80];
    snprintf(key, sizeof(key), "%s/%u", cid, (unsigned)cs);
    if (!strcmp(key, s_lastRespKey) && s_lastRespLen) { // retransmission of an INVITE we answered
      connSend(s_lastResp, s_lastRespLen);
      return;
    }
    char tag[8];
    if (ours && m.header("To") && ol::sipParam(m.header("To"), "tag", tag, sizeof(tag))) {
      // re-INVITE (session refresh, hold): keep our media, follow a moved peer
      ol::SdpAudio a;
      if (m.body() && ol::parseSdp(m.body(), m.bodyLen(), a) && a.port) mediaRetarget(a.addr, a.port, a.rtcpPort);
      ++s_call->sdpVersion;
      char sdp[700];
      size_t sl = buildSdpFor(s_call->pt, s_call->telPt, sdp, sizeof(sdp));
      ol::SipWriter w(s_tx, kMsgMax);
      w.statusLine(200);
      for (int i = 0; i < m.headerCount("Via"); ++i) w.header("Via", m.header("Via", i));
      w.header("From", m.header("From") ? m.header("From") : "");
      w.header("To", m.header("To"));
      w.header("Call-ID", cid);
      w.header("CSeq", m.header("CSeq") ? m.header("CSeq") : "");
      addContact(w);
      w.header("Allow", kAllow);
      size_t n = w.finish("application/sdp", sdp, sl);
      if (n) connSend(s_tx, n);
      return;
    }
    if (ours) { // the caller repeats its INVITE while we ring
      if (s_call->st == CallState::Incoming) sendCallResponse(180);
      return;
    }
    onNewInvite(m, now);
    return;
  }
  if (!strcmp(meth, "ACK")) {
    if (ours && s_ansTx.active) {
      s_ansTx.active = false;
      if (!s_call->haveOffer) { // late offer: the ACK carries the answer
        ol::SdpAudio a;
        int pt = -1;
        char why[96];
        if (!m.body() || !ol::parseSdp(m.body(), m.bodyLen(), a)) {
          sendBye("Peer sent no audio description");
        } else if (!acceptableSdp(a, pt, why, sizeof(why))) {
          sendBye(why);
        } else {
          s_call->pt = pt;
          s_call->telPt = a.telephoneEventPt;
          mediaStart(a.addr, a.port, a.rtcpPort, pt, a.telephoneEventPt);
          publishCall();
        }
      }
    }
    return;
  }
  if (!strcmp(meth, "CANCEL")) {
    if (ours && s_call->incoming && s_call->st == CallState::Incoming && cs == s_call->inCseq) {
      sendResponse(m, 200);
      sendCallResponse(487);
      endCall("Missed call");
    } else {
      sendResponse(m, 481);
    }
    return;
  }
  if (!strcmp(meth, "BYE")) {
    if (!ours) {
      sendResponse(m, 481);
      return;
    }
    sendResponse(m, 200);
    char why[96] = "Call ended";
    const char *reason = m.header("Reason");
    char text[80];
    if (reason && ol::sipParam(reason, "text", text, sizeof(text)) && text[0]) {
      ol::sanitizeText(text, why, sizeof(why));
    }
    if (s_media.zrtpSeen && s_media.received == 0)
      strlcpy(why, "Peer requires encryption: set Media encryption to None in Linphone", sizeof(why));
    endCall(why);
    return;
  }
  if (!strcmp(meth, "OPTIONS")) {
    const char *extra[2] = {"Allow: INVITE, ACK, CANCEL, BYE, OPTIONS, INFO, MESSAGE",
                            "Accept: application/sdp, text/plain"};
    size_t n = respondTo(m, 200, nullptr, s_tx, kMsgMax, extra, 2);
    if (n) connSend(s_tx, n);
    return;
  }
  if (!strcmp(meth, "MESSAGE")) {
    onIncomingMessage(m);
    return;
  }
  if (!strcmp(meth, "INFO")) {
    sendResponse(m, ours ? 200 : 481);
    return;
  }
  if (!strcmp(meth, "SUBSCRIBE") || !strcmp(meth, "REFER") || !strcmp(meth, "UPDATE") || !strcmp(meth, "PRACK")) {
    const char *extra[1] = {"Allow: INVITE, ACK, CANCEL, BYE, OPTIONS, INFO, MESSAGE"};
    size_t n = respondTo(m, 405, nullptr, s_tx, kMsgMax, extra, 1);
    if (n) connSend(s_tx, n);
    return;
  }
  if (!strcmp(meth, "NOTIFY")) {
    sendResponse(m, 481);
    return;
  }
  sendResponse(m, 501);
}

void handleMessage(size_t len, uint32_t now) {
  ol::SipMessage m;
  if (!m.parse(s_rx, len)) return;
  // only the method or status code is logged: headers may carry credentials
  if (m.isRequest()) Log::printf("sip <- %s\n", m.method());
  else Log::printf("sip <- %d\n", m.status());
  if (m.isRequest()) handleRequest(m, now);
  else handleResponse(m, now);
}

// ================================================================ commands, network, timers
void loadAccount() {
  SipService::Account a;
  a.enabled = Settings::getInt(kNs, "on", 0) != 0;
  Settings::getStr(kNs, "srv", a.server, sizeof(a.server), "sip.linphone.org");
  Settings::getStr(kNs, "user", a.user, sizeof(a.user), "");
  // TCP by default: lwIP here drops fragmented UDP (no IP reassembly), so a large
  // INVITE over UDP (Linphone with ICE and many codecs) never arrives
  int tr = Settings::getInt(kNs, "tr", 1);
  a.transport = tr == 2 ? Transport::Tls : (tr == 1 ? Transport::Tcp : Transport::Udp);
  char pass[96];
  Settings::getStr(kNs, "pass", pass, sizeof(pass), "");
  Guard g;
  s_acct = a;
  s_hasPass = pass[0] != 0;
  memset(pass, 0, sizeof(pass));
}

void applyAccount(uint32_t now) {
  if (s_call && s_call->st != CallState::Idle) {
    if (s_call->st == CallState::Active) sendBye("Account changed");
    else endCall("Account changed");
  }
  // best effort: remove the old binding before switching
  if (s_conn.fd >= 0 && s_reg == RegState::Registered) {
    ++s_regc.cseq;
    sendRegister(0);
    s_regTx.active = false;
  }
  connClose();
  {
    Guard g;
    s_cur = s_acct;
  }
  Settings::getStr(kNs, "pass", s_pass, sizeof(s_pass), "");
  s_regc.fellBack = false;
  s_regc.retryDelayMs = 30000;
  startRegistration(now);
}

void doCall(const char *target, uint32_t now) {
  if (s_call->st != CallState::Idle) return;
  startOutgoing(target, now);
}

void doHangup(const char *reason) {
  if (!s_call || s_call->st == CallState::Idle) return;
  switch (s_call->st) {
  case CallState::Calling:
  case CallState::Ringing:
    // CANCEL needs a provisional response first; otherwise the zombie copy
    // sends it as soon as the server answers
    if (s_invTx.provisional && !s_call->cancelSent) sendCancel();
    s_call->cancelPending = true;
    endCall(reason);
    break;
  case CallState::Incoming:
    s_call->declined = true;
    sendCallResponse(486);
    endCall("Declined");
    break;
  case CallState::Active: sendBye(reason); break;
  case CallState::Idle: break;
  }
}

void drainCommands(uint32_t now) {
  Cmd c;
  while (xQueueReceive(s_cmdQ, &c, 0) == pdTRUE) {
    switch (c.op) {
    case Op::Apply: applyAccount(now); break;
    case Op::Call: doCall(c.arg, now); break;
    case Op::Answer: doAnswer(now); break;
    case Op::Decline:
      if (s_call && s_call->st == CallState::Incoming) {
        s_call->declined = true;
        sendCallResponse(486);
        endCall("Declined");
      }
      break;
    case Op::Hangup: doHangup("Call cancelled"); break;
    case Op::SendMsg: doSendMessage(c.arg, c.text ? c.text : "", c.seq); break;
    }
    if (c.text) heap_caps_free(c.text);
  }
}

bool s_netUp = false;
char s_netIp[16] = "";
uint32_t s_netCheckMs = 0;

void pollNetwork(uint32_t now) {
  if (now - s_netCheckMs < 500) return;
  s_netCheckMs = now;
  SystemStateData st = SystemState::snapshot();
  bool up = st.wifiConnected && st.ip[0];
  if (up == s_netUp && (!up || !strcmp(st.ip, s_netIp))) return;
  bool lost = s_netUp && !up;
  bool changed = s_netUp && up; // new address
  s_netUp = up;
  strlcpy(s_netIp, st.ip, sizeof(s_netIp));
  if (lost || changed) {
    if (s_call && s_call->st != CallState::Idle) endCall(lost ? "Wi-Fi lost" : "Network changed");
    mediaStop();
    mediaClose();
    connClose();
    s_regTx.active = false;
  }
  s_regc.fellBack = false;
  s_regc.retryDelayMs = 30000;
  if (s_cur.enabled) startRegistration(now);
}

void timers(uint32_t now) {
  if (txPoll(s_regTx, now)) {
    if (s_conn.tr == Transport::Udp && s_cur.transport == Transport::Udp && !s_regc.fellBack) {
      Log::printf("sip: no answer over UDP, trying TCP\n");
      s_regc.fellBack = true;
      startRegistration(now);
    } else {
      regFailed("No response from server", now);
      connClose();
    }
  }
  if (s_call && txPoll(s_invTx, now) && (s_call->st == CallState::Calling || s_call->st == CallState::Ringing))
    endCall(s_regc.fellBack || s_conn.tr != Transport::Udp ? "No response from server" : "No answer");
  if (txPoll(s_ansTx, now) && s_call && s_call->st == CallState::Active) sendBye("Connection problem (no ACK)");
  txPoll(s_byeTx, now);
  if (s_msg.active && txPoll(s_msgTx, now)) {
    char uri[128];
    strlcpy(uri, s_msg.ruri, sizeof(uri));
    uint32_t seq = s_msg.seq;
    s_msg.active = false;
    postMsgAck(uri, seq, false);
  }

  if (s_cur.enabled && s_netUp) {
    if (s_reg == RegState::Registered && (int32_t)(now - s_regc.refreshAtMs) >= 0 && !s_regTx.active) {
      ++s_regc.cseq;
      s_regc.contactFixed = false;
      sendRegister(kRegExpires);
      s_regc.refreshAtMs = now + 60000; // a failed refresh retries in a minute
    }
    if ((s_reg == RegState::Failed || s_reg == RegState::Connecting) && !s_regTx.active && s_regc.retryAtMs &&
        (int32_t)(now - s_regc.retryAtMs) >= 0) {
      s_regc.retryAtMs = 0;
      startRegistration(now);
    }
  }
  // NAT keep-alive (RFC 5626 double CRLF)
  if (s_conn.fd >= 0 && now - s_conn.lastTxMs >= kKeepAliveMs) connSend("\r\n\r\n", 4);

  if (s_call) {
    if (s_call->st == CallState::Incoming && (int32_t)(now - s_call->ringDeadline) >= 0) {
      sendCallResponse(480);
      endCall("Missed call");
    } else if (s_call->st == CallState::Ringing && (int32_t)(now - s_call->ringDeadline) >= 0) {
      doHangup("No answer");
    } else if (s_call->st == CallState::Active && s_media.on) {
      if ((int32_t)(now - s_media.lastRtcpMs) >= (int32_t)kRtcpIntervalMs) {
        s_media.lastRtcpMs = now;
        sendRtcp(now);
      }
      uint32_t last = s_media.lastRtpMs ? s_media.lastRtpMs : s_media.startMs;
      // signed: mediaStart() stamps startMs with millis(), which can be later than now
      if ((int32_t)(now - last) >= (int32_t)kNoMediaTimeoutMs) {
        char a[24];
        fmtAddr(s_media.remote, a, sizeof(a));
        Log::printf("sip: media: nothing received in %u s (sent %lu packets to %s, offered %s:%u, %lu non-RTP)\n",
                    (unsigned)(kNoMediaTimeoutMs / 1000), (unsigned long)s_media.txPackets, a, s_media.pubIp,
                    (unsigned)s_media.pubPort, (unsigned long)s_media.rxOther);
        sendBye(s_media.zrtpSeen ? "Peer requires encryption: set Media encryption to None in Linphone"
                                 : "No audio from the peer (network or firewall)");
      }
    }
  }
  if (s_media.closeAtMs && (int32_t)(now - s_media.closeAtMs) >= 0) mediaClose();
  if (s_zombieOn && (int32_t)(now - s_zombieUntil) >= 0) s_zombieOn = false;
}

void waitIo(uint32_t ms) {
  fd_set set;
  FD_ZERO(&set);
  int maxFd = -1;
  int fds[3] = {s_conn.fd, s_media.rtp, s_media.rtcp};
  for (int fd : fds)
    if (fd >= 0) {
      FD_SET(fd, &set);
      if (fd > maxFd) maxFd = fd;
    }
  if (maxFd < 0 || (s_conn.tls && esp_tls_get_bytes_avail(s_conn.tls) > 0)) {
    // nothing to watch (or TLS data already decrypted): wait on the command queue instead
    Cmd c;
    if (maxFd < 0) xQueuePeek(s_cmdQ, &c, pdMS_TO_TICKS(ms));
    return;
  }
  timeval tv = {0, (long)ms * 1000};
  select(maxFd + 1, &set, nullptr, nullptr, &tv);
}

template <typename T> T *psramNew() {
  void *mem = heap_caps_malloc(sizeof(T), MALLOC_CAP_SPIRAM);
  return mem ? new (mem) T() : nullptr;
}
TaskHandle_t s_sipTask = nullptr;

void ensureSipTask() {
  if (s_sipTask) return;
  if (xTaskCreatePinnedToCore(SipService::task, "sip", 8 * 1024, nullptr, 4, &s_sipTask, 0) != pdPASS) {
    s_sipTask = nullptr;
    Log::printf("sip: failed to start task\n");
  }
}
} // namespace

// ================================================================ public API
namespace SipService {

void begin() {
  s_lock = xSemaphoreCreateMutex();
  s_cmdQ = xQueueCreate(4, sizeof(Cmd));
  s_rx = static_cast<char *>(heap_caps_malloc(kMsgMax + 1, MALLOC_CAP_SPIRAM));
  s_tx = static_cast<char *>(heap_caps_malloc(kMsgMax, MALLOC_CAP_SPIRAM));
  s_stream = static_cast<char *>(heap_caps_malloc(kStreamMax, MALLOC_CAP_SPIRAM));
  s_lastResp = static_cast<char *>(heap_caps_malloc(kMsgMax, MALLOC_CAP_SPIRAM));
  Tx *txs[5] = {&s_regTx, &s_invTx, &s_byeTx, &s_ansTx, &s_msgTx};
  for (Tx *t : txs) t->buf = static_cast<char *>(heap_caps_malloc(kMsgMax, MALLOC_CAP_SPIRAM));
  s_call = psramNew<CallCtx>();
  s_zombie = psramNew<CallCtx>();
  s_jb = psramNew<ol::JitterBuffer>();
  if (s_call) resetCall();
  memset(&s_regc, 0, sizeof(s_regc));
  s_regc.retryDelayMs = 30000;
  loadAccount();
  if (s_acct.enabled) ensureSipTask();
}

void task(void *) {
  bool ok = s_rx && s_tx && s_stream && s_lastResp && s_call && s_zombie && s_jb && s_regTx.buf && s_invTx.buf &&
            s_byeTx.buf && s_ansTx.buf && s_msgTx.buf && s_cmdQ;
  if (!ok) {
    setReg(RegState::Failed, "Failed: out of memory");
    vTaskDelete(nullptr);
    return;
  }
  {
    Guard g;
    s_cur = s_acct;
  }
  Settings::getStr(kNs, "pass", s_pass, sizeof(s_pass), "");
  setReg(s_cur.enabled ? RegState::NoNetwork : RegState::Disabled, s_cur.enabled ? "Waiting for Wi-Fi" : "Off");
  for (;;) {
    bool inCall = s_call->st != CallState::Idle;
    waitIo(inCall ? 5 : 50);
    uint32_t now = millis();
    drainCommands(now);
    pollNetwork(now);
    for (int i = 0; i < 8; ++i) {
      int n = connRecv();
      if (n > 0) {
        handleMessage((size_t)n, now);
        continue;
      }
      if (n < 0) { // stream connection dropped: reconnect and re-register
        Log::printf("sip: connection to server lost\n");
        connClose();
        if (s_cur.enabled && s_netUp) {
          setReg(RegState::Connecting, "Reconnecting...");
          s_regc.retryAtMs = now + 2000;
        }
      }
      break;
    }
    readMedia(now);
    timers(now);
  }
}

Account account() {
  Guard g;
  return s_acct;
}

bool hasPassword() {
  Guard g;
  return s_hasPass;
}

void saveAccount(const Account &a, const char *newPassword) {
  Settings::setInt(kNs, "on", a.enabled ? 1 : 0);
  Settings::setStr(kNs, "srv", a.server[0] ? a.server : "sip.linphone.org");
  Settings::setStr(kNs, "user", a.user);
  Settings::setInt(kNs, "tr", (int32_t)a.transport);
  if (newPassword && newPassword[0]) Settings::setStr(kNs, "pass", newPassword);
  loadAccount();
  if (a.enabled) ensureSipTask();
  if (s_sipTask) enqueue(Op::Apply);
}

RegState regState() {
  Guard g;
  return s_reg;
}

void regStatusText(char *out, size_t cap) {
  Guard g;
  strlcpy(out, s_regText, cap);
}

const char *transportName(Transport t) { return trName(t); }

bool call(const char *target, char *why, size_t whyCap) {
  Account a = account();
  char uri[160];
  if (!a.enabled || !a.user[0] || !hasPassword()) {
    strlcpy(why, "Set up your SIP account first (Phone > Internet > Account)", whyCap);
    return false;
  }
  if (!SystemState::snapshot().wifiConnected) {
    strlcpy(why, "No Wi-Fi connection", whyCap);
    return false;
  }
  if (ChatService::callState() != ChatService::CallState::Idle) {
    strlcpy(why, "Busy: an intercom call is active", whyCap);
    return false;
  }
  if (!ol::sipNormalizeTarget(target, a.server, uri, sizeof(uri))) {
    strlcpy(why, "Not a valid SIP address", whyCap);
    return false;
  }
  {
    Guard g;
    if (s_info.state != CallState::Idle) {
      strlcpy(why, "Busy: a call is already in progress", whyCap);
      return false;
    }
    s_info = CallInfo();
    s_info.state = CallState::Calling;
    strlcpy(s_info.peerUri, uri, sizeof(s_info.peerUri));
    ol::SipUri u;
    strlcpy(s_info.peerName, ol::parseSipUri(uri, u) && u.user[0] ? u.user : uri, sizeof(s_info.peerName));
  }
  enqueue(Op::Call, uri);
  return true;
}

uint32_t sendMessage(const char *target, const char *text, char *why, size_t whyCap) {
  Account a = account();
  if (!a.enabled || !a.user[0] || !hasPassword()) {
    if (why && whyCap) strlcpy(why, "Set up your Linphone account first (Phone > Internet)", whyCap);
    return 0;
  }
  if (regState() != RegState::Registered) {
    if (why && whyCap) strlcpy(why, "Linphone is not registered yet", whyCap);
    return 0;
  }
  if (!text || !text[0]) {
    if (why && whyCap) strlcpy(why, "Empty message", whyCap);
    return 0;
  }
  char uri[128];
  if (!ol::sipNormalizeTarget(target, a.server, uri, sizeof(uri))) {
    if (why && whyCap) strlcpy(why, "Invalid Linphone address", whyCap);
    return 0;
  }
  uint32_t seq = SipChatStore::nextSeq();
  char disp[48] = "";
  Contact c;
  if (ContactsStore::findBySip(uri, c)) strlcpy(disp, c.name, sizeof(disp));
  else ol::sipShortAddress(uri, disp, sizeof(disp));
  SipChatMsg sm = {};
  strlcpy(sm.peerUri, uri, sizeof(sm.peerUri));
  strlcpy(sm.peerName, disp, sizeof(sm.peerName));
  sm.seq = seq;
  sm.ts = (uint32_t)TimeService::now();
  sm.outgoing = true;
  sm.state = 0;
  strlcpy(sm.text, text, sizeof(sm.text));
  SipChatStore::append(sm);
  enqueue(Op::SendMsg, uri, sm.text, seq);
  return seq;
}

void answer() { enqueue(Op::Answer); }
void decline() { enqueue(Op::Decline); }
void hangup() { enqueue(Op::Hangup); }

void sendDtmf(char key) {
  if (ol::dtmfEventCode(key) >= 0) s_media.dtmfKey = key;
}

void setMute(bool on) { s_muted = on; }
bool muted() { return s_muted; }

CallState callState() {
  Guard g;
  return s_info.state;
}

bool busy() { return callState() != CallState::Idle; }

bool callInfo(CallInfo &out) {
  Guard g;
  out = s_info;
  return s_info.state != CallState::Idle;
}

// ---- audio task
void mediaPull(int16_t pcm[160]) {
  uint8_t enc[160];
  ol::JitterBuffer::Pop r = ol::JitterBuffer::Pop::Buffering;
  int pt = 0;
  portENTER_CRITICAL(&s_mediaMux);
  if (s_media.on && s_jb) r = s_jb->pop(enc);
  pt = s_media.pt;
  portEXIT_CRITICAL(&s_mediaMux);
  if (r == ol::JitterBuffer::Pop::Frame) {
    for (int i = 0; i < 160; ++i) pcm[i] = pt == 8 ? ol::alawDecode(enc[i]) : ol::mulawDecode(enc[i]);
    s_plc.good(pcm);
  } else {
    s_plc.conceal(pcm);
  }
}

void mediaPush(const int16_t pcm[160]) {
  int fd;
  sockaddr_in to;
  int pt, telPt;
  portENTER_CRITICAL(&s_mediaMux);
  bool on = s_media.on;
  fd = s_media.rtp;
  to = s_media.remote;
  pt = s_media.pt;
  telPt = s_media.telPt;
  portEXIT_CRITICAL(&s_mediaMux);
  if (!on || fd < 0) return;
  uint8_t pkt[ol::kRtpHeaderLen + 160];
  ol::RtpHeader h = {false, (uint8_t)pt, s_media.seq, s_media.ts, s_media.ssrc};
  size_t len;
  // RFC 4733 key press: 5 updates (100 ms) then 3 end packets, all with the event's start timestamp
  if (s_media.dtmfEvent < 0 && s_media.dtmfKey && telPt >= 0) {
    s_media.dtmfEvent = ol::dtmfEventCode(s_media.dtmfKey);
    s_media.dtmfKey = 0;
    s_media.dtmfStep = 0;
    s_media.dtmfTs = s_media.ts;
  }
  if (s_media.dtmfEvent >= 0) {
    int step = s_media.dtmfStep++;
    bool end = step >= 5;
    uint16_t dur = (uint16_t)(160 * (end ? 5 : step + 1));
    h.payloadType = (uint8_t)telPt;
    h.marker = step == 0;
    h.timestamp = s_media.dtmfTs;
    ol::rtpPack(h, pkt);
    len = ol::kRtpHeaderLen + ol::dtmfEventPayload((uint8_t)s_media.dtmfEvent, end, 10, dur, pkt + ol::kRtpHeaderLen);
    if (step >= 7) s_media.dtmfEvent = -1;
  } else {
    ol::rtpPack(h, pkt);
    bool mute = s_muted;
    for (int i = 0; i < 160; ++i) {
      int16_t s = mute ? 0 : pcm[i];
      pkt[ol::kRtpHeaderLen + i] = pt == 8 ? ol::alawEncode(s) : ol::mulawEncode(s);
    }
    len = sizeof(pkt);
  }
  ++s_media.seq;
  s_media.ts += 160;
  if (sendto(fd, pkt, len, 0, (const sockaddr *)&to, sizeof(to)) == (int)len) {
    ++s_media.txPackets;
    s_media.txOctets += (uint32_t)(len - ol::kRtpHeaderLen);
  }
}

} // namespace SipService
