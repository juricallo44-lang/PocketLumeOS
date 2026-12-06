#include "MessageStores.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <ctype.h>
#include <esp_heap_caps.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "SipService.h"
#include "Storage.h"
#include "SystemState.h"
#include "os_logic/misc.h"
#include "os_logic/sip.h"

// ------------------------------------------------------------------ mac helpers
void macToHex(const uint8_t mac[6], char out[13]) {
  snprintf(out, 13, "%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

void macToStr(const uint8_t mac[6], char out[18]) {
  snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

bool parseMacStr(const char *s, uint8_t out[6]) {
  if (!s) return false;
  int n = 0;
  unsigned v = 0;
  int digits = 0;
  for (const char *p = s; *p && n < 6; ++p) {
    if (*p == ':' || *p == '-') continue;
    if (!isxdigit((unsigned char)*p)) return false;
    v = v * 16 + (unsigned)(isdigit((unsigned char)*p) ? *p - '0' : (tolower((unsigned char)*p) - 'a' + 10));
    if (++digits == 2) {
      out[n++] = (uint8_t)v;
      v = 0;
      digits = 0;
    }
  }
  return n == 6;
}

bool macIsBroadcast(const uint8_t mac[6]) {
  for (int i = 0; i < 6; ++i)
    if (mac[i] != 0xFF) return false;
  return true;
}

namespace {
template <typename T> T *psramArray(int n) {
  return static_cast<T *>(heap_caps_calloc((size_t)n, sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}

void macToJson(JsonObject o, const char *key, const uint8_t mac[6]) {
  char hex[13];
  macToHex(mac, hex);
  o[key] = hex;
}

void macFromJson(JsonVariantConst v, uint8_t mac[6]) {
  memset(mac, 0, 6);
  const char *s = v.as<const char *>();
  if (s) parseMacStr(s, mac);
}

// ================================================================== ChatStore
ChatThread *s_threads = nullptr;
int s_threadCount = 0;
uint32_t s_seq = 0;
constexpr const char *kMsgDir = FS_ROOT "/msgs";
constexpr const char *kMsgIndex = FS_ROOT "/msgs/index.json";
constexpr int64_t kLogTrimBytes = 48 * 1024;

int findThread(const uint8_t mac[6]) {
  for (int i = 0; i < s_threadCount; ++i)
    if (!memcmp(s_threads[i].mac, mac, 6)) return i;
  return -1;
}

void sortThreads() {
  for (int i = 1; i < s_threadCount; ++i) {
    ChatThread t = s_threads[i];
    int j = i - 1;
    while (j >= 0 && s_threads[j].ts < t.ts) {
      s_threads[j + 1] = s_threads[j];
      --j;
    }
    s_threads[j + 1] = t;
  }
}

void saveThreads() {
  JsonDocument doc(Json::psram());
  JsonArray arr = doc["threads"].to<JsonArray>();
  for (int i = 0; i < s_threadCount; ++i) {
    JsonObject o = arr.add<JsonObject>();
    macToJson(o, "mac", s_threads[i].mac);
    o["nick"] = s_threads[i].nick;
    o["last"] = s_threads[i].last;
    o["ts"] = (int64_t)s_threads[i].ts;
    o["unread"] = s_threads[i].unread;
  }
  doc["seq"] = s_seq;
  Storage::saveJson(kMsgIndex, doc);
}

void publishUnread() {
  uint16_t n = ChatStore::totalUnread();
  SystemState::update([n](SystemStateData &d) { d.unreadMsgs = n; });
}

void logPath(const uint8_t mac[6], char *out, size_t cap) {
  char hex[13];
  macToHex(mac, hex);
  snprintf(out, cap, "%s/%s.log", kMsgDir, hex);
}

// replace tabs/newlines so a message stays on one log line
void flatten(const char *in, char *out, size_t cap) {
  size_t o = 0;
  for (const char *p = in; *p && o + 1 < cap; ++p) out[o++] = (*p == '\t' || *p == '\n' || *p == '\r') ? ' ' : *p;
  out[o] = 0;
}

// parse "M\tts\tdir\tstate\tseq\tnick\ttext" / "S\tseq\tstate"
bool parseLine(char *line, ChatMessage &m, bool &isState, uint32_t &seq, uint8_t &state) {
  char *f[7];
  int n = 0;
  f[n++] = line;
  for (char *p = line; *p && n < 7; ++p)
    if (*p == '\t') {
      *p = 0;
      f[n++] = p + 1;
    }
  if (f[0][0] == 'S' && n >= 3) {
    isState = true;
    seq = (uint32_t)strtoul(f[1], nullptr, 10);
    state = (uint8_t)atoi(f[2]);
    return true;
  }
  if (f[0][0] != 'M' || n < 7) return false;
  isState = false;
  m.ts = (uint32_t)strtoul(f[1], nullptr, 10);
  m.outgoing = f[2][0] == '1';
  m.state = (uint8_t)atoi(f[3]);
  m.seq = (uint32_t)strtoul(f[4], nullptr, 10);
  strlcpy(m.nick, f[5], sizeof(m.nick));
  strlcpy(m.text, f[6], sizeof(m.text));
  return true;
}

void trimLog(const uint8_t mac[6]);
} // namespace

namespace ChatStore {

void begin() {
  FsLock l;
  if (!s_threads) s_threads = psramArray<ChatThread>(kMaxThreads);
  if (!s_threads) return;
  Storage::mkdirs(kMsgDir);
  s_threadCount = 0;
  JsonDocument doc(Json::psram());
  if (Storage::loadJson(kMsgIndex, doc)) {
    s_seq = doc["seq"] | 0u;
    for (JsonObjectConst o : doc["threads"].as<JsonArrayConst>()) {
      if (s_threadCount >= kMaxThreads) break;
      ChatThread &t = s_threads[s_threadCount++];
      memset(&t, 0, sizeof(t));
      macFromJson(o["mac"], t.mac);
      strlcpy(t.nick, o["nick"] | "", sizeof(t.nick));
      strlcpy(t.last, o["last"] | "", sizeof(t.last));
      t.ts = (time_t)(o["ts"] | (int64_t)0);
      t.unread = o["unread"] | 0;
    }
  }
  if (s_seq == 0) s_seq = esp_random() & 0xFFFF;
  sortThreads();
  SipChatStore::begin();
  publishUnread();
}

int threadCount() {
  FsLock l;
  return s_threadCount;
}

bool thread(int idx, ChatThread &out) {
  FsLock l;
  if (idx < 0 || idx >= s_threadCount) return false;
  out = s_threads[idx];
  return true;
}

int load(const uint8_t mac[6], ChatMessage *out, int max) {
  char path[64];
  logPath(mac, path, sizeof(path));
  FsLock l;
  FILE *f = fopen(path, "r");
  if (!f) return 0;
  int count = 0; // ring of the last `max` messages
  int head = 0;
  char line[320];
  while (fgets(line, sizeof(line), f)) {
    size_t n = strlen(line);
    while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
    ChatMessage m = {};
    bool isState = false;
    uint32_t seq = 0;
    uint8_t st = 0;
    if (!parseLine(line, m, isState, seq, st)) continue;
    if (isState) {
      for (int i = 0; i < count; ++i) {
        ChatMessage &x = out[(head + i) % max];
        if (x.outgoing && x.seq == seq) x.state = st;
      }
      continue;
    }
    memcpy(m.mac, mac, 6);
    m.broadcast = macIsBroadcast(mac);
    if (count < max) {
      out[(head + count) % max] = m;
      ++count;
    } else {
      out[head] = m;
      head = (head + 1) % max;
    }
  }
  fclose(f);
  if (head) { // rotate so the oldest is first
    ChatMessage *tmp = psramArray<ChatMessage>(max);
    if (tmp) {
      for (int i = 0; i < count; ++i) tmp[i] = out[(head + i) % max];
      memcpy(out, tmp, sizeof(ChatMessage) * (size_t)count);
      heap_caps_free(tmp);
    }
  }
  return count;
}

void append(const ChatMessage &m) {
  FsLock l;
  if (!s_threads) return;
  char path[64];
  logPath(m.mac, path, sizeof(path));
  char text[201], nick[17];
  flatten(m.text, text, sizeof(text));
  flatten(m.nick, nick, sizeof(nick));
  char line[300];
  snprintf(line, sizeof(line), "M\t%lu\t%d\t%u\t%lu\t%s\t%s", (unsigned long)m.ts, m.outgoing ? 1 : 0, m.state,
           (unsigned long)m.seq, nick, text);
  Storage::appendLine(path, line);
  int i = findThread(m.mac);
  if (i < 0) {
    if (s_threadCount >= kMaxThreads) { // drop the oldest thread index entry (its log stays readable)
      --s_threadCount;
    }
    i = s_threadCount++;
    memset(&s_threads[i], 0, sizeof(ChatThread));
    memcpy(s_threads[i].mac, m.mac, 6);
  }
  ChatThread &t = s_threads[i];
  if (macIsBroadcast(m.mac)) strlcpy(t.nick, "Everyone nearby", sizeof(t.nick));
  else if (!m.outgoing && m.nick[0]) strlcpy(t.nick, m.nick, sizeof(t.nick));
  strlcpy(t.last, text, sizeof(t.last));
  t.ts = (time_t)m.ts;
  if (!m.outgoing) ++t.unread;
  sortThreads();
  saveThreads();
  publishUnread();
  if (Storage::fileSize(path) > kLogTrimBytes) trimLog(m.mac);
}

void setState(const uint8_t mac[6], uint32_t seq, uint8_t state) {
  char path[64];
  logPath(mac, path, sizeof(path));
  char line[40];
  snprintf(line, sizeof(line), "S\t%lu\t%u", (unsigned long)seq, state);
  Storage::appendLine(path, line);
}

void markRead(const uint8_t mac[6]) {
  FsLock l;
  int i = findThread(mac);
  if (i < 0 || s_threads[i].unread == 0) return;
  s_threads[i].unread = 0;
  saveThreads();
  publishUnread();
}

void removeThread(const uint8_t mac[6]) {
  FsLock l;
  char path[64];
  logPath(mac, path, sizeof(path));
  Storage::remove(path);
  int i = findThread(mac);
  if (i < 0) return;
  for (int j = i; j < s_threadCount - 1; ++j) s_threads[j] = s_threads[j + 1];
  --s_threadCount;
  saveThreads();
  publishUnread();
}

uint16_t totalUnread() {
  FsLock l;
  uint32_t n = 0;
  for (int i = 0; i < s_threadCount; ++i) n += s_threads[i].unread;
  return (uint16_t)(n > 999 ? 999 : n);
}

uint32_t nextSeq() {
  FsLock l;
  ++s_seq;
  if ((s_seq & 0x3F) == 0) saveThreads(); // persist periodically so seqs stay unique across boots
  return s_seq;
}

} // namespace ChatStore

// ============================================================================ SIP (Linphone) chat
namespace {
constexpr const char *kSipMsgIndex = FS_ROOT "/messages/sip_index.json";
SipChatThread *s_sipThreads = nullptr;
int s_sipThreadCount = 0;
uint32_t s_sipSeq = 0;

uint32_t sipHash(const char *uri) {
  uint32_t h = 2166136261u;
  if (uri) {
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(uri); *p; ++p) {
      unsigned char c = *p;
      if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
      h ^= c;
      h *= 16777619u;
    }
  }
  return h;
}

void sipLogPath(const char *uri, char *out, size_t cap) {
  snprintf(out, cap, "%s/sip_%08lx.log", kMsgDir, (unsigned long)sipHash(uri));
}

int findSipThread(const char *uri) {
  for (int i = 0; i < s_sipThreadCount; ++i)
    if (!strcasecmp(s_sipThreads[i].peerUri, uri)) return i;
  return -1;
}

void sortSipThreads() {
  for (int i = 1; i < s_sipThreadCount; ++i) {
    SipChatThread k = s_sipThreads[i];
    int j = i - 1;
    while (j >= 0 && s_sipThreads[j].ts < k.ts) {
      s_sipThreads[j + 1] = s_sipThreads[j];
      --j;
    }
    s_sipThreads[j + 1] = k;
  }
}

void saveSipThreads() {
  JsonDocument doc(Json::psram());
  doc["seq"] = s_sipSeq;
  JsonArray arr = doc["threads"].to<JsonArray>();
  for (int i = 0; i < s_sipThreadCount; ++i) {
    JsonObject o = arr.add<JsonObject>();
    o["uri"] = s_sipThreads[i].peerUri;
    o["name"] = s_sipThreads[i].peerName;
    o["last"] = s_sipThreads[i].last;
    o["ts"] = (int64_t)s_sipThreads[i].ts;
    o["unread"] = s_sipThreads[i].unread;
  }
  Storage::saveJson(kSipMsgIndex, doc);
}

void publishAllUnread() {
  uint32_t n = ChatStore::totalUnread() + SipChatStore::totalUnread();
  if (n > 999) n = 999;
  SystemState::update([n](SystemStateData &d) { d.unreadMsgs = (uint16_t)n; });
}
} // namespace

namespace SipChatStore {

void begin() {
  FsLock l;
  if (!s_sipThreads) s_sipThreads = psramArray<SipChatThread>(kMaxThreads);
  if (!s_sipThreads) return;
  Storage::mkdirs(kMsgDir);
  s_sipThreadCount = 0;
  JsonDocument doc(Json::psram());
  if (Storage::loadJson(kSipMsgIndex, doc)) {
    s_sipSeq = doc["seq"] | 0u;
    for (JsonObjectConst o : doc["threads"].as<JsonArrayConst>()) {
      if (s_sipThreadCount >= kMaxThreads) break;
      SipChatThread &t = s_sipThreads[s_sipThreadCount++];
      memset(&t, 0, sizeof(t));
      strlcpy(t.peerUri, o["uri"] | "", sizeof(t.peerUri));
      strlcpy(t.peerName, o["name"] | "", sizeof(t.peerName));
      strlcpy(t.last, o["last"] | "", sizeof(t.last));
      t.ts = (time_t)(o["ts"] | (int64_t)0);
      t.unread = o["unread"] | 0;
    }
  }
  if (s_sipSeq == 0) s_sipSeq = (esp_random() & 0xFFFF) + 1;
  sortSipThreads();
}

int threadCount() {
  FsLock l;
  return s_sipThreadCount;
}

bool thread(int idx, SipChatThread &out) {
  FsLock l;
  if (idx < 0 || idx >= s_sipThreadCount) return false;
  out = s_sipThreads[idx];
  return true;
}

int load(const char *peerUri, SipChatMsg *out, int max) {
  if (!peerUri || !peerUri[0] || !out || max <= 0) return 0;
  char path[64];
  sipLogPath(peerUri, path, sizeof(path));
  FsLock l;
  FILE *f = fopen(path, "r");
  if (!f) return 0;
  int count = 0;
  int head = 0;
  char line[640];
  while (fgets(line, sizeof(line), f)) {
    size_t n = strlen(line);
    while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
    if (line[0] == 'S' && line[1] == '\t') {
      uint32_t seq = 0;
      unsigned st = 0;
      if (sscanf(line + 2, "%lu\t%u", (unsigned long *)&seq, &st) == 2) {
        for (int i = 0; i < count; ++i) {
          SipChatMsg &x = out[(head + i) % max];
          if (x.seq == seq) x.state = (uint8_t)st;
        }
      }
      continue;
    }
    if (line[0] != 'M' || line[1] != '\t') continue;
    char *p = line + 2;
    char *flds[5] = {};
    int nf = 0;
    while (nf < 5 && p) {
      flds[nf++] = p;
      if (nf < 5) {
        char *tab = strchr(p, '\t');
        if (!tab) break;
        *tab = 0;
        p = tab + 1;
      }
    }
    if (nf < 5) continue;
    SipChatMsg m = {};
    strlcpy(m.peerUri, peerUri, sizeof(m.peerUri));
    m.seq = (uint32_t)strtoul(flds[0], nullptr, 10);
    m.ts = (uint32_t)strtoul(flds[1], nullptr, 10);
    m.outgoing = flds[2][0] == '1';
    m.state = (uint8_t)atoi(flds[3]);
    strlcpy(m.text, flds[4], sizeof(m.text));
    if (count < max) {
      out[(head + count) % max] = m;
      ++count;
    } else {
      out[head] = m;
      head = (head + 1) % max;
    }
  }
  fclose(f);
  if (head != 0 && count > 0) {
    SipChatMsg *tmp = psramArray<SipChatMsg>(count);
    if (tmp) {
      for (int i = 0; i < count; ++i) tmp[i] = out[(head + i) % max];
      memcpy(out, tmp, sizeof(SipChatMsg) * (size_t)count);
      heap_caps_free(tmp);
    }
  }
  return count;
}

void append(const SipChatMsg &m) {
  if (!m.peerUri[0]) return;
  FsLock l;
  if (!s_sipThreads) return;
  char clean[512];
  strlcpy(clean, m.text, sizeof(clean));
  for (char *p = clean; *p; ++p)
    if (*p == '\t' || *p == '\r' || *p == '\n') *p = ' ';
  char path[64];
  sipLogPath(m.peerUri, path, sizeof(path));
  char line[600];
  snprintf(line, sizeof(line), "M\t%lu\t%lu\t%d\t%u\t%s", (unsigned long)m.seq, (unsigned long)m.ts,
           m.outgoing ? 1 : 0, (unsigned)m.state, clean);
  Storage::appendLine(path, line);

  int i = findSipThread(m.peerUri);
  if (i < 0) {
    if (s_sipThreadCount >= kMaxThreads) i = kMaxThreads - 1;
    else i = s_sipThreadCount++;
    memset(&s_sipThreads[i], 0, sizeof(SipChatThread));
    strlcpy(s_sipThreads[i].peerUri, m.peerUri, sizeof(s_sipThreads[i].peerUri));
  }
  if (m.peerName[0]) strlcpy(s_sipThreads[i].peerName, m.peerName, sizeof(s_sipThreads[i].peerName));
  strlcpy(s_sipThreads[i].last, clean, sizeof(s_sipThreads[i].last));
  s_sipThreads[i].ts = (time_t)m.ts;
  if (!m.outgoing && s_sipThreads[i].unread < 999) ++s_sipThreads[i].unread;
  sortSipThreads();
  saveSipThreads();
  publishAllUnread();
}

void setState(const char *peerUri, uint32_t seq, uint8_t state) {
  if (!peerUri || !peerUri[0]) return;
  char path[64];
  sipLogPath(peerUri, path, sizeof(path));
  char line[40];
  snprintf(line, sizeof(line), "S\t%lu\t%u", (unsigned long)seq, (unsigned)state);
  Storage::appendLine(path, line);
}

void markRead(const char *peerUri) {
  if (!peerUri || !peerUri[0]) return;
  FsLock l;
  int i = findSipThread(peerUri);
  if (i < 0 || s_sipThreads[i].unread == 0) return;
  s_sipThreads[i].unread = 0;
  saveSipThreads();
  publishAllUnread();
}

void removeThread(const char *peerUri) {
  if (!peerUri || !peerUri[0]) return;
  FsLock l;
  char path[64];
  sipLogPath(peerUri, path, sizeof(path));
  Storage::remove(path);
  int i = findSipThread(peerUri);
  if (i < 0) return;
  for (int j = i; j < s_sipThreadCount - 1; ++j) s_sipThreads[j] = s_sipThreads[j + 1];
  --s_sipThreadCount;
  saveSipThreads();
  publishAllUnread();
}

uint16_t totalUnread() {
  FsLock l;
  uint32_t n = 0;
  for (int i = 0; i < s_sipThreadCount; ++i) n += s_sipThreads[i].unread;
  return (uint16_t)(n > 999 ? 999 : n);
}

uint32_t nextSeq() {
  FsLock l;
  ++s_sipSeq;
  if ((s_sipSeq & 0x3F) == 0) saveSipThreads();
  return s_sipSeq;
}

} // namespace SipChatStore

namespace {
void trimLog(const uint8_t mac[6]) {
  constexpr int kKeep = 120;
  ChatMessage *msgs = psramArray<ChatMessage>(kKeep);
  if (!msgs) return;
  int n = ChatStore::load(mac, msgs, kKeep);
  char path[64];
  logPath(mac, path, sizeof(path));
  size_t cap = (size_t)n * 300 + 1;
  char *buf = static_cast<char *>(heap_caps_malloc(cap, MALLOC_CAP_SPIRAM));
  if (buf) {
    size_t o = 0;
    for (int i = 0; i < n; ++i) {
      const ChatMessage &m = msgs[i];
      int w = snprintf(buf + o, cap - o, "M\t%lu\t%d\t%u\t%lu\t%s\t%s\n", (unsigned long)m.ts, m.outgoing ? 1 : 0, m.state,
                       (unsigned long)m.seq, m.nick, m.text);
      if (w > 0) o += (size_t)w;
    }
    Storage::writeAtomic(path, buf, o);
    heap_caps_free(buf);
  }
  heap_caps_free(msgs);
}

// ================================================================== MailStore
MailHeader *s_mail = nullptr;
int s_mailCount = 0;
uint32_t s_mailNextId = 1;
constexpr const char *kMailDir = FS_ROOT "/mail";
constexpr const char *kMailIndex = FS_ROOT "/mail/index.json";

void mailBodyPath(uint32_t id, char *out, size_t cap) { snprintf(out, cap, "%s/%lu.txt", kMailDir, (unsigned long)id); }

void sortMail() {
  for (int i = 1; i < s_mailCount; ++i) {
    MailHeader t = s_mail[i];
    int j = i - 1;
    while (j >= 0 && s_mail[j].ts < t.ts) {
      s_mail[j + 1] = s_mail[j];
      --j;
    }
    s_mail[j + 1] = t;
  }
}

void saveMailIndex() {
  JsonDocument doc(Json::psram());
  doc["next"] = s_mailNextId;
  JsonArray arr = doc["mail"].to<JsonArray>();
  for (int i = 0; i < s_mailCount; ++i) {
    const MailHeader &h = s_mail[i];
    JsonObject o = arr.add<JsonObject>();
    o["id"] = h.id;
    o["f"] = (int)h.folder;
    o["st"] = (int)h.state;
    o["rd"] = h.read;
    o["ts"] = (int64_t)h.ts;
    macToJson(o, "mac", h.peerMac);
    o["from"] = h.from;
    o["to"] = h.to;
    o["subj"] = h.subject;
    o["snip"] = h.snippet;
  }
  Storage::saveJson(kMailIndex, doc);
}

int mailIndexOf(uint32_t id) {
  for (int i = 0; i < s_mailCount; ++i)
    if (s_mail[i].id == id) return i;
  return -1;
}

void makeSnippet(const char *body, char *out, size_t cap) {
  size_t o = 0;
  bool space = false;
  for (const char *p = body; *p && o + 1 < cap; ++p) {
    char c = *p;
    if (c == '\n' || c == '\r' || c == '\t') c = ' ';
    if (c == ' ' && (space || o == 0)) continue;
    space = c == ' ';
    out[o++] = c;
  }
  out[o] = 0;
}

void publishMailUnread() {
  uint16_t n = MailStore::unreadInbox();
  SystemState::update([n](SystemStateData &d) { d.unreadMail = n; });
}

bool icontains(const char *hay, const char *needle) {
  size_t nl = strlen(needle);
  if (!nl) return true;
  for (const char *p = hay; *p; ++p)
    if (strncasecmp(p, needle, nl) == 0) return true;
  return false;
}
} // namespace

namespace MailStore {

void begin() {
  FsLock l;
  if (!s_mail) s_mail = psramArray<MailHeader>(kMax);
  if (!s_mail) return;
  Storage::mkdirs(kMailDir);
  s_mailCount = 0;
  JsonDocument doc(Json::psram());
  if (Storage::loadJson(kMailIndex, doc)) {
    s_mailNextId = doc["next"] | 1u;
    for (JsonObjectConst o : doc["mail"].as<JsonArrayConst>()) {
      if (s_mailCount >= kMax) break;
      MailHeader &h = s_mail[s_mailCount++];
      memset(&h, 0, sizeof(h));
      h.id = o["id"] | 0u;
      int f = o["f"] | 0;
      h.folder = (MailFolder)(f < 0 || f >= (int)MailFolder::Count ? 0 : f);
      h.state = (MailState)(o["st"] | 0);
      h.read = o["rd"] | false;
      h.ts = (time_t)(o["ts"] | (int64_t)0);
      macFromJson(o["mac"], h.peerMac);
      strlcpy(h.from, o["from"] | "", sizeof(h.from));
      strlcpy(h.to, o["to"] | "", sizeof(h.to));
      strlcpy(h.subject, o["subj"] | "", sizeof(h.subject));
      strlcpy(h.snippet, o["snip"] | "", sizeof(h.snippet));
      // a mail that was mid-send at power loss is failed, not "sending"
      if (h.state == MailState::Sending) h.state = MailState::Failed;
      if (h.id >= s_mailNextId) s_mailNextId = h.id + 1;
    }
  }
  sortMail();
  publishMailUnread();
}

int count(MailFolder f) {
  FsLock l;
  int n = 0;
  for (int i = 0; i < s_mailCount; ++i)
    if (s_mail[i].folder == f) ++n;
  return n;
}

bool header(MailFolder f, int idx, MailHeader &out) {
  FsLock l;
  for (int i = 0; i < s_mailCount; ++i) {
    if (s_mail[i].folder != f) continue;
    if (idx-- == 0) {
      out = s_mail[i];
      return true;
    }
  }
  return false;
}

bool find(uint32_t id, MailHeader &out) {
  FsLock l;
  int i = mailIndexOf(id);
  if (i < 0) return false;
  out = s_mail[i];
  return true;
}

char *loadBody(uint32_t id) {
  char path[64];
  mailBodyPath(id, path, sizeof(path));
  size_t len = 0;
  char *b = Storage::readAll(path, &len, kBodyMax + 1);
  if (b) return b;
  b = static_cast<char *>(heap_caps_calloc(1, 1, MALLOC_CAP_SPIRAM));
  return b;
}

uint32_t save(MailHeader &h, const char *body) {
  FsLock l;
  if (!s_mail) return 0;
  char *safeBody = static_cast<char *>(heap_caps_malloc(kBodyMax + 1, MALLOC_CAP_SPIRAM));
  if (!safeBody) return 0;
  int i = h.id ? mailIndexOf(h.id) : -1;
  if (i < 0) {
    if (s_mailCount >= kMax) { // drop the oldest trash item, else the oldest mail
      int victim = -1;
      for (int k = s_mailCount - 1; k >= 0 && victim < 0; --k)
        if (s_mail[k].folder == MailFolder::Trash) victim = k;
      if (victim < 0) victim = s_mailCount - 1;
      MailStore::remove(s_mail[victim].id);
    }
    if (!h.id) h.id = s_mailNextId++;
    i = s_mailCount++;
  }
  oslogic::sanitizeText(body ? body : "", safeBody, kBodyMax + 1);
  makeSnippet(safeBody, h.snippet, sizeof(h.snippet));
  s_mail[i] = h;
  char path[64];
  mailBodyPath(h.id, path, sizeof(path));
  Storage::writeTextAtomic(path, safeBody);
  heap_caps_free(safeBody);
  sortMail();
  saveMailIndex();
  publishMailUnread();
  return h.id;
}

bool move(uint32_t id, MailFolder to) {
  FsLock l;
  int i = mailIndexOf(id);
  if (i < 0) return false;
  s_mail[i].folder = to;
  saveMailIndex();
  publishMailUnread();
  return true;
}

bool remove(uint32_t id) {
  FsLock l;
  int i = mailIndexOf(id);
  if (i < 0) return false;
  char path[64];
  mailBodyPath(id, path, sizeof(path));
  Storage::remove(path);
  for (int j = i; j < s_mailCount - 1; ++j) s_mail[j] = s_mail[j + 1];
  --s_mailCount;
  saveMailIndex();
  publishMailUnread();
  return true;
}

void markRead(uint32_t id, bool read) {
  FsLock l;
  int i = mailIndexOf(id);
  if (i < 0 || s_mail[i].read == read) return;
  s_mail[i].read = read;
  saveMailIndex();
  publishMailUnread();
}

void setState(uint32_t id, MailState st) {
  FsLock l;
  int i = mailIndexOf(id);
  if (i < 0) return;
  s_mail[i].state = st;
  saveMailIndex();
}

uint16_t unreadInbox() {
  FsLock l;
  uint16_t n = 0;
  for (int i = 0; i < s_mailCount; ++i)
    if (s_mail[i].folder == MailFolder::Inbox && !s_mail[i].read) ++n;
  return n;
}

int search(const char *query, uint32_t *ids, int max) {
  FsLock l;
  int n = 0;
  for (int i = 0; i < s_mailCount && n < max; ++i) {
    const MailHeader &h = s_mail[i];
    if (h.folder == MailFolder::Trash) continue;
    if (icontains(h.subject, query) || icontains(h.from, query) || icontains(h.to, query) || icontains(h.snippet, query))
      ids[n++] = h.id;
  }
  return n;
}

char *encodeWire(const MailHeader &h, const char *body, size_t *len) {
  JsonDocument doc(Json::psram());
  doc["from"] = h.from;
  doc["subj"] = h.subject;
  doc["body"] = body ? body : "";
  doc["ts"] = (int64_t)h.ts;
  size_t n = measureJson(doc);
  char *buf = static_cast<char *>(heap_caps_malloc(n + 1, MALLOC_CAP_SPIRAM));
  if (!buf) return nullptr;
  serializeJson(doc, buf, n + 1);
  *len = n;
  return buf;
}

bool storeIncoming(const uint8_t mac[6], const char *json, size_t len, uint32_t &idOut) {
  JsonDocument doc(Json::psram());
  if (deserializeJson(doc, json, len)) return false;
  MailHeader h = {};
  h.folder = MailFolder::Inbox;
  h.state = MailState::Received;
  h.read = false;
  h.ts = (time_t)(doc["ts"] | (int64_t)time(nullptr));
  memcpy(h.peerMac, mac, 6);
  char tmp[sizeof(h.subject)];
  oslogic::sanitizeText(doc["from"] | "Unknown", tmp, sizeof(h.from));
  strlcpy(h.from, tmp, sizeof(h.from));
  oslogic::sanitizeText(doc["subj"] | "(no subject)", h.subject, sizeof(h.subject));
  strlcpy(h.to, "Me", sizeof(h.to));
  idOut = save(h, doc["body"] | "");
  return idOut != 0;
}

} // namespace MailStore

// ================================================================== ContactsStore
namespace {
Contact *s_contacts = nullptr;
int s_contactCount = 0;
uint32_t s_contactNextId = 1;
constexpr const char *kContactsPath = FS_ROOT "/contacts.json";

void sortContacts() {
  for (int i = 1; i < s_contactCount; ++i) {
    Contact t = s_contacts[i];
    int j = i - 1;
    while (j >= 0 && strcasecmp(s_contacts[j].name, t.name) > 0) {
      s_contacts[j + 1] = s_contacts[j];
      --j;
    }
    s_contacts[j + 1] = t;
  }
}

void saveContacts() {
  JsonDocument doc(Json::psram());
  doc["next"] = s_contactNextId;
  JsonArray arr = doc["contacts"].to<JsonArray>();
  for (int i = 0; i < s_contactCount; ++i) {
    const Contact &c = s_contacts[i];
    JsonObject o = arr.add<JsonObject>();
    o["id"] = c.id;
    o["name"] = c.name;
    o["phone"] = c.phone;
    o["email"] = c.email;
    o["note"] = c.note;
    macToJson(o, "mac", c.mac);
    if (c.sip[0]) o["sip"] = c.sip;
    o["fav"] = c.fav;
    o["color"] = c.color;
  }
  Storage::saveJson(kContactsPath, doc);
}

int contactIndexOf(uint32_t id) {
  for (int i = 0; i < s_contactCount; ++i)
    if (s_contacts[i].id == id) return i;
  return -1;
}

// digits only, last 9 significant digits (ignores country prefixes)
void phoneKey(const char *in, char *out, size_t cap) {
  char d[32];
  size_t n = 0;
  for (const char *p = in; *p && n + 1 < sizeof(d); ++p)
    if (isdigit((unsigned char)*p)) d[n++] = *p;
  d[n] = 0;
  const char *start = n > 9 ? d + (n - 9) : d;
  strlcpy(out, start, cap);
}

bool macZero(const uint8_t mac[6]) {
  for (int i = 0; i < 6; ++i)
    if (mac[i]) return false;
  return true;
}
} // namespace

namespace ContactsStore {

void begin() {
  FsLock l;
  if (!s_contacts) s_contacts = psramArray<Contact>(kMax);
  if (!s_contacts) return;
  s_contactCount = 0;
  JsonDocument doc(Json::psram());
  if (Storage::loadJson(kContactsPath, doc)) {
    s_contactNextId = doc["next"] | 1u;
    for (JsonObjectConst o : doc["contacts"].as<JsonArrayConst>()) {
      if (s_contactCount >= kMax) break;
      Contact &c = s_contacts[s_contactCount++];
      memset(&c, 0, sizeof(c));
      c.id = o["id"] | 0u;
      strlcpy(c.name, o["name"] | "", sizeof(c.name));
      strlcpy(c.phone, o["phone"] | "", sizeof(c.phone));
      strlcpy(c.email, o["email"] | "", sizeof(c.email));
      strlcpy(c.note, o["note"] | "", sizeof(c.note));
      macFromJson(o["mac"], c.mac);
      strlcpy(c.sip, o["sip"] | "", sizeof(c.sip));
      c.fav = o["fav"] | false;
      c.color = o["color"] | 0;
      if (c.id >= s_contactNextId) s_contactNextId = c.id + 1;
    }
  }
  sortContacts();
}

int count() {
  FsLock l;
  return s_contactCount;
}

bool get(int idx, Contact &out) {
  FsLock l;
  if (idx < 0 || idx >= s_contactCount) return false;
  out = s_contacts[idx];
  return true;
}

bool byId(uint32_t id, Contact &out) {
  FsLock l;
  int i = contactIndexOf(id);
  if (i < 0) return false;
  out = s_contacts[i];
  return true;
}

uint32_t add(Contact &c) {
  FsLock l;
  if (!s_contacts || s_contactCount >= kMax) return 0;
  c.id = s_contactNextId++;
  if (c.color == 0) c.color = (uint8_t)(1 + (oslogic::fnv1a32(c.name) % 8));
  s_contacts[s_contactCount++] = c;
  sortContacts();
  saveContacts();
  return c.id;
}

bool update(const Contact &c) {
  FsLock l;
  int i = contactIndexOf(c.id);
  if (i < 0) return false;
  s_contacts[i] = c;
  sortContacts();
  saveContacts();
  return true;
}

bool remove(uint32_t id) {
  FsLock l;
  int i = contactIndexOf(id);
  if (i < 0) return false;
  for (int j = i; j < s_contactCount - 1; ++j) s_contacts[j] = s_contacts[j + 1];
  --s_contactCount;
  saveContacts();
  return true;
}

bool findByPhone(const char *phone, Contact &out) {
  char key[16], k2[16];
  phoneKey(phone, key, sizeof(key));
  if (strlen(key) < 3) return false;
  FsLock l;
  for (int i = 0; i < s_contactCount; ++i) {
    phoneKey(s_contacts[i].phone, k2, sizeof(k2));
    if (!strcmp(key, k2)) {
      out = s_contacts[i];
      return true;
    }
  }
  return false;
}

bool findByMac(const uint8_t mac[6], Contact &out) {
  if (macZero(mac)) return false;
  FsLock l;
  for (int i = 0; i < s_contactCount; ++i)
    if (!memcmp(s_contacts[i].mac, mac, 6)) {
      out = s_contacts[i];
      return true;
    }
  return false;
}

bool findBySip(const char *uri, Contact &out) {
  if (!uri || !uri[0]) return false;
  SipService::Account a = SipService::account();
  FsLock l;
  for (int i = 0; i < s_contactCount; ++i)
    if (s_contacts[i].sip[0] && oslogic::sipSameAddress(s_contacts[i].sip, uri, a.server)) {
      out = s_contacts[i];
      return true;
    }
  return false;
}

void displayNameForNumber(const char *number, char *out, size_t cap) {
  Contact c;
  if (findByPhone(number, c)) strlcpy(out, c.name, cap);
  else strlcpy(out, number, cap);
}

} // namespace ContactsStore
