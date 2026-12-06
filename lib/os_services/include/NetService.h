// NetService — Core 0 task owning Wi-Fi (STA): saved-network auto-reconnect
// (strongest first, 2 s -> 60 s backoff), async scans, SNTP start, HTTPS GET
// (esp_http_client + CA bundle, 5 redirects, 10 s timeout, PSRAM buffers),
// ping. Results return to the UI as UiEvents.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "ServiceTypes.h"

namespace NetService {
void begin();                        // WiFi STA up (radio also used by ESP-NOW)
void task(void *);                   // FreeRTOS entry

// UI-side API (thread-safe, non-blocking)
uint32_t get(const char *url, ParseKind kind, uint32_t maxBytes = 64 * 1024);
uint32_t getAuth(const char *url, const char *authName, const char *authVal, ParseKind kind,
                 uint32_t maxBytes = 64 * 1024, uint32_t timeoutMs = 15000);
uint32_t postJson(const char *url, const char *authName, const char *authVal, const char *jsonBody,
                  uint32_t maxBytes = 64 * 1024, uint32_t timeoutMs = 30000);
void cancel(uint32_t requestId);     // abort a queued or running GET/POST (result: kErrCancelled)
void scan();
void connect(const char *ssid, const char *pass);
void disconnect();
void setEnabled(bool on);
uint32_t ping(const char *host);
void syncTime();
bool tlsVerified();                  // true: CA bundle validation in use

// offline cache helpers (/littlefs/cache/<name>.json, prefixed with a timestamp line)
bool cacheWrite(const char *name, const char *body, size_t len);
char *cacheRead(const char *name, time_t *savedAt); // PSRAM, caller frees
bool cacheRemove(const char *name);                 // e.g. after the weather location changes

// Payload layout for ParseKind::HtmlText: "<text>\0<links>\0" where links are
// "n url\n" lines; UiEvent.len = strlen(text). i1 bit 8 = body truncated.
constexpr int32_t kTruncatedFlag = 0x100;
// negative i0 error codes
constexpr int32_t kErrConnect = -1;
constexpr int32_t kErrTls = -2;
constexpr int32_t kErrTimeout = -3;
constexpr int32_t kErrNoMem = -4;
constexpr int32_t kErrNoWifi = -5;
constexpr int32_t kErrBadUrl = -6;
constexpr int32_t kErrCancelled = -7;
const char *errorText(int32_t code);
} // namespace NetService

// Saved networks (NVS namespace `wifi`: n, ssid0..4, pass0..4, last)
namespace WifiStore {
constexpr int kMax = 5;
int count();
bool get(int idx, char *ssid, size_t ssidCap, char *pass, size_t passCap);
void add(const char *ssid, const char *pass); // moves to the front
void forget(int idx);
void moveUp(int idx);
} // namespace WifiStore
