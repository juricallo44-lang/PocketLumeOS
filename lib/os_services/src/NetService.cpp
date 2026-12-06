#include "NetService.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_wifi.h>
#include <lwip/inet.h>
#include <lwip/netdb.h>
#include <ping/ping_sock.h>
#include <string.h>
#include <atomic>

#include "EventBus.h"
#include "Log.h"
#include "Settings.h"
#include "Storage.h"
#include "SystemState.h"
#include "TimeService.h"
#include "os_logic/html.h"

// ------------------------------------------------------------------ saved networks
namespace WifiStore {
int count() {
  int n = Settings::getInt("wifi", "n", 0);
  return n < 0 ? 0 : (n > kMax ? kMax : n);
}

bool get(int idx, char *ssid, size_t sc, char *pass, size_t pc) {
  if (idx < 0 || idx >= count()) return false;
  char k[8];
  snprintf(k, sizeof(k), "ssid%d", idx);
  Settings::getStr("wifi", k, ssid, sc, "");
  snprintf(k, sizeof(k), "pass%d", idx);
  Settings::getStr("wifi", k, pass, pc, "");
  return ssid[0] != 0;
}

namespace {
struct Net {
  char ssid[33];
  char pass[65];
};
int load(Net *out) {
  int n = count();
  for (int i = 0; i < n; ++i) get(i, out[i].ssid, sizeof(out[i].ssid), out[i].pass, sizeof(out[i].pass));
  return n;
}
void store(const Net *nets, int n) {
  char k[8];
  for (int i = 0; i < n; ++i) {
    snprintf(k, sizeof(k), "ssid%d", i);
    Settings::setStr("wifi", k, nets[i].ssid);
    snprintf(k, sizeof(k), "pass%d", i);
    Settings::setStr("wifi", k, nets[i].pass);
  }
  for (int i = n; i < kMax; ++i) {
    snprintf(k, sizeof(k), "ssid%d", i);
    Settings::remove("wifi", k);
    snprintf(k, sizeof(k), "pass%d", i);
    Settings::remove("wifi", k);
  }
  Settings::setInt("wifi", "n", n);
}
} // namespace

void add(const char *ssid, const char *pass) {
  Net nets[kMax + 1];
  int n = load(nets);
  Net fresh;
  strlcpy(fresh.ssid, ssid, sizeof(fresh.ssid));
  strlcpy(fresh.pass, pass, sizeof(fresh.pass));
  Net out[kMax];
  int m = 0;
  out[m++] = fresh;
  for (int i = 0; i < n && m < kMax; ++i)
    if (strcmp(nets[i].ssid, ssid) != 0) out[m++] = nets[i];
  store(out, m);
  Settings::setStr("wifi", "last", ssid);
}

void forget(int idx) {
  Net nets[kMax];
  int n = load(nets);
  if (idx < 0 || idx >= n) return;
  for (int i = idx; i < n - 1; ++i) nets[i] = nets[i + 1];
  store(nets, n - 1);
}

void moveUp(int idx) {
  Net nets[kMax];
  int n = load(nets);
  if (idx <= 0 || idx >= n) return;
  Net t = nets[idx - 1];
  nets[idx - 1] = nets[idx];
  nets[idx] = t;
  store(nets, n);
}
} // namespace WifiStore

// ------------------------------------------------------------------ net task
namespace {
std::atomic<uint32_t> s_cancelId{0}; // NetService::cancel target
enum class WState { Disabled, Idle, Scanning, Connecting, Connected, Backoff };
WState s_state = WState::Idle;
bool s_enabled = true;
bool s_userScan = false;
uint32_t s_stateMs = 0;
uint32_t s_backoffMs = 2000;
uint32_t s_rssiMs = 0;
struct Candidate {
  char ssid[33];
  char pass[65];
  int8_t rssi;
};
Candidate s_cands[WifiStore::kMax];
int s_candCount = 0;
int s_candIdx = 0;
bool s_sntpStarted = false;
volatile bool s_tlsVerified = true;

void setChannelForEspNow() {
  // ESP-NOW peers must share the channel: channel 1 while not associated
  esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE);
  SystemState::update([](SystemStateData &d) { d.channel = 1; });
}

void publishDisconnected(bool connecting) {
  SystemState::update([connecting](SystemStateData &d) {
    d.wifiConnected = false;
    d.wifiConnecting = connecting;
    d.rssi = -127;
    d.ip[0] = 0;
  });
}

void publishConnected() {
  String ip = WiFi.localIP().toString();
  String gw = WiFi.gatewayIP().toString();
  String dns = WiFi.dnsIP().toString();
  String ssid = WiFi.SSID();
  int8_t rssi = (int8_t)WiFi.RSSI();
  uint8_t ch = (uint8_t)WiFi.channel();
  SystemState::update([&](SystemStateData &d) {
    d.wifiConnected = true;
    d.wifiConnecting = false;
    d.rssi = rssi;
    d.channel = ch;
    strlcpy(d.ssid, ssid.c_str(), sizeof(d.ssid));
    strlcpy(d.ip, ip.c_str(), sizeof(d.ip));
    strlcpy(d.gateway, gw.c_str(), sizeof(d.gateway));
    strlcpy(d.dns, dns.c_str(), sizeof(d.dns));
  });
  EventBus::postUi(EventType::NetStatus);
}

void postScanResults(int n) {
  if (n < 0) n = 0;
  if (n > 32) n = 32;
  UiEvent ev;
  ev.type = EventType::WifiScanDone;
  ev.i0 = n;
  if (n) {
    auto *arr = static_cast<WifiScanEntry *>(EventBus::alloc(sizeof(WifiScanEntry) * (size_t)n));
    if (!arr) return;
    for (int i = 0; i < n; ++i) {
      strlcpy(arr[i].ssid, WiFi.SSID(i).c_str(), sizeof(arr[i].ssid));
      arr[i].rssi = (int8_t)WiFi.RSSI(i);
      arr[i].secured = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
      arr[i].channel = (uint8_t)WiFi.channel(i);
    }
    ev.payload = arr;
    ev.len = sizeof(WifiScanEntry) * (size_t)n;
  }
  EventBus::postUi(ev, 20);
}

void buildCandidates(int found) {
  s_candCount = 0;
  int saved = WifiStore::count();
  for (int i = 0; i < saved; ++i) {
    Candidate c;
    if (!WifiStore::get(i, c.ssid, sizeof(c.ssid), c.pass, sizeof(c.pass))) continue;
    c.rssi = -127;
    for (int j = 0; j < found; ++j)
      if (WiFi.SSID(j) == c.ssid && WiFi.RSSI(j) > c.rssi) c.rssi = (int8_t)WiFi.RSSI(j);
    if (c.rssi > -127) s_cands[s_candCount++] = c;
  }
  // strongest first
  for (int i = 0; i < s_candCount; ++i)
    for (int j = i + 1; j < s_candCount; ++j)
      if (s_cands[j].rssi > s_cands[i].rssi) {
        Candidate t = s_cands[i];
        s_cands[i] = s_cands[j];
        s_cands[j] = t;
      }
  s_candIdx = 0;
}

void enter(WState st) {
  s_state = st;
  s_stateMs = millis();
}

void startConnect(const Candidate &c) {
  WiFi.begin(c.ssid, c.pass[0] ? c.pass : nullptr);
  publishDisconnected(true);
  enter(WState::Connecting);
}

void wifiStep() {
  uint32_t now = millis();
  switch (s_state) {
  case WState::Disabled: break;
  case WState::Idle:
    if (!s_enabled) {
      enter(WState::Disabled);
      break;
    }
    if (WifiStore::count() == 0 && !s_userScan) break;
    WiFi.scanDelete();
    if (WiFi.scanNetworks(true) == WIFI_SCAN_FAILED) {
      enter(WState::Backoff);
      break;
    }
    enter(WState::Scanning);
    break;
  case WState::Scanning: {
    int n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) {
      if (now - s_stateMs > 15000) enter(WState::Backoff);
      break;
    }
    if (s_userScan) {
      s_userScan = false;
      postScanResults(n);
    }
    if (WiFi.status() == WL_CONNECTED) {
      enter(WState::Connected);
      break;
    }
    buildCandidates(n < 0 ? 0 : n);
    if (!s_enabled || s_candCount == 0) {
      setChannelForEspNow();
      enter(WifiStore::count() ? WState::Backoff : WState::Idle);
      if (WifiStore::count() == 0) enter(WState::Disabled);
      break;
    }
    startConnect(s_cands[0]);
    break;
  }
  case WState::Connecting:
    if (WiFi.status() == WL_CONNECTED) {
      s_backoffMs = 2000;
      enter(WState::Connected);
      publishConnected();
      if (!s_sntpStarted) {
        TimeService::startSntp();
        s_sntpStarted = true;
      }
      break;
    }
    if (now - s_stateMs > 12000) {
      WiFi.disconnect(false, false);
      if (++s_candIdx < s_candCount) {
        startConnect(s_cands[s_candIdx]);
      } else {
        publishDisconnected(false);
        setChannelForEspNow();
        enter(WState::Backoff);
      }
    }
    break;
  case WState::Connected:
    if (WiFi.status() != WL_CONNECTED) {
      publishDisconnected(false);
      EventBus::postUi(EventType::NetStatus);
      setChannelForEspNow();
      s_backoffMs = 2000;
      enter(WState::Backoff);
      break;
    }
    if (now - s_rssiMs > 2000) {
      s_rssiMs = now;
      int8_t r = (int8_t)WiFi.RSSI();
      SystemState::update([r](SystemStateData &d) { d.rssi = r; });
    }
    if (s_userScan && WiFi.scanComplete() != WIFI_SCAN_RUNNING) {
      int n = WiFi.scanComplete();
      if (n >= 0) {
        s_userScan = false;
        postScanResults(n);
      } else if (n == WIFI_SCAN_FAILED) {
        WiFi.scanNetworks(true);
      }
    }
    break;
  case WState::Backoff:
    if (!s_enabled) {
      enter(WState::Disabled);
      break;
    }
    if (s_userScan || now - s_stateMs >= s_backoffMs) {
      if (!s_userScan) s_backoffMs = s_backoffMs * 2 > 60000 ? 60000 : s_backoffMs * 2;
      enter(WState::Idle);
    }
    break;
  }
}

// ---------------------------------------------------------------- HTTP
struct LinkCollector {
  char *buf;
  size_t cap;
  size_t n;
};

bool addLink(void *ctx, int index, const char *href) {
  auto *lc = static_cast<LinkCollector *>(ctx);
  int w = snprintf(lc->buf + lc->n, lc->cap - lc->n, "%d %s\n", index, href);
  if (w < 0 || (size_t)w >= lc->cap - lc->n) return false;
  lc->n += (size_t)w;
  return true;
}

void postNet(uint32_t req, int32_t status, int32_t kind, char *payload, size_t len) {
  UiEvent ev;
  ev.type = EventType::NetResult;
  ev.requestId = req;
  ev.i0 = status;
  ev.i1 = kind;
  ev.payload = payload;
  ev.len = len;
  EventBus::postUi(ev, 50);
}

void doGet(const NetRequest &r) {
  if (s_cancelId.load() == r.requestId) {
    postNet(r.requestId, NetService::kErrCancelled, (int32_t)r.kind, nullptr, 0);
    return;
  }
  if (!r.url || strncmp(r.url, "http", 4) != 0) {
    postNet(r.requestId, NetService::kErrBadUrl, (int32_t)r.kind, nullptr, 0);
    return;
  }
  if (WiFi.status() != WL_CONNECTED) {
    postNet(r.requestId, NetService::kErrNoWifi, (int32_t)r.kind, nullptr, 0);
    return;
  }
  SystemState::update([](SystemStateData &d) { d.netBusy = true; });
  size_t cap = r.maxBytes ? r.maxBytes : 64 * 1024;
  char *body = static_cast<char *>(heap_caps_malloc(cap + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!body) {
    SystemState::update([](SystemStateData &d) { d.netBusy = false; });
    postNet(r.requestId, NetService::kErrNoMem, (int32_t)r.kind, nullptr, 0);
    return;
  }
  esp_http_client_config_t cfg = {};
  cfg.url = r.url;
  cfg.timeout_ms = r.arg > 0 ? r.arg : 10000;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.max_redirection_count = 5;
  cfg.buffer_size = 1024;
  cfg.buffer_size_tx = 1024;
  // "Mobile" gets the phone layout from sites that check for it, without
  // claiming to be a full browser (which tends to bring script-only pages)
  cfg.user_agent = "Mozilla/5.0 (Linux; ESP32-S3) PocketlumeOS/1.0 Mobile";
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  int32_t status = NetService::kErrConnect;
  size_t got = 0;
  bool truncated = false;
  if (c) {
    esp_http_client_set_header(c, "Accept-Encoding", "identity");
    // no WebP/AVIF: image CDNs choose the format from Accept, and only JPEG/PNG can be shown
    esp_http_client_set_header(c, "Accept",
                               "text/html,application/xhtml+xml,application/json;q=0.9,image/png,image/jpeg;q=0.8,*/*;q=0.5");
    if (r.authName && r.authName[0] && r.authVal && r.authVal[0])
      esp_http_client_set_header(c, r.authName, r.authVal);
    for (int redirects = 0; redirects <= 5; ++redirects) {
      esp_err_t err = esp_http_client_open(c, 0);
      if (err != ESP_OK) {
        size_t intFree = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
        size_t intBlk = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
        Log::printf("net: GET open failed err=0x%x int=%u blk=%u\n", (unsigned)err, (unsigned)intFree, (unsigned)intBlk);
        status = (intBlk < 24 * 1024)                                          ? NetService::kErrNoMem
                 : (err == ESP_ERR_HTTP_CONNECT)                               ? NetService::kErrConnect
                 : (err == ESP_ERR_TIMEOUT || err == ESP_ERR_HTTP_EAGAIN)      ? NetService::kErrTimeout
                                                                               : NetService::kErrTls;
        break;
      }
      int64_t clen = esp_http_client_fetch_headers(c);
      if (clen < 0) {
        status = NetService::kErrTimeout;
        esp_http_client_close(c);
        break;
      }
      int code = esp_http_client_get_status_code(c);
      if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
        if (esp_http_client_set_redirection(c) != ESP_OK) {
          status = code;
          esp_http_client_close(c);
          break;
        }
        esp_http_client_close(c);
        status = code;
        continue;
      }
      status = code;
      got = 0;
      for (;;) {
        if (s_cancelId.load() == r.requestId) {
          status = NetService::kErrCancelled;
          break;
        }
        if (got >= cap) {
          char scratch[64];
          if (esp_http_client_read(c, scratch, sizeof(scratch)) > 0) truncated = true;
          break;
        }
        int rd = esp_http_client_read(c, body + got, (int)(cap - got));
        if (rd < 0) {
          status = NetService::kErrTimeout;
          break;
        }
        if (rd == 0) {
          if (esp_http_client_is_complete_data_received(c)) break;
          if (esp_http_client_get_errno(c) == 11 /*EAGAIN*/) {
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
          }
          break;
        }
        got += (size_t)rd;
      }
      esp_http_client_close(c);
      break;
    }
    esp_http_client_cleanup(c);
  }
  body[got] = 0;
  SystemState::update([](SystemStateData &d) { d.netBusy = false; });
  int32_t kindFlags = (int32_t)r.kind | (truncated ? NetService::kTruncatedFlag : 0);
  if (status < 0) {
    heap_caps_free(body);
    postNet(r.requestId, status, kindFlags, nullptr, 0);
    return;
  }
  if (r.kind == ParseKind::HtmlText) {
    size_t outCap = got + 1024;
    char *out = static_cast<char *>(heap_caps_malloc(outCap + 8 * 1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!out) {
      heap_caps_free(body);
      postNet(r.requestId, NetService::kErrNoMem, kindFlags, nullptr, 0);
      return;
    }
    // links table goes into a temporary buffer, appended after the text
    LinkCollector lc{static_cast<char *>(heap_caps_malloc(8 * 1024, MALLOC_CAP_SPIRAM)), 8 * 1024, 0};
    oslogic::HtmlLinkSink sink{addLink, &lc};
    size_t tl = oslogic::htmlToText(body, got, out, outCap, lc.buf ? &sink : nullptr);
    heap_caps_free(body);
    out[tl] = 0;
    size_t total = tl + 1;
    if (lc.buf) {
      memcpy(out + total, lc.buf, lc.n);
      total += lc.n;
      heap_caps_free(lc.buf);
    }
    out[total] = 0;
    postNet(r.requestId, status, kindFlags, out, tl);
    return;
  }
  postNet(r.requestId, status, kindFlags, body, got);
}

void doPost(const NetRequest &r) {
  if (s_cancelId.load() == r.requestId) {
    postNet(r.requestId, NetService::kErrCancelled, (int32_t)r.kind, nullptr, 0);
    return;
  }
  if (!r.url || strncmp(r.url, "http", 4) != 0 || !r.body) {
    postNet(r.requestId, NetService::kErrBadUrl, (int32_t)r.kind, nullptr, 0);
    return;
  }
  if (WiFi.status() != WL_CONNECTED) {
    postNet(r.requestId, NetService::kErrNoWifi, (int32_t)r.kind, nullptr, 0);
    return;
  }
  SystemState::update([](SystemStateData &d) { d.netBusy = true; });
  size_t cap = r.maxBytes ? r.maxBytes : 64 * 1024;
  char *resp = static_cast<char *>(heap_caps_malloc(cap + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!resp) {
    SystemState::update([](SystemStateData &d) { d.netBusy = false; });
    postNet(r.requestId, NetService::kErrNoMem, (int32_t)r.kind, nullptr, 0);
    return;
  }
  esp_http_client_config_t cfg = {};
  cfg.url = r.url;
  cfg.method = HTTP_METHOD_POST;
  cfg.timeout_ms = r.arg > 0 ? r.arg : 30000;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.max_redirection_count = 3;
  cfg.buffer_size = 1024;
  cfg.buffer_size_tx = 1024;
  cfg.user_agent = "PocketlumeOS/1.0";
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  int32_t status = NetService::kErrConnect;
  size_t got = 0;
  bool truncated = false;
  if (c) {
    esp_http_client_set_header(c, "Content-Type", "application/json");
    esp_http_client_set_header(c, "Accept", "application/json");
    esp_http_client_set_header(c, "Accept-Encoding", "identity");
    if (r.authName && r.authName[0] && r.authVal && r.authVal[0])
      esp_http_client_set_header(c, r.authName, r.authVal);
    size_t bodyLen = strlen(r.body);
    esp_err_t err = esp_http_client_open(c, (int)bodyLen);
    if (err != ESP_OK) {
      size_t intFree = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
      size_t intBlk = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
      Log::printf("net: POST open failed err=0x%x int=%u blk=%u\n", (unsigned)err, (unsigned)intFree, (unsigned)intBlk);
      status = (intBlk < 24 * 1024)                                          ? NetService::kErrNoMem
               : (err == ESP_ERR_HTTP_CONNECT)                               ? NetService::kErrConnect
               : (err == ESP_ERR_TIMEOUT || err == ESP_ERR_HTTP_EAGAIN)      ? NetService::kErrTimeout
                                                                             : NetService::kErrTls;
    } else {
      size_t sent = 0;
      bool writeOk = true;
      while (sent < bodyLen) {
        if (s_cancelId.load() == r.requestId) {
          status = NetService::kErrCancelled;
          writeOk = false;
          break;
        }
        int w = esp_http_client_write(c, r.body + sent, (int)(bodyLen - sent));
        if (w <= 0) {
          status = NetService::kErrTimeout;
          writeOk = false;
          break;
        }
        sent += (size_t)w;
      }
      if (writeOk) {
        int64_t clen = esp_http_client_fetch_headers(c);
        if (clen < 0) {
          status = NetService::kErrTimeout;
        } else {
          status = esp_http_client_get_status_code(c);
          for (;;) {
            if (s_cancelId.load() == r.requestId) {
              status = NetService::kErrCancelled;
              break;
            }
            if (got >= cap) {
              char scratch[64];
              if (esp_http_client_read(c, scratch, sizeof(scratch)) > 0) truncated = true;
              break;
            }
            int rd = esp_http_client_read(c, resp + got, (int)(cap - got));
            if (rd < 0) {
              status = NetService::kErrTimeout;
              break;
            }
            if (rd == 0) {
              if (esp_http_client_is_complete_data_received(c)) break;
              if (esp_http_client_get_errno(c) == 11 /*EAGAIN*/) {
                vTaskDelay(pdMS_TO_TICKS(5));
                continue;
              }
              break;
            }
            got += (size_t)rd;
          }
        }
      }
      esp_http_client_close(c);
    }
    esp_http_client_cleanup(c);
  }
  resp[got] = 0;
  SystemState::update([](SystemStateData &d) { d.netBusy = false; });
  int32_t kindFlags = (int32_t)r.kind | (truncated ? NetService::kTruncatedFlag : 0);
  if (status < 0) {
    heap_caps_free(resp);
    postNet(r.requestId, status, kindFlags, nullptr, 0);
    return;
  }
  postNet(r.requestId, status, kindFlags, resp, got);
}

// ---------------------------------------------------------------- ping
struct PingCtx {
  SemaphoreHandle_t done;
  PingResult *res;
  uint32_t sumMs;
};

void pingSuccess(esp_ping_handle_t h, void *arg) {
  auto *ctx = static_cast<PingCtx *>(arg);
  uint32_t t = 0;
  esp_ping_get_profile(h, ESP_PING_PROF_TIMEGAP, &t, sizeof(t));
  ctx->res->received++;
  ctx->sumMs += t;
  if (ctx->res->received == 1 || t < ctx->res->minMs) ctx->res->minMs = t;
  if (t > ctx->res->maxMs) ctx->res->maxMs = t;
}
void pingTimeout(esp_ping_handle_t, void *) {}
void pingEnd(esp_ping_handle_t h, void *arg) {
  auto *ctx = static_cast<PingCtx *>(arg);
  uint32_t sent = 0;
  esp_ping_get_profile(h, ESP_PING_PROF_REQUEST, &sent, sizeof(sent));
  ctx->res->sent = sent;
  xSemaphoreGive(ctx->done);
}

void doPing(const NetRequest &r) {
  auto *res = static_cast<PingResult *>(EventBus::alloc(sizeof(PingResult)));
  if (!res) return;
  strlcpy(res->host, r.url ? r.url : "", sizeof(res->host));
  UiEvent ev;
  ev.type = EventType::PingDone;
  ev.requestId = r.requestId;
  ev.payload = res;
  ev.len = sizeof(PingResult);
  struct addrinfo hints = {};
  hints.ai_family = AF_INET;
  struct addrinfo *ai = nullptr;
  if (WiFi.status() != WL_CONNECTED || getaddrinfo(res->host, nullptr, &hints, &ai) != 0 || !ai) {
    res->resolved = false;
    EventBus::postUi(ev, 20);
    return;
  }
  res->resolved = true;
  esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
  struct sockaddr_in *sa = reinterpret_cast<struct sockaddr_in *>(ai->ai_addr);
  inet_addr_to_ip4addr(ip_2_ip4(&cfg.target_addr), &sa->sin_addr);
  cfg.target_addr.type = IPADDR_TYPE_V4;
  freeaddrinfo(ai);
  cfg.count = 4;
  cfg.interval_ms = 500;
  cfg.timeout_ms = 1500;
  PingCtx ctx{xSemaphoreCreateBinary(), res, 0};
  esp_ping_callbacks_t cbs = {};
  cbs.cb_args = &ctx;
  cbs.on_ping_success = pingSuccess;
  cbs.on_ping_timeout = pingTimeout;
  cbs.on_ping_end = pingEnd;
  esp_ping_handle_t h = nullptr;
  if (esp_ping_new_session(&cfg, &cbs, &h) == ESP_OK) {
    esp_ping_start(h);
    xSemaphoreTake(ctx.done, pdMS_TO_TICKS(10000));
    esp_ping_stop(h);
    esp_ping_delete_session(h);
  }
  vSemaphoreDelete(ctx.done);
  if (res->received) res->avgMs = ctx.sumMs / res->received;
  EventBus::postUi(ev, 20);
}

void freeRequest(NetRequest &r) {
  if (r.url) heap_caps_free(r.url);
  if (r.body) heap_caps_free(r.body);
  if (r.authName) heap_caps_free(r.authName);
  if (r.authVal) heap_caps_free(r.authVal);
  r.url = r.body = r.authName = r.authVal = nullptr;
}

void handle(NetRequest &r) {
  switch (r.op) {
  case NetOp::Get: doGet(r); break;
  case NetOp::Post: doPost(r); break;
  case NetOp::Scan:
    s_userScan = true;
    if (s_state == WState::Connected) {
      if (WiFi.scanComplete() != WIFI_SCAN_RUNNING) {
        WiFi.scanDelete();
        WiFi.scanNetworks(true);
      }
    } else if (s_state == WState::Disabled || s_state == WState::Backoff) {
      enter(WState::Idle);
    }
    break;
  case NetOp::Connect: {
    s_enabled = true;
    WiFi.disconnect(false, false);
    Candidate c;
    strlcpy(c.ssid, r.ssid, sizeof(c.ssid));
    strlcpy(c.pass, r.pass, sizeof(c.pass));
    c.rssi = 0;
    s_cands[0] = c;
    s_candCount = 1;
    s_candIdx = 0;
    startConnect(c);
    break;
  }
  case NetOp::Disconnect:
    WiFi.disconnect(false, false);
    publishDisconnected(false);
    setChannelForEspNow();
    EventBus::postUi(EventType::NetStatus);
    enter(WState::Backoff);
    break;
  case NetOp::SetEnabled:
    s_enabled = r.arg != 0;
    SystemState::update([](SystemStateData &d) { d.wifiEnabled = s_enabled; });
    if (!s_enabled) {
      WiFi.disconnect(false, false);
      publishDisconnected(false);
      setChannelForEspNow();
      enter(WState::Disabled);
    } else {
      s_backoffMs = 2000;
      enter(WState::Idle);
    }
    EventBus::postUi(EventType::NetStatus);
    break;
  case NetOp::Ping: doPing(r); break;
  case NetOp::SyncTime: TimeService::syncNow(); break;
  case NetOp::Cancel: s_cancelId.store((uint32_t)r.arg); break;
  }
  freeRequest(r);
}

bool enqueue(NetRequest &r) {
  if (xQueueSend(EventBus::netQueue(), &r, pdMS_TO_TICKS(20)) == pdTRUE) return true;
  freeRequest(r);
  return false;
}
} // namespace

namespace NetService {

void begin() {
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false);
  WiFi.setSleep(false);
  s_enabled = Settings::get().wifiOn;
  SystemState::update([](SystemStateData &d) { d.wifiEnabled = s_enabled; });
  setChannelForEspNow();
  enter(s_enabled ? WState::Idle : WState::Disabled);
}

void task(void *) {
  for (;;) {
    NetRequest r;
    if (xQueueReceive(EventBus::netQueue(), &r, pdMS_TO_TICKS(200)) == pdTRUE) handle(r);
    wifiStep();
  }
}

void cancel(uint32_t requestId) {
  // set directly: the net task may be blocked inside this very request
  if (requestId) s_cancelId.store(requestId);
}

uint32_t get(const char *url, ParseKind kind, uint32_t maxBytes) {
  NetRequest r = {};
  r.op = NetOp::Get;
  r.kind = kind;
  r.maxBytes = maxBytes;
  r.requestId = EventBus::newRequestId();
  r.url = EventBus::dupString(url);
  return enqueue(r) ? r.requestId : 0;
}

uint32_t getAuth(const char *url, const char *authName, const char *authVal, ParseKind kind, uint32_t maxBytes,
                 uint32_t timeoutMs) {
  NetRequest r = {};
  r.op = NetOp::Get;
  r.kind = kind;
  r.maxBytes = maxBytes;
  r.arg = (int32_t)timeoutMs;
  r.requestId = EventBus::newRequestId();
  r.url = EventBus::dupString(url);
  if (authName && authName[0]) r.authName = EventBus::dupString(authName);
  if (authVal && authVal[0]) r.authVal = EventBus::dupString(authVal);
  if (!r.url) {
    freeRequest(r);
    return 0;
  }
  return enqueue(r) ? r.requestId : 0;
}

uint32_t postJson(const char *url, const char *authName, const char *authVal, const char *jsonBody, uint32_t maxBytes,
                  uint32_t timeoutMs) {
  NetRequest r = {};
  r.op = NetOp::Post;
  r.kind = ParseKind::Json;
  r.maxBytes = maxBytes;
  r.arg = (int32_t)timeoutMs;
  r.requestId = EventBus::newRequestId();
  r.url = EventBus::dupString(url);
  r.body = EventBus::dupString(jsonBody);
  if (authName && authName[0]) r.authName = EventBus::dupString(authName);
  if (authVal && authVal[0]) r.authVal = EventBus::dupString(authVal);
  if (!r.url || !r.body) {
    freeRequest(r);
    return 0;
  }
  return enqueue(r) ? r.requestId : 0;
}

void scan() {
  NetRequest r = {};
  r.op = NetOp::Scan;
  enqueue(r);
}

void connect(const char *ssid, const char *pass) {
  WifiStore::add(ssid, pass ? pass : "");
  NetRequest r = {};
  r.op = NetOp::Connect;
  strlcpy(r.ssid, ssid, sizeof(r.ssid));
  strlcpy(r.pass, pass ? pass : "", sizeof(r.pass));
  enqueue(r);
}

void disconnect() {
  NetRequest r = {};
  r.op = NetOp::Disconnect;
  enqueue(r);
}

void setEnabled(bool on) {
  Settings::update([on](SysSettings &s) { s.wifiOn = on; });
  NetRequest r = {};
  r.op = NetOp::SetEnabled;
  r.arg = on ? 1 : 0;
  enqueue(r);
}

uint32_t ping(const char *host) {
  NetRequest r = {};
  r.op = NetOp::Ping;
  r.requestId = EventBus::newRequestId();
  r.url = EventBus::dupString(host);
  return enqueue(r) ? r.requestId : 0;
}

void syncTime() {
  NetRequest r = {};
  r.op = NetOp::SyncTime;
  enqueue(r);
}

bool tlsVerified() { return s_tlsVerified; }

bool cacheWrite(const char *name, const char *body, size_t len) {
  char path[96];
  snprintf(path, sizeof(path), FS_ROOT "/cache/%s.json", name);
  char head[24];
  int hl = snprintf(head, sizeof(head), "%lld\n", (long long)time(nullptr));
  char *buf = static_cast<char *>(heap_caps_malloc(len + (size_t)hl, MALLOC_CAP_SPIRAM));
  if (!buf) return false;
  memcpy(buf, head, (size_t)hl);
  memcpy(buf + hl, body, len);
  bool ok = Storage::writeAtomic(path, buf, len + (size_t)hl);
  heap_caps_free(buf);
  return ok;
}

char *cacheRead(const char *name, time_t *savedAt) {
  char path[96];
  snprintf(path, sizeof(path), FS_ROOT "/cache/%s.json", name);
  size_t len = 0;
  char *buf = Storage::readAll(path, &len, 256 * 1024);
  if (!buf) return nullptr;
  char *nl = strchr(buf, '\n');
  if (!nl) {
    heap_caps_free(buf);
    return nullptr;
  }
  if (savedAt) *savedAt = (time_t)atoll(buf);
  size_t rest = len - (size_t)(nl + 1 - buf);
  memmove(buf, nl + 1, rest);
  buf[rest] = 0;
  return buf;
}

bool cacheRemove(const char *name) {
  char path[96];
  snprintf(path, sizeof(path), FS_ROOT "/cache/%s.json", name);
  return !Storage::exists(path) || Storage::remove(path);
}

const char *errorText(int32_t code) {
  switch (code) {
  case kErrConnect: return "Could not connect (DNS or network)";
  case kErrTls: return "Secure connection failed (TLS)";
  case kErrTimeout: return "Request timed out";
  case kErrNoMem: return "Out of memory";
  case kErrNoWifi: return "No Wi-Fi connection";
  case kErrCancelled: return "Cancelled";
  case kErrBadUrl: return "Invalid address";
  default: return "Network error";
  }
}

} // namespace NetService
