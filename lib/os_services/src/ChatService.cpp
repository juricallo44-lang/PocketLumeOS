#include "ChatService.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_wifi.h>
#include <fcntl.h>
#include <lwip/sockets.h>
#include <string.h>

#include "AudioService.h"
#include "EspNowHub.h"
#include "EventBus.h"
#include "Log.h"
#include "MessageStores.h"
#include "Settings.h"
#include "SipService.h"
#include "SystemState.h"
#include "os_logic/misc.h"

namespace {
constexpr uint16_t kMagic = 0x4F53; // "OS"
constexpr uint8_t kVersion = 1;
constexpr uint16_t kPortChat = 4210;
constexpr uint16_t kPortMail = 4211;
constexpr uint32_t kBeaconMs = 10000;
constexpr uint32_t kPeerOnlineMs = 35000;
constexpr uint32_t kRetryMs = 500;
constexpr uint8_t kMaxRetries = 3;
constexpr uint32_t kRingTimeoutMs = 30000;
constexpr uint32_t kCallSilenceMs = 15000;
constexpr uint32_t kKeepaliveMs = 3000;
constexpr size_t kEspNowMax = 250;
constexpr uint16_t kMailChunkEspNow = 200;
constexpr uint16_t kMailChunkUdp = 1000;
constexpr int kMailMaxChunks = 64;

enum PktType : uint8_t {
  P_BEACON = 1,
  P_TEXT,
  P_ACK,
  P_RING,
  P_ACCEPT,
  P_DECLINE,
  P_HANGUP,
  P_AUDIO,
  P_MAIL,
  P_MAILACK,
  P_KEEPALIVE,
};

struct __attribute__((packed)) Hdr {
  uint16_t magic;
  uint8_t type;
  uint8_t ver;
  uint8_t src[6];
  uint32_t seq;
};
struct __attribute__((packed)) MailChunkHdr {
  uint32_t msgId;
  uint16_t idx;
  uint16_t count;
  uint16_t totalLen;
  uint16_t chunkSize;
};
struct __attribute__((packed)) MailAckBody {
  uint32_t msgId;
  uint16_t idx;
};

const uint8_t kBcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

struct RxItem {
  uint8_t *data;
  uint16_t len;
  int8_t rssi;
};

QueueHandle_t s_rx = nullptr;
SemaphoreHandle_t s_peerMutex = nullptr;
bool s_espnow = false;
uint8_t s_mac[6] = {0};
volatile uint32_t s_sent = 0, s_recv = 0, s_retried = 0;

// ---------------------------------------------------------------- peers
constexpr int kMaxPeers = 16;
PeerInfo s_peers[kMaxPeers];
int s_peerCount = 0;

PeerInfo *findPeerLocked(const uint8_t mac[6]) {
  for (int i = 0; i < s_peerCount; ++i)
    if (!memcmp(s_peers[i].mac, mac, 6)) return &s_peers[i];
  return nullptr;
}

void touchPeer(const uint8_t mac[6], const char *nick, int8_t rssi, uint8_t via, uint32_t ip) {
  bool isNew = false, changed = false;
  PeerInfo copy;
  xSemaphoreTake(s_peerMutex, portMAX_DELAY);
  PeerInfo *p = findPeerLocked(mac);
  uint32_t now = millis();
  if (!p) {
    int slot = s_peerCount;
    if (s_peerCount >= kMaxPeers) { // replace the stalest peer
      slot = 0;
      for (int i = 1; i < s_peerCount; ++i)
        if (s_peers[i].lastSeenMs < s_peers[slot].lastSeenMs) slot = i;
    } else {
      ++s_peerCount;
    }
    p = &s_peers[slot];
    memset(p, 0, sizeof(*p));
    memcpy(p->mac, mac, 6);
    isNew = true;
  } else if (now - p->lastSeenMs > kPeerOnlineMs) {
    isNew = true; // came back online
  }
  if (nick && nick[0] && strncmp(p->nick, nick, sizeof(p->nick))) {
    oslogic::sanitizeText(nick, p->nick, sizeof(p->nick));
    changed = true;
  }
  if (via == 0) p->rssi = rssi;
  // prefer UDP for unicast while it is reachable on the LAN
  if (via == 1) {
    p->via = 1;
    p->ip = ip;
  } else if (p->via == 1 && now - p->lastSeenMs > kBeaconMs * 3) {
    p->via = 0;
  }
  p->lastSeenMs = now;
  copy = *p;
  xSemaphoreGive(s_peerMutex);
  if (isNew || changed) {
    PeerInfo *ev = static_cast<PeerInfo *>(EventBus::alloc(sizeof(PeerInfo)));
    if (ev) {
      *ev = copy;
      UiEvent e;
      e.type = EventType::PeerSeen;
      e.payload = ev;
      EventBus::postUi(e, 0);
    }
  }
}

bool peerCopy(const uint8_t mac[6], PeerInfo &out) {
  xSemaphoreTake(s_peerMutex, portMAX_DELAY);
  PeerInfo *p = findPeerLocked(mac);
  if (p) out = *p;
  xSemaphoreGive(s_peerMutex);
  return p != nullptr;
}

// ---------------------------------------------------------------- UDP
int s_sockChat = -1, s_sockMail = -1;
bool s_udpUp = false;
constexpr size_t kUdpBufBytes = 1200;
uint8_t *s_udpBuf = nullptr;
uint8_t *s_mailPkt = nullptr;

int openSock(uint16_t port) {
  int s = lwip_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s < 0) return -1;
  int yes = 1;
  lwip_setsockopt(s, SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes));
  lwip_setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
  sockaddr_in a = {};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  if (lwip_bind(s, reinterpret_cast<sockaddr *>(&a), sizeof(a)) < 0) {
    lwip_close(s);
    return -1;
  }
  lwip_fcntl(s, F_SETFL, lwip_fcntl(s, F_GETFL, 0) | O_NONBLOCK);
  return s;
}

void udpUpdate() {
  bool connected = SystemState::snapshot().wifiConnected;
  if (connected && !s_udpUp) {
    s_sockChat = openSock(kPortChat);
    s_sockMail = openSock(kPortMail);
    s_udpUp = s_sockChat >= 0 && s_sockMail >= 0;
    if (s_udpUp) Log::printf("chat: UDP %u/%u open\n", kPortChat, kPortMail);
  } else if (!connected && (s_sockChat >= 0 || s_sockMail >= 0)) {
    if (s_sockChat >= 0) lwip_close(s_sockChat);
    if (s_sockMail >= 0) lwip_close(s_sockMail);
    s_sockChat = s_sockMail = -1;
    s_udpUp = false;
  }
}

bool udpSend(uint32_t ip, uint16_t port, const uint8_t *pkt, size_t len) {
  int sock = port == kPortMail ? s_sockMail : s_sockChat;
  if (!s_udpUp || sock < 0) return false;
  sockaddr_in a = {};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  a.sin_addr.s_addr = ip;
  return lwip_sendto(sock, pkt, len, 0, reinterpret_cast<sockaddr *>(&a), sizeof(a)) == (int)len;
}

// ---------------------------------------------------------------- raw transmit
bool txRaw(const uint8_t mac[6], const uint8_t *pkt, size_t len, uint16_t port) {
  ++s_sent;
  if (macIsBroadcast(mac)) {
    bool ok = false;
    if (s_espnow && len <= kEspNowMax) ok = EspNowHub::send(kBcast, pkt, len);
    if (s_udpUp) ok = udpSend(htonl(INADDR_BROADCAST), port, pkt, len) || ok;
    return ok;
  }
  PeerInfo p;
  if (peerCopy(mac, p) && p.via == 1 && p.ip && s_udpUp) {
    if (udpSend(p.ip, port, pkt, len)) return true;
  }
  if (!s_espnow || len > kEspNowMax) return false;
  return EspNowHub::send(mac, pkt, len); // the hub adds the peer (and evicts an old one)
}

bool viaUdp(const uint8_t mac[6]) {
  PeerInfo p;
  return s_udpUp && peerCopy(mac, p) && p.via == 1 && p.ip;
}

size_t build(uint8_t *out, uint8_t type, uint32_t seq, const void *body, size_t bodyLen) {
  Hdr h;
  h.magic = kMagic;
  h.type = type;
  h.ver = kVersion;
  memcpy(h.src, s_mac, 6);
  h.seq = seq;
  memcpy(out, &h, sizeof(h));
  if (body && bodyLen) memcpy(out + sizeof(h), body, bodyLen);
  return sizeof(h) + bodyLen;
}

uint32_t s_ctlSeq = 1;
uint32_t nextCtlSeq() { return 0x80000000u | (s_ctlSeq++ & 0x7FFFFFFFu); }

// ---------------------------------------------------------------- reliable delivery
struct Pending {
  bool used;
  uint8_t mac[6];
  uint32_t seq;
  uint8_t type;
  uint8_t buf[kEspNowMax];
  uint16_t len;
  uint8_t tries;
  uint32_t nextMs;
};
constexpr int kMaxPending = 8;
Pending *s_pend = nullptr;

void postAck(const uint8_t mac[6], uint32_t seq, bool ok) {
  uint8_t *m = static_cast<uint8_t *>(EventBus::alloc(6));
  if (!m) return;
  memcpy(m, mac, 6);
  UiEvent ev;
  ev.type = EventType::ChatAck;
  ev.i0 = (int32_t)seq;
  ev.i1 = ok ? 1 : 0;
  ev.payload = m;
  EventBus::postUi(ev, 10);
}

void postMac(EventType t, const uint8_t mac[6]) {
  uint8_t *m = static_cast<uint8_t *>(EventBus::alloc(6));
  if (!m) return;
  memcpy(m, mac, 6);
  UiEvent ev;
  ev.type = t;
  ev.payload = m;
  EventBus::postUi(ev, 10);
}

void sendReliable(const uint8_t mac[6], uint8_t type, uint32_t seq, const void *body, size_t bodyLen) {
  int slot = -1;
  if (s_pend) {
    for (int i = 0; i < kMaxPending; ++i)
      if (!s_pend[i].used) {
        slot = i;
        break;
      }
  }
  uint8_t pkt[kEspNowMax];
  size_t len = build(pkt, type, seq, body, bodyLen);
  txRaw(mac, pkt, len, kPortChat);
  if (slot < 0) return; // table full: best effort only
  Pending &p = s_pend[slot];
  p.used = true;
  memcpy(p.mac, mac, 6);
  p.seq = seq;
  p.type = type;
  memcpy(p.buf, pkt, len);
  p.len = (uint16_t)len;
  p.tries = 0;
  p.nextMs = millis() + kRetryMs;
}

void sendAck(const uint8_t mac[6], uint32_t seq) {
  uint8_t pkt[32];
  size_t len = build(pkt, P_ACK, 0, &seq, sizeof(seq));
  txRaw(mac, pkt, len, kPortChat);
}

void callFailed();

void pendingTick(uint32_t now) {
  if (!s_pend) return;
  for (int i = 0; i < kMaxPending; ++i) {
    Pending &p = s_pend[i];
    if (!p.used || (int32_t)(now - p.nextMs) < 0) continue;
    if (p.tries >= kMaxRetries) {
      p.used = false;
      if (p.type == P_TEXT) {
        ChatStore::setState(p.mac, p.seq, 2);
        postAck(p.mac, p.seq, false);
      } else if (p.type == P_RING || p.type == P_ACCEPT) {
        callFailed();
      }
      continue;
    }
    ++p.tries;
    ++s_retried;
    txRaw(p.mac, p.buf, p.len, kPortChat);
    p.nextMs = now + kRetryMs;
  }
}

void ackReceived(const uint8_t mac[6], uint32_t seq) {
  if (!s_pend) return;
  for (int i = 0; i < kMaxPending; ++i) {
    Pending &p = s_pend[i];
    if (!p.used || p.seq != seq || memcmp(p.mac, mac, 6)) continue;
    p.used = false;
    if (p.type == P_TEXT) {
      ChatStore::setState(mac, seq, 1);
      postAck(mac, seq, true);
    }
  }
}

// duplicate filter for retried packets
struct Seen {
  uint8_t mac[6];
  uint32_t seq;
};
Seen s_seen[32];
int s_seenHead = 0;
bool seenBefore(const uint8_t mac[6], uint32_t seq) {
  for (auto &s : s_seen)
    if (s.seq == seq && !memcmp(s.mac, mac, 6)) return true;
  memcpy(s_seen[s_seenHead].mac, mac, 6);
  s_seen[s_seenHead].seq = seq;
  s_seenHead = (s_seenHead + 1) % 32;
  return false;
}

// ---------------------------------------------------------------- calls
volatile ChatService::CallState s_call = ChatService::CallState::Idle;
uint8_t s_callPeer[6] = {0};
uint32_t s_callStartMs = 0, s_callLastRxMs = 0, s_callLastTxMs = 0;

void setCall(ChatService::CallState st) { s_call = st; }

void endCall(bool notify, bool sendHangup) {
  ChatService::CallState prev = s_call;
  if (prev == ChatService::CallState::Idle) return;
  if (sendHangup) sendReliable(s_callPeer, P_HANGUP, nextCtlSeq(), nullptr, 0);
  if (prev == ChatService::CallState::Active) AudioService::callEnd();
  setCall(ChatService::CallState::Idle);
  if (notify) postMac(EventType::CallEnded, s_callPeer);
}

void callFailed() { endCall(true, false); }

void callTick(uint32_t now) {
  using CS = ChatService::CallState;
  CS st = s_call;
  if ((st == CS::RingingOut || st == CS::RingingIn) && now - s_callStartMs > kRingTimeoutMs) {
    if (st == CS::RingingIn) SystemState::update([](SystemStateData &d) { ++d.missedCalls; });
    endCall(true, true);
  } else if (st == CS::Active) {
    if (now - s_callLastRxMs > kCallSilenceMs) {
      endCall(true, true);
    } else if (now - s_callLastTxMs > kKeepaliveMs) {
      uint8_t pkt[32];
      size_t len = build(pkt, P_KEEPALIVE, 0, nullptr, 0);
      txRaw(s_callPeer, pkt, len, kPortChat);
      s_callLastTxMs = now;
    }
  }
}

// ---------------------------------------------------------------- mail transfer
struct MailJob {
  uint8_t mac[6];
  uint32_t mailId;
  uint32_t requestId;
};
constexpr int kMailQueue = 4;
MailJob s_mailQ[kMailQueue];
int s_mailQCount = 0;

struct MailTx {
  bool active;
  MailJob job;
  uint32_t msgId;
  uint8_t *buf;
  size_t len;
  uint16_t chunk;
  uint16_t count;
  uint16_t idx;
  uint8_t tries;
  uint32_t nextMs;
} s_mtx = {};

struct MailRx {
  bool used;
  uint8_t mac[6];
  uint32_t msgId;
  uint16_t count;
  uint16_t totalLen;
  uint16_t chunkSize;
  uint64_t got;
  uint8_t *buf;
  uint32_t lastMs;
};
MailRx s_mrx[3];
uint32_t s_mailDone[8];
int s_mailDoneHead = 0;

void mailFinish(bool ok) {
  MailStore::setState(s_mtx.job.mailId, ok ? MailState::Sent : MailState::Failed);
  UiEvent ev;
  ev.type = EventType::MailSendResult;
  ev.requestId = s_mtx.job.requestId;
  ev.i0 = ok ? 1 : 0;
  ev.i1 = (int32_t)s_mtx.job.mailId;
  EventBus::postUi(ev, 10);
  if (s_mtx.buf) heap_caps_free(s_mtx.buf);
  s_mtx = MailTx();
}

void mailSendChunk() {
  if (!s_mailPkt) return;
  uint8_t *pkt = s_mailPkt;
  MailChunkHdr ch;
  ch.msgId = s_mtx.msgId;
  ch.idx = s_mtx.idx;
  ch.count = s_mtx.count;
  ch.totalLen = (uint16_t)s_mtx.len;
  ch.chunkSize = s_mtx.chunk;
  size_t off = (size_t)s_mtx.idx * s_mtx.chunk;
  size_t n = s_mtx.len - off < s_mtx.chunk ? s_mtx.len - off : s_mtx.chunk;
  size_t hl = build(pkt, P_MAIL, s_mtx.msgId, &ch, sizeof(ch));
  memcpy(pkt + hl, s_mtx.buf + off, n);
  txRaw(s_mtx.job.mac, pkt, hl + n, kPortMail);
  s_mtx.nextMs = millis() + (s_mtx.chunk > kMailChunkEspNow ? 800 : 600);
}

void mailStartNext() {
  if (s_mtx.active || s_mailQCount == 0) return;
  MailJob job = s_mailQ[0];
  for (int i = 1; i < s_mailQCount; ++i) s_mailQ[i - 1] = s_mailQ[i];
  --s_mailQCount;
  s_mtx = MailTx();
  s_mtx.job = job;
  MailHeader h;
  char *body = nullptr;
  if (MailStore::find(job.mailId, h)) body = MailStore::loadBody(job.mailId);
  if (body) {
    s_mtx.buf = reinterpret_cast<uint8_t *>(MailStore::encodeWire(h, body, &s_mtx.len));
    heap_caps_free(body);
  }
  s_mtx.chunk = viaUdp(job.mac) ? kMailChunkUdp : kMailChunkEspNow;
  s_mtx.count = (uint16_t)((s_mtx.len + s_mtx.chunk - 1) / s_mtx.chunk);
  s_mtx.active = true;
  if (!s_mtx.buf || s_mtx.len == 0 || s_mtx.len > 0xFFFF || s_mtx.count > kMailMaxChunks) {
    mailFinish(false);
    return;
  }
  s_mtx.msgId = esp_random();
  s_mtx.idx = 0;
  s_mtx.tries = 0;
  mailSendChunk();
}

void mailTick(uint32_t now) {
  if (!s_mtx.active) {
    mailStartNext();
  } else if ((int32_t)(now - s_mtx.nextMs) >= 0) {
    if (s_mtx.tries >= kMaxRetries) {
      mailFinish(false);
    } else {
      ++s_mtx.tries;
      ++s_retried;
      mailSendChunk();
    }
  }
  for (auto &r : s_mrx) { // drop stale partial receptions
    if (r.used && now - r.lastMs > 30000) {
      heap_caps_free(r.buf);
      r = MailRx();
    }
  }
}

void mailAckReceived(const uint8_t mac[6], const MailAckBody &a) {
  if (!s_mtx.active || a.msgId != s_mtx.msgId || a.idx != s_mtx.idx || memcmp(mac, s_mtx.job.mac, 6)) return;
  ++s_mtx.idx;
  s_mtx.tries = 0;
  if (s_mtx.idx >= s_mtx.count) mailFinish(true);
  else mailSendChunk();
}

void mailChunkReceived(const uint8_t mac[6], const uint8_t *body, size_t len) {
  if (len < sizeof(MailChunkHdr)) return;
  MailChunkHdr ch;
  memcpy(&ch, body, sizeof(ch));
  const uint8_t *data = body + sizeof(ch);
  size_t dlen = len - sizeof(ch);
  MailAckBody ack = {ch.msgId, ch.idx};
  uint8_t pkt[48];
  size_t plen = build(pkt, P_MAILACK, 0, &ack, sizeof(ack));
  for (uint32_t done : s_mailDone)
    if (done == ch.msgId) {
      txRaw(mac, pkt, plen, kPortMail); // already stored: re-ack only
      return;
    }
  if (ch.count == 0 || ch.count > kMailMaxChunks || ch.idx >= ch.count || ch.chunkSize == 0 ||
      (size_t)ch.idx * ch.chunkSize + dlen > ch.totalLen)
    return;
  MailRx *r = nullptr;
  for (auto &x : s_mrx)
    if (x.used && x.msgId == ch.msgId && !memcmp(x.mac, mac, 6)) r = &x;
  if (!r) {
    for (auto &x : s_mrx)
      if (!x.used) {
        r = &x;
        break;
      }
    if (!r) return; // all assembly slots busy: sender will retry
    *r = MailRx();
    r->buf = static_cast<uint8_t *>(heap_caps_malloc((size_t)ch.totalLen + 1, MALLOC_CAP_SPIRAM));
    if (!r->buf) return;
    r->used = true;
    memcpy(r->mac, mac, 6);
    r->msgId = ch.msgId;
    r->count = ch.count;
    r->totalLen = ch.totalLen;
    r->chunkSize = ch.chunkSize;
  }
  if (ch.chunkSize != r->chunkSize || ch.totalLen != r->totalLen) return;
  memcpy(r->buf + (size_t)ch.idx * ch.chunkSize, data, dlen);
  r->got |= (1ULL << ch.idx);
  r->lastMs = millis();
  txRaw(mac, pkt, plen, kPortMail);
  uint64_t full = r->count == 64 ? ~0ULL : ((1ULL << r->count) - 1);
  if (r->got != full) return;
  r->buf[r->totalLen] = 0;
  uint32_t id = 0;
  if (MailStore::storeIncoming(mac, reinterpret_cast<char *>(r->buf), r->totalLen, id)) {
    UiEvent ev;
    ev.type = EventType::MailReceived;
    ev.i0 = (int32_t)id;
    EventBus::postUi(ev, 10);
  }
  s_mailDone[s_mailDoneHead] = r->msgId;
  s_mailDoneHead = (s_mailDoneHead + 1) % 8;
  heap_caps_free(r->buf);
  *r = MailRx();
}

// ---------------------------------------------------------------- packet handling
void myNick(char out[17]) {
  SysSettings s = Settings::get();
  strlcpy(out, s.nick, 17);
}

void sendBeacon() {
  char nick[17] = {0};
  myNick(nick);
  uint8_t body[17];
  memcpy(body, nick, 16);
  body[16] = (uint8_t)s_call;
  uint8_t pkt[48];
  size_t len = build(pkt, P_BEACON, 0, body, sizeof(body));
  txRaw(kBcast, pkt, len, kPortChat);
}

void handleText(const Hdr &h, const uint8_t *body, size_t len) {
  if (len < 18) return;
  bool bcast = body[16] & 1;
  char nick[17];
  memcpy(nick, body, 16);
  nick[16] = 0;
  if (!bcast) sendAck(h.src, h.seq);
  if (seenBefore(h.src, h.seq)) return;
  ChatMessage m = {};
  memcpy(m.mac, bcast ? kBcast : h.src, 6);
  oslogic::sanitizeText(nick, m.nick, sizeof(m.nick));
  char raw[201];
  size_t tl = len - 17 > 200 ? 200 : len - 17;
  memcpy(raw, body + 17, tl);
  raw[tl] = 0;
  oslogic::sanitizeText(raw, m.text, sizeof(m.text));
  m.seq = h.seq;
  m.ts = (uint32_t)time(nullptr);
  m.broadcast = bcast;
  m.outgoing = false;
  m.state = 1;
  ChatStore::append(m);
  ChatMessage *ev = static_cast<ChatMessage *>(EventBus::alloc(sizeof(ChatMessage)));
  if (!ev) return;
  *ev = m;
  memcpy(ev->mac, h.src, 6); // sender; ev->broadcast tells the thread
  UiEvent e;
  e.type = EventType::ChatMessage;
  e.payload = ev;
  EventBus::postUi(e, 10);
}

void handleSignal(const Hdr &h, const uint8_t *body, size_t len) {
  using CS = ChatService::CallState;
  sendAck(h.src, h.seq);
  if (seenBefore(h.src, h.seq)) return;
  bool fromPeer = !memcmp(h.src, s_callPeer, 6);
  switch (h.type) {
  case P_RING: {
    if (s_call != CS::Idle || SipService::busy()) { // one call at a time: intercom or SIP
      if (!fromPeer || s_call == CS::Idle) sendReliable(h.src, P_DECLINE, nextCtlSeq(), nullptr, 0); // busy
      return;
    }
    memcpy(s_callPeer, h.src, 6);
    s_callStartMs = millis();
    setCall(CS::RingingIn);
    PeerInfo *pi = static_cast<PeerInfo *>(EventBus::alloc(sizeof(PeerInfo)));
    if (!pi) return;
    if (!peerCopy(h.src, *pi)) memcpy(pi->mac, h.src, 6);
    if (len >= 16) {
      char nick[17];
      memcpy(nick, body, 16);
      nick[16] = 0;
      oslogic::sanitizeText(nick, pi->nick, sizeof(pi->nick));
    }
    UiEvent e;
    e.type = EventType::CallRing;
    e.payload = pi;
    EventBus::postUi(e, 10);
    break;
  }
  case P_ACCEPT:
    if (s_call == CS::RingingOut && fromPeer) {
      setCall(CS::Active);
      s_callLastRxMs = s_callLastTxMs = millis();
      AudioService::callStart();
      postMac(EventType::CallAccepted, h.src);
    }
    break;
  case P_DECLINE:
    if (s_call == CS::RingingOut && fromPeer) {
      setCall(CS::Idle);
      postMac(EventType::CallDeclined, h.src);
    }
    break;
  case P_HANGUP:
    if (fromPeer && s_call != CS::Idle) {
      if (s_call == CS::RingingIn) SystemState::update([](SystemStateData &d) { ++d.missedCalls; });
      endCall(true, false);
    }
    break;
  default: break;
  }
}

void process(const uint8_t *data, size_t len, int8_t rssi, uint8_t via, uint32_t ip) {
  if (len < sizeof(Hdr)) return;
  Hdr h;
  memcpy(&h, data, sizeof(h));
  if (h.magic != kMagic || h.ver != kVersion || !memcmp(h.src, s_mac, 6)) return;
  ++s_recv;
  const uint8_t *body = data + sizeof(h);
  size_t blen = len - sizeof(h);
  const char *nick = nullptr;
  char nickBuf[17];
  if ((h.type == P_BEACON || h.type == P_TEXT || h.type == P_RING) && blen >= 16) {
    memcpy(nickBuf, body, 16);
    nickBuf[16] = 0;
    nick = nickBuf;
  }
  touchPeer(h.src, nick, rssi, via, ip);
  if (!memcmp(h.src, s_callPeer, 6)) s_callLastRxMs = millis();
  switch (h.type) {
  case P_BEACON: break;
  case P_TEXT: handleText(h, body, blen); break;
  case P_ACK:
    if (blen >= 4) {
      uint32_t seq;
      memcpy(&seq, body, 4);
      ackReceived(h.src, seq);
    }
    break;
  case P_RING:
  case P_ACCEPT:
  case P_DECLINE:
  case P_HANGUP: handleSignal(h, body, blen); break;
  case P_AUDIO:
    if (s_call == ChatService::CallState::Active && !memcmp(h.src, s_callPeer, 6) && blen >= 160)
      AudioService::callFrame(body);
    break;
  case P_MAIL: mailChunkReceived(h.src, body, blen); break;
  case P_MAILACK:
    if (blen >= sizeof(MailAckBody)) {
      MailAckBody a;
      memcpy(&a, body, sizeof(a));
      mailAckReceived(h.src, a);
    }
    break;
  case P_KEEPALIVE: break;
  default: break;
  }
}

void pollUdp(int sock) {
  if (sock < 0 || !s_udpBuf) return;
  for (int i = 0; i < 8; ++i) {
    sockaddr_in from = {};
    socklen_t fl = sizeof(from);
    int n = lwip_recvfrom(sock, s_udpBuf, kUdpBufBytes, 0, reinterpret_cast<sockaddr *>(&from), &fl);
    if (n <= 0) return;
    process(s_udpBuf, (size_t)n, 0, 1, from.sin_addr.s_addr);
  }
}

// ---------------------------------------------------------------- ESP-NOW callbacks (Wi-Fi task)
void onRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  if (!s_rx || len < (int)sizeof(Hdr) || len > (int)kEspNowMax) return;
  RxItem it;
  it.data = static_cast<uint8_t *>(heap_caps_malloc((size_t)len, MALLOC_CAP_SPIRAM));
  if (!it.data) return;
  memcpy(it.data, data, (size_t)len);
  it.len = (uint16_t)len;
  it.rssi = (info && info->rx_ctrl) ? (int8_t)info->rx_ctrl->rssi : (int8_t)-90;
  if (xQueueSend(s_rx, &it, 0) != pdTRUE) heap_caps_free(it.data);
}


// ---------------------------------------------------------------- TX commands from other tasks
void handleTx(ChatTx &t) {
  using CS = ChatService::CallState;
  switch (t.op) {
  case ChatOp::SendText: {
    char nick[17] = {0};
    myNick(nick);
    uint8_t body[16 + 1 + 201] = {0};
    memcpy(body, nick, 16);
    bool bcast = macIsBroadcast(t.mac);
    body[16] = bcast ? 1 : 0;
    size_t tl = t.data ? strnlen(static_cast<char *>(t.data), 200) : 0;
    memcpy(body + 17, t.data, tl);
    body[17 + tl] = 0;
    if (bcast) {
      uint8_t pkt[kEspNowMax];
      size_t len = build(pkt, P_TEXT, t.requestId, body, 18 + tl);
      bool ok = txRaw(kBcast, pkt, len, kPortChat);
      ChatStore::setState(t.mac, t.requestId, ok ? 1 : 2);
      postAck(t.mac, t.requestId, ok);
    } else {
      sendReliable(t.mac, P_TEXT, t.requestId, body, 18 + tl);
    }
    break;
  }
  case ChatOp::SendMail:
    if (s_mailQCount < kMailQueue) {
      MailJob &j = s_mailQ[s_mailQCount++];
      memcpy(j.mac, t.mac, 6);
      j.mailId = (uint32_t)t.len;
      j.requestId = t.requestId;
    } else {
      MailStore::setState((uint32_t)t.len, MailState::Failed);
      EventBus::postUi(EventType::MailSendResult, 0, (int32_t)t.len, t.requestId);
    }
    break;
  case ChatOp::Ring:
    if (s_call == CS::Idle) {
      memcpy(s_callPeer, t.mac, 6);
      s_callStartMs = millis();
      setCall(CS::RingingOut);
      char nick[17] = {0};
      myNick(nick);
      sendReliable(t.mac, P_RING, nextCtlSeq(), nick, 16);
    }
    break;
  case ChatOp::Accept:
    if (s_call == CS::RingingIn) {
      sendReliable(s_callPeer, P_ACCEPT, nextCtlSeq(), nullptr, 0);
      setCall(CS::Active);
      s_callLastRxMs = s_callLastTxMs = millis();
      AudioService::callStart();
    }
    break;
  case ChatOp::Decline:
    if (s_call == CS::RingingIn) {
      sendReliable(s_callPeer, P_DECLINE, nextCtlSeq(), nullptr, 0);
      setCall(CS::Idle);
    }
    break;
  case ChatOp::Hangup: endCall(false, true); break;
  case ChatOp::AudioFrame:
    if (s_call == CS::Active && t.data) {
      uint8_t pkt[sizeof(Hdr) + 160];
      size_t len = build(pkt, P_AUDIO, 0, t.data, 160);
      txRaw(s_callPeer, pkt, len, kPortChat);
      s_callLastTxMs = millis();
    }
    break;
  case ChatOp::Beacon: sendBeacon(); break;
  }
  if (t.data) heap_caps_free(t.data);
}

bool enqueue(ChatTx &t) {
  QueueHandle_t q = EventBus::chatTxQueue();
  if (q && xQueueSend(q, &t, pdMS_TO_TICKS(10)) == pdTRUE) return true;
  if (t.data) heap_caps_free(t.data);
  return false;
}
} // namespace

namespace ChatService {

void begin() {
  s_rx = xQueueCreate(24, sizeof(RxItem));
  s_peerMutex = xSemaphoreCreateMutex();
  s_pend = static_cast<Pending *>(heap_caps_calloc(kMaxPending, sizeof(Pending), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  s_udpBuf = static_cast<uint8_t *>(heap_caps_malloc(kUdpBufBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  s_mailPkt = static_cast<uint8_t *>(
      heap_caps_malloc(sizeof(Hdr) + sizeof(MailChunkHdr) + kMailChunkUdp, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  esp_wifi_get_mac(WIFI_IF_STA, s_mac);
  // the hub hands over packets that start with kMagic (little-endian: 0x53 0x4F)
  if (!EspNowHub::begin() || !EspNowHub::addHandler(0x53, 0x4F, &onRecv, nullptr)) {
    Log::printf("chat: ESP-NOW unavailable\n");
    return;
  }
  s_espnow = true;
  char m[18];
  macToStr(s_mac, m);
  Log::printf("chat: ESP-NOW ready, mac %s\n", m);
}

void task(void *) {
  uint32_t lastBeacon = 0, lastStat = 0;
  for (;;) {
    RxItem it;
    TickType_t wait = pdMS_TO_TICKS(s_udpUp ? 20 : 50);
    while (xQueueReceive(s_rx, &it, wait) == pdTRUE) {
      process(it.data, it.len, it.rssi, 0, 0);
      heap_caps_free(it.data);
      wait = 0;
    }
    ChatTx t;
    while (xQueueReceive(EventBus::chatTxQueue(), &t, 0) == pdTRUE) handleTx(t);
    udpUpdate();
    pollUdp(s_sockChat);
    pollUdp(s_sockMail);
    uint32_t now = millis();
    pendingTick(now);
    mailTick(now);
    callTick(now);
    if (now - lastBeacon > kBeaconMs || lastBeacon == 0) {
      sendBeacon();
      lastBeacon = now;
    }
    if (now - lastStat > 1000) {
      lastStat = now;
      uint32_t online = 0;
      xSemaphoreTake(s_peerMutex, portMAX_DELAY);
      for (int i = 0; i < s_peerCount; ++i)
        if (now - s_peers[i].lastSeenMs < kPeerOnlineMs) ++online;
      xSemaphoreGive(s_peerMutex);
      SystemState::update([online](SystemStateData &d) { d.peersOnline = online; });
    }
  }
}

bool ready() { return s_espnow; }
void myMac(uint8_t out[6]) { memcpy(out, s_mac, 6); }

uint32_t sendText(const uint8_t mac[6], const char *text) {
  uint32_t seq = ChatStore::nextSeq();
  ChatMessage m = {};
  memcpy(m.mac, mac, 6);
  SysSettings s = Settings::get();
  strlcpy(m.nick, s.nick, sizeof(m.nick));
  oslogic::sanitizeText(text, m.text, sizeof(m.text));
  m.seq = seq;
  m.ts = (uint32_t)time(nullptr);
  m.broadcast = macIsBroadcast(mac);
  m.outgoing = true;
  m.state = 0;
  ChatStore::append(m);
  ChatTx t = {};
  t.op = ChatOp::SendText;
  memcpy(t.mac, mac, 6);
  t.requestId = seq;
  t.data = EventBus::dupString(m.text);
  if (!enqueue(t)) ChatStore::setState(mac, seq, 2);
  return seq;
}

uint32_t sendMail(const uint8_t mac[6], uint32_t mailId) {
  ChatTx t = {};
  t.op = ChatOp::SendMail;
  memcpy(t.mac, mac, 6);
  t.requestId = EventBus::newRequestId();
  t.len = mailId;
  MailStore::setState(mailId, MailState::Sending);
  if (!enqueue(t)) {
    MailStore::setState(mailId, MailState::Failed);
    return 0;
  }
  return t.requestId;
}

void ring(const uint8_t mac[6]) {
  ChatTx t = {};
  t.op = ChatOp::Ring;
  memcpy(t.mac, mac, 6);
  enqueue(t);
}

void accept() {
  ChatTx t = {};
  t.op = ChatOp::Accept;
  enqueue(t);
}

void decline() {
  ChatTx t = {};
  t.op = ChatOp::Decline;
  enqueue(t);
}

void hangup() {
  ChatTx t = {};
  t.op = ChatOp::Hangup;
  enqueue(t);
}

void sendAudioFrame(uint8_t *mulaw160) {
  ChatTx t = {};
  t.op = ChatOp::AudioFrame;
  t.data = mulaw160;
  t.len = 160;
  QueueHandle_t q = EventBus::chatTxQueue();
  if (!q || xQueueSend(q, &t, 0) != pdTRUE) heap_caps_free(mulaw160); // drop rather than stall audio
}

CallState callState() { return s_call; }

bool callPeer(uint8_t out[6]) {
  memcpy(out, s_callPeer, 6);
  return s_call != CallState::Idle;
}

int peers(PeerInfo *out, int max) {
  uint32_t now = millis();
  int n = 0;
  xSemaphoreTake(s_peerMutex, portMAX_DELAY);
  for (int i = 0; i < s_peerCount && n < max; ++i)
    if (now - s_peers[i].lastSeenMs < kPeerOnlineMs) out[n++] = s_peers[i];
  xSemaphoreGive(s_peerMutex);
  for (int i = 1; i < n; ++i) { // strongest first (UDP peers have rssi 0 and sort first)
    PeerInfo t = out[i];
    int j = i - 1;
    while (j >= 0 && out[j].rssi < t.rssi) {
      out[j + 1] = out[j];
      --j;
    }
    out[j + 1] = t;
  }
  return n;
}

bool peerByMac(const uint8_t mac[6], PeerInfo &out) { return peerCopy(mac, out); }
uint32_t packetsSent() { return s_sent; }
uint32_t packetsReceived() { return s_recv; }
uint32_t packetsRetried() { return s_retried; }

} // namespace ChatService
// end of ChatService.cpp
