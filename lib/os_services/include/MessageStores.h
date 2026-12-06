// Persistent stores for Messages (ChatStore), Mail (MailStore) and Contacts
// (ContactsStore). RAM mirrors live in PSRAM; every access takes the FS lock
// (recursive), so the chat task and the UI task may both call them.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "ServiceTypes.h"

void macToHex(const uint8_t mac[6], char out[13]);   // "a1b2c3d4e5f6"
void macToStr(const uint8_t mac[6], char out[18]);   // "A1:B2:C3:D4:E5:F6"
bool parseMacStr(const char *s, uint8_t out[6]);     // accepts both forms
bool macIsBroadcast(const uint8_t mac[6]);

// ------------------------------------------------------------------ chat threads
struct ChatThread {
  uint8_t mac[6];
  char nick[17];
  char last[48];
  time_t ts;
  uint16_t unread;
};

namespace ChatStore {
constexpr int kMaxThreads = 32;
void begin();
int threadCount();
bool thread(int idx, ChatThread &out);            // newest first
int load(const uint8_t mac[6], ChatMessage *out, int max); // last `max`, oldest first
void append(const ChatMessage &m);                // creates the thread if needed
void setState(const uint8_t mac[6], uint32_t seq, uint8_t state);
void markRead(const uint8_t mac[6]);
void removeThread(const uint8_t mac[6]);
uint16_t totalUnread();
uint32_t nextSeq();
} // namespace ChatStore

// ------------------------------------------------------------------ SIP (Linphone) text threads
struct SipChatThread {
  char peerUri[128]; // normalized "sip:user@host"
  char peerName[48];
  char last[48];
  time_t ts;
  uint16_t unread;
};

struct SipChatMsg {
  char peerUri[128];
  char peerName[48];
  uint32_t seq;
  uint32_t ts;
  bool outgoing;
  uint8_t state; // 0 sending, 1 delivered, 2 failed
  char text[512];
};

namespace SipChatStore {
constexpr int kMaxThreads = 16;
void begin();
int threadCount();
bool thread(int idx, SipChatThread &out); // newest first
int load(const char *peerUri, SipChatMsg *out, int max); // last `max`, oldest first
void append(const SipChatMsg &m);
void setState(const char *peerUri, uint32_t seq, uint8_t state);
void markRead(const char *peerUri);
void removeThread(const char *peerUri);
uint16_t totalUnread();
uint32_t nextSeq();
} // namespace SipChatStore

// ------------------------------------------------------------------ mail
enum class MailFolder : uint8_t { Inbox = 0, Sent, Drafts, Trash, Count };
enum class MailState : uint8_t { Draft = 0, Sending, Sent, Failed, Received };

struct MailHeader {
  uint32_t id;
  MailFolder folder;
  MailState state;
  bool read;
  time_t ts;
  uint8_t peerMac[6];  // sender (inbox) or recipient (sent/drafts)
  char from[40];
  char to[40];
  char subject[64];
  char snippet[56];
};

namespace MailStore {
constexpr int kMax = 160;
constexpr size_t kBodyMax = 6000;
void begin();
int count(MailFolder f);
bool header(MailFolder f, int idx, MailHeader &out); // newest first
bool find(uint32_t id, MailHeader &out);
char *loadBody(uint32_t id);                         // PSRAM, caller frees with free()
uint32_t save(MailHeader &h, const char *body);      // new when h.id == 0; returns id
bool move(uint32_t id, MailFolder to);
bool remove(uint32_t id);                            // permanent
void markRead(uint32_t id, bool read);
void setState(uint32_t id, MailState st);
uint16_t unreadInbox();
int search(const char *query, uint32_t *ids, int max);
// wire format used by ChatService (JSON: from, subject, body, ts)
char *encodeWire(const MailHeader &h, const char *body, size_t *len); // PSRAM
bool storeIncoming(const uint8_t mac[6], const char *json, size_t len, uint32_t &idOut);
} // namespace MailStore

// ------------------------------------------------------------------ contacts
struct Contact {
  uint32_t id;
  char name[40];
  char phone[24];
  char email[48];
  char note[64];
  uint8_t mac[6];   // linked Pocketlume peer (all zero = none)
  char sip[64];     // SIP address for internet calls ("alice" or "alice@sip.example.org"; "" = none)
  bool fav;
  uint8_t color;    // avatar palette index
};

namespace ContactsStore {
constexpr int kMax = 200;
void begin();
int count();
bool get(int idx, Contact &out);       // sorted by name
bool byId(uint32_t id, Contact &out);
uint32_t add(Contact &c);
bool update(const Contact &c);
bool remove(uint32_t id);
bool findByPhone(const char *phone, Contact &out);
bool findByMac(const uint8_t mac[6], Contact &out);
bool findBySip(const char *uri, Contact &out); // same user@host as the contact's SIP address
void displayNameForNumber(const char *number, char *out, size_t cap);
} // namespace ContactsStore
