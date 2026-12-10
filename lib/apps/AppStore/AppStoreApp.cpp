#include "AppStoreApp.h"

#include <ArduinoJson.h>
#include <Update.h>
#include <atomic>
#include <ctype.h>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "AppKit.h"
#include "AudioService.h"
#include "BinApps.h"
#include "Launcher.h"
#include "Log.h"
#include "NetService.h"
#include "Storage.h"
#include "SystemState.h"
#include "Theme.h"
#include "Toast.h"
#include "pl_version.h"

namespace {
constexpr const char *kCatalogUrl =
    "https://raw.githubusercontent.com/juricallo44-lang/PocketLumeOS/main/web/store/catalog.json";
constexpr const char *kOtaUrl =
    "https://raw.githubusercontent.com/juricallo44-lang/PocketLumeOS/main/web/store/ota.json";
constexpr const char *kAppsDir = FS_ROOT "/apps";
constexpr const char *kAppsDataDir = FS_ROOT "/apps/data";

constexpr int kMaxCatalog = 32;
constexpr int kMaxInstalled = 32;
constexpr int kMaxBins = 32;
constexpr int kMaxCards = 48;
constexpr int kMaxPads = 16;
constexpr int kMaxItems = 24;
constexpr size_t kMaxOtaSlotBytes = 0x430000; // 4.18 MB app0/app1 in partitions_16mb_factory.csv

enum Tab : int { TabBrowse = 0, TabInstalled, TabSdBin, TabUpdates };

struct StoreEntry {
  char id[40];
  char name[48];
  char version[20];
  char type[20];
  char author[32];
  char desc[160];
  char url[224];
};

struct BinEntry {
  char path[256];
  char name[96];
  char folder[48];
  uint32_t size;
};

// ------------------------------------------------------------------ helpers
void parseSemver(const char *s, int &maj, int &min, int &pat) {
  maj = min = pat = 0;
  if (!s) return;
  if (*s == 'v' || *s == 'V') ++s;
  sscanf(s, "%d.%d.%d", &maj, &min, &pat);
}

int cmpSemver(const char *a, const char *b) {
  int a1, a2, a3, b1, b2, b3;
  parseSemver(a, a1, a2, a3);
  parseSemver(b, b1, b2, b3);
  if (a1 != b1) return a1 < b1 ? -1 : 1;
  if (a2 != b2) return a2 < b2 ? -1 : 1;
  if (a3 != b3) return a3 < b3 ? -1 : 1;
  return 0;
}

bool safeId(const char *id) {
  if (!id || !id[0] || strlen(id) >= 36) return false;
  for (const char *p = id; *p; ++p) {
    if (!isalnum((unsigned char)*p) && *p != '_' && *p != '-') return false;
  }
  return true;
}

void appFilePath(const char *id, char *out, size_t cap) {
  snprintf(out, cap, "%s/%s.json", kAppsDir, id);
}

void appDataPath(const char *id, char *out, size_t cap) {
  snprintf(out, cap, "%s/%s.json", kAppsDataDir, id);
}

void fmtBytes(uint32_t bytes, char *out, size_t cap) {
  if (bytes >= 1024u * 1024u)
    snprintf(out, cap, "%.2f MB", bytes / (1024.0 * 1024.0));
  else
    snprintf(out, cap, "%lu KB", (unsigned long)((bytes + 1023u) / 1024u));
}

lv_obj_t *makeCard(lv_obj_t *parent, lv_coord_t padRow = 6) {
  lv_obj_t *c = Ui::card(parent);
  lv_obj_set_width(c, lv_pct(100));
  lv_obj_set_height(c, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(c, padRow, 0);
  lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  return c;
}

// ------------------------------------------------------------------ shared OTA / SD flash state
// Lives at file scope so the Core 0 flashing task (internal stack) can never dangle.
enum class OtaState : int { Idle = 0, Running, Done, Error };

struct OtaShared {
  std::atomic<int> state{(int)OtaState::Idle};
  std::atomic<int> pct{0};
  std::atomic<uint32_t> doneKb{0};
  std::atomic<uint32_t> totalKb{0};
  char source[256] = {0}; // URL for HTTP OTA, or VFS path for SD .bin flash
  char label[64] = {0};
  char err[128] = {0};
};

OtaShared s_ota;

struct OtaRedir {
  char loc[384] = {0};
};

esp_err_t otaHttpEvent(esp_http_client_event_t *evt) {
  if (evt->event_id == HTTP_EVENT_ON_HEADER && evt->header_key && evt->header_value) {
    if (strcasecmp(evt->header_key, "Location") == 0 && evt->user_data) {
      auto *r = static_cast<OtaRedir *>(evt->user_data);
      strlcpy(r->loc, evt->header_value, sizeof(r->loc));
    }
  }
  return ESP_OK;
}

void otaFail(const char *msg) {
  strlcpy(s_ota.err, msg, sizeof(s_ota.err));
  s_ota.state.store((int)OtaState::Error);
  Log::printf("ota: error: %s", msg);
}

void otaHttpTask(void *) {
  char curUrl[384];
  strlcpy(curUrl, s_ota.source, sizeof(curUrl));
  OtaRedir *redir = static_cast<OtaRedir *>(heap_caps_calloc(1, sizeof(OtaRedir), MALLOC_CAP_SPIRAM));
  uint8_t *buf = static_cast<uint8_t *>(heap_caps_malloc(2048, MALLOC_CAP_SPIRAM));
  if (!redir || !buf) {
    if (redir) free(redir);
    if (buf) free(buf);
    otaFail("Out of memory");
    vTaskDelete(nullptr);
    return;
  }

  esp_http_client_handle_t client = nullptr;
  int status = 0;
  int64_t contentLen = -1;

  for (int hop = 0; hop < 5; ++hop) {
    redir->loc[0] = 0;
    esp_http_client_config_t cfg = {};
    cfg.url = curUrl;
    cfg.timeout_ms = 25000;
    cfg.buffer_size = 2048;
    cfg.buffer_size_tx = 1024;
    cfg.disable_auto_redirect = true;
    cfg.event_handler = otaHttpEvent;
    cfg.user_data = redir;
    if (strncmp(curUrl, "https://", 8) == 0) cfg.crt_bundle_attach = esp_crt_bundle_attach;

    client = esp_http_client_init(&cfg);
    if (!client) {
      otaFail("HTTP init failed");
      goto cleanup;
    }
    esp_err_t err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
      char m[64];
      snprintf(m, sizeof(m), "Connect failed (0x%x)", (unsigned)err);
      otaFail(m);
      goto cleanup;
    }
    contentLen = esp_http_client_fetch_headers(client);
    status = esp_http_client_get_status_code(client);
    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
      esp_http_client_close(client);
      esp_http_client_cleanup(client);
      client = nullptr;
      if (!redir->loc[0]) {
        otaFail("Redirect missing Location");
        goto cleanup;
      }
      strlcpy(curUrl, redir->loc, sizeof(curUrl));
      continue;
    }
    break;
  }

  if (!client || status != 200) {
    char m[64];
    snprintf(m, sizeof(m), "HTTP %d downloading firmware", status);
    otaFail(m);
    goto cleanup;
  }

  if (contentLen > 0) s_ota.totalKb.store((uint32_t)(contentLen / 1024));
  if (!Update.begin(contentLen > 0 ? (size_t)contentLen : UPDATE_SIZE_UNKNOWN, U_FLASH)) {
    otaFail(Update.errorString());
    goto cleanup;
  }

  {
    uint32_t written = 0;
    while (true) {
      int n = esp_http_client_read(client, reinterpret_cast<char *>(buf), 2048);
      if (n < 0) {
        Update.abort();
        otaFail("Connection dropped mid-download");
        goto cleanup;
      }
      if (n == 0) {
        if (esp_http_client_is_complete_data_received(client)) break;
        vTaskDelay(pdMS_TO_TICKS(10));
        continue;
      }
      size_t w = Update.write(buf, (size_t)n);
      if (w != (size_t)n) {
        Update.abort();
        otaFail(Update.errorString());
        goto cleanup;
      }
      written += (uint32_t)w;
      s_ota.doneKb.store(written / 1024u);
      if (contentLen > 0) {
        int p = (int)((int64_t)written * 100 / contentLen);
        if (p > 100) p = 100;
        s_ota.pct.store(p);
      }
      vTaskDelay(1);
    }
  }

  if (!Update.end(true)) {
    otaFail(Update.errorString());
    goto cleanup;
  }

  s_ota.pct.store(100);
  s_ota.state.store((int)OtaState::Done);
  Log::printf("ota: HTTP update complete, reboot pending");

cleanup:
  if (client) {
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
  }
  free(redir);
  free(buf);
  vTaskDelete(nullptr);
}

void sdFlashTask(void *) {
  char path[256];
  strlcpy(path, s_ota.source, sizeof(path));
  uint8_t *buf = static_cast<uint8_t *>(heap_caps_malloc(4096, MALLOC_CAP_SPIRAM));
  if (!buf) {
    otaFail("Out of memory");
    vTaskDelete(nullptr);
    return;
  }

  int64_t sz = Storage::fileSize(path);
  if (sz < 4096 || (size_t)sz > kMaxOtaSlotBytes) {
    free(buf);
    otaFail("Invalid .bin size (must be 4 KB - 4.1 MB)");
    vTaskDelete(nullptr);
    return;
  }

  Storage::lock();
  FILE *f = fopen(path, "rb");
  uint8_t hdr[40] = {0};
  size_t hn = f ? fread(hdr, 1, sizeof(hdr), f) : 0;
  if (f) fseek(f, 0, SEEK_SET);
  Storage::unlock();

  if (!f) {
    free(buf);
    otaFail("Could not open .bin file");
    vTaskDelete(nullptr);
    return;
  }

  // Validate ESP32 app image header (0xE9 at offset 0) and esp_app_desc_t magic (0xABCD5432 at 0x20).
  // This rejects merged .factory.bin files (which have bootloader at 0x0) and corrupt files.
  uint32_t appMagic = (uint32_t)hdr[32] | ((uint32_t)hdr[33] << 8) | ((uint32_t)hdr[34] << 16) | ((uint32_t)hdr[35] << 24);
  if (hn < 36 || hdr[0] != 0xE9 || appMagic != 0xABCD5432u) {
    Storage::lock();
    fclose(f);
    Storage::unlock();
    free(buf);
    otaFail("Not an ESP32 app .bin (do not use .factory.bin)");
    vTaskDelete(nullptr);
    return;
  }

  const esp_partition_t *runPart = esp_ota_get_running_partition();
  const esp_partition_t *targetPart = esp_ota_get_next_update_partition(runPart);
  char targetLabel[24] = {0};
  if (targetPart) strlcpy(targetLabel, targetPart->label, sizeof(targetLabel));

  s_ota.totalKb.store((uint32_t)(sz / 1024));
  if (!Update.begin((size_t)sz, U_FLASH)) {
    Storage::lock();
    fclose(f);
    Storage::unlock();
    free(buf);
    otaFail(Update.errorString());
    vTaskDelete(nullptr);
    return;
  }

  uint32_t written = 0;
  bool ok = true;
  while (written < (uint32_t)sz) {
    Storage::lock();
    size_t r = fread(buf, 1, 4096, f);
    Storage::unlock();
    if (r == 0) {
      ok = false;
      otaFail("Read error from SD card");
      break;
    }
    size_t w = Update.write(buf, r);
    if (w != r) {
      ok = false;
      otaFail(Update.errorString());
      break;
    }
    written += (uint32_t)w;
    s_ota.doneKb.store(written / 1024u);
    int p = (int)((int64_t)written * 100 / sz);
    if (p > 100) p = 100;
    s_ota.pct.store(p);
    vTaskDelay(1);
  }

  Storage::lock();
  fclose(f);
  Storage::unlock();
  free(buf);

  if (!ok) {
    Update.abort();
    vTaskDelete(nullptr);
    return;
  }
  if (!Update.end(true)) {
    otaFail(Update.errorString());
    vTaskDelete(nullptr);
    return;
  }

  if (targetLabel[0]) BinApps::recordFlashed(path, (uint32_t)sz, targetLabel);
  s_ota.pct.store(100);
  s_ota.state.store((int)OtaState::Done);
  Log::printf("ota: SD .bin flash complete, reboot pending");
  vTaskDelete(nullptr);
}

// ------------------------------------------------------------------ AppStoreApp
class AppStoreApp : public AppBase {
public:
  AppId id() const override { return AppId::AppStore; }
  const char *title() const override { return "App Store"; }

  void onCreate(lv_obj_t *root, const Intent &in) override {
    root_ = root;
    Storage::mkdirs(kAppsDir);
    Storage::mkdirs(kAppsDataDir);
    catalog_ = static_cast<StoreEntry *>(heap_caps_calloc(kMaxCatalog, sizeof(StoreEntry), MALLOC_CAP_SPIRAM));
    installed_ = static_cast<StoreEntry *>(heap_caps_calloc(kMaxInstalled, sizeof(StoreEntry), MALLOC_CAP_SPIRAM));
    bins_ = static_cast<BinEntry *>(heap_caps_calloc(kMaxBins, sizeof(BinEntry), MALLOC_CAP_SPIRAM));
    scanInstalled();
    scanSdBins();
    if ((intentIs(in, "flash_bin") || intentIs(in, "launch_bin_app")) && in.str[0]) tab_ = TabSdBin;
    buildShell();
    timer_ = lv_timer_create([](lv_timer_t *t) { static_cast<AppStoreApp *>(t->user_data)->tick(); }, 250, this);
    if (tab_ == TabBrowse) fetchCatalog();
    if (intentIs(in, "launch_bin_app") && in.str[0]) launchBinApp(in.str);
    else if (intentIs(in, "flash_bin") && in.str[0]) promptFlashBinPath(in.str);
  }

  void onIntent(const Intent &in) override {
    if ((intentIs(in, "flash_bin") || intentIs(in, "launch_bin_app")) && in.str[0]) {
      running_ = false;
      tab_ = TabSdBin;
      scanSdBins();
      buildShell();
      if (intentIs(in, "launch_bin_app")) launchBinApp(in.str);
      else promptFlashBinPath(in.str);
    }
  }

  void onDestroy() override {
    lv_async_call_cancel(asyncRebuild, this);
    if (timer_) lv_timer_del(timer_);
    timer_ = nullptr;
    cancelReqs();
    freeRunnerData();
    if (catalog_) {
      free(catalog_);
      catalog_ = nullptr;
    }
    if (installed_) {
      free(installed_);
      installed_ = nullptr;
    }
    if (bins_) {
      free(bins_);
      bins_ = nullptr;
    }
  }

  bool onBack() override {
    if (s_ota.state.load() == (int)OtaState::Running) {
      Toast::info("Flashing in progress - please wait");
      return true;
    }
    if (running_) {
      closeRunner();
      return true;
    }
    return false;
  }

  void onEvent(const UiEvent &ev) override {
    if (ev.type != EventType::NetResult) return;

    if (ev.requestId == catalogReq_) {
      catalogReq_ = 0;
      catalogLoading_ = false;
      if (ev.i0 == 200 && ev.payload && ev.len > 0) {
        parseCatalog(static_cast<const char *>(ev.payload), ev.len);
        catalogErr_[0] = 0;
      } else {
        snprintf(catalogErr_, sizeof(catalogErr_),
                 SystemState::snapshot().wifiConnected ? "Could not load catalog (HTTP %ld)" : "Connect to Wi-Fi first",
                 (long)ev.i0);
      }
      scheduleRebuild();
      return;
    }

    if (ev.requestId == installReq_) {
      installReq_ = 0;
      if (ev.i0 == 200 && ev.payload && ev.len > 0 && safeId(installingId_)) {
        JsonDocument doc(Json::psram());
        if (deserializeJson(doc, static_cast<const char *>(ev.payload), ev.len) == DeserializationError::Ok &&
            doc["id"].is<const char *>() && doc["type"].is<const char *>()) {
          char path[96];
          appFilePath(installingId_, path, sizeof(path));
          if (Storage::writeAtomic(path, ev.payload, ev.len)) {
            Toast::success("Installed!");
            scanInstalled();
          } else {
            Toast::error("Save failed");
          }
        } else {
          Toast::error("Invalid mini-app package");
        }
      } else {
        Toast::error("Download failed");
      }
      installingId_[0] = 0;
      scheduleRebuild();
      return;
    }

    if (ev.requestId == otaCheckReq_) {
      otaCheckReq_ = 0;
      otaChecking_ = false;
      if (ev.i0 == 200 && ev.payload && ev.len > 0) {
        JsonDocument doc(Json::psram());
        if (deserializeJson(doc, static_cast<const char *>(ev.payload), ev.len) == DeserializationError::Ok) {
          strlcpy(otaLatestVer_, doc["version"] | "", sizeof(otaLatestVer_));
          strlcpy(otaNotes_, doc["notes"] | "", sizeof(otaNotes_));
          strlcpy(otaBinUrl_, doc["url"] | "", sizeof(otaBinUrl_));
          otaChecked_ = true;
          otaCheckErr_[0] = 0;
        } else {
          strlcpy(otaCheckErr_, "Invalid update manifest", sizeof(otaCheckErr_));
        }
      } else {
        snprintf(otaCheckErr_, sizeof(otaCheckErr_),
                 SystemState::snapshot().wifiConnected ? "Update check failed (HTTP %ld)" : "Connect to Wi-Fi first",
                 (long)ev.i0);
      }
      scheduleRebuild();
      return;
    }

    if (ev.requestId == widgetReq_) {
      widgetReq_ = 0;
      widgetLoading_ = false;
      if (ev.i0 == 200 && ev.payload && ev.len > 0) {
        extractWidgetText(static_cast<const char *>(ev.payload), ev.len);
      } else {
        snprintf(widgetText_, sizeof(widgetText_), "Request failed (HTTP %ld)", (long)ev.i0);
      }
      if (running_ && widgetLbl_) lv_label_set_text(widgetLbl_, widgetText_);
      return;
    }
  }

private:
  struct RowCtx {
    AppStoreApp *self;
    int idx;
    int arg;
  };

  void cancelReqs() {
    if (catalogReq_) NetService::cancel(catalogReq_);
    if (installReq_) NetService::cancel(installReq_);
    if (otaCheckReq_) NetService::cancel(otaCheckReq_);
    if (widgetReq_) NetService::cancel(widgetReq_);
    catalogReq_ = installReq_ = otaCheckReq_ = widgetReq_ = 0;
  }

  void scheduleRebuild() {
    lv_async_call_cancel(asyncRebuild, this);
    lv_async_call(asyncRebuild, this);
  }
  static void asyncRebuild(void *ud) { static_cast<AppStoreApp *>(ud)->rebuild(); }

  // ------------------------------------------------------------------ shell UI
  void buildShell() {
    lv_obj_clean(root_);
    body_ = nullptr;
    otaBar_ = otaStatusLbl_ = widgetLbl_ = cardLbl_ = cardSubLbl_ = nullptr;
    if (running_) {
      buildRunner();
      return;
    }
    Ui::header(root_, "App Store", LV_SYMBOL_REFRESH,
               [](void *ud) { static_cast<AppStoreApp *>(ud)->refreshCurrent(); }, this);
    lv_obj_t *wrap = Ui::plain(root_);
    lv_obj_set_pos(wrap, 0, Ui::kHeaderH);
    lv_obj_set_size(wrap, Ui::kW, Ui::kContentH - Ui::kHeaderH);
    lv_obj_set_flex_flow(wrap, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(wrap, 0, 0);
    lv_obj_set_style_pad_top(wrap, 6, 0);
    lv_obj_set_style_pad_row(wrap, 4, 0);
    lv_obj_set_flex_align(wrap, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    static const char *const kTabs[] = {"Browse", "Apps", "SD .bin", "OTA"};
    lv_obj_t *tabs = Ui::tabs(wrap, kTabs, 4, tab_,
                              [](void *ud, int i) { static_cast<AppStoreApp *>(ud)->setTab(i); }, this);
    lv_obj_set_width(tabs, Ui::kW - 2 * Ui::kPad);

    body_ = Ui::column(wrap, 10);
    lv_obj_set_width(body_, lv_pct(100));
    lv_obj_set_flex_grow(body_, 1);
    rebuildBody();
  }

  void rebuild() {
    if (running_ || !body_) {
      buildShell();
      return;
    }
    rebuildBody();
  }

  void setTab(int t) {
    if (t == tab_) return;
    tab_ = t;
    if (tab_ == TabBrowse && catalogCount_ == 0 && !catalogLoading_) fetchCatalog();
    if (tab_ == TabInstalled) scanInstalled();
    if (tab_ == TabSdBin) scanSdBins();
    if (tab_ == TabUpdates && !otaChecked_ && !otaChecking_) checkOta();
    scheduleRebuild();
  }

  void refreshCurrent() {
    if (tab_ == TabBrowse) {
      fetchCatalog();
    } else if (tab_ == TabInstalled) {
      scanInstalled();
      scheduleRebuild();
    } else if (tab_ == TabSdBin) {
      scanSdBins();
      scheduleRebuild();
    } else {
      checkOta();
    }
  }

  void rebuildBody() {
    if (!body_) return;
    lv_obj_clean(body_);
    lv_obj_scroll_to_y(body_, 0, LV_ANIM_OFF);
    otaBar_ = otaStatusLbl_ = nullptr;
    ctxCount_ = 0;

    // If a flash/OTA is actively running or just finished, show progress card on any tab.
    int st = s_ota.state.load();
    if (st == (int)OtaState::Running || st == (int)OtaState::Done) {
      lv_obj_t *c = makeCard(body_, 8);
      Ui::labelWrap(c, s_ota.label[0] ? s_ota.label : "Flashing firmware...", Theme::title());
      otaBar_ = Ui::progressBar(c, lv_pct(100), 14);
      lv_bar_set_value(otaBar_, s_ota.pct.load(), LV_ANIM_OFF);
      otaStatusLbl_ = Ui::labelWrap(
          c, st == (int)OtaState::Done ? "Flash complete! Restarting..." : "Writing to flash...", Theme::small());
      return;
    }

    switch (tab_) {
    case TabInstalled: buildInstalledTab(); break;
    case TabSdBin: buildSdBinTab(); break;
    case TabUpdates: buildUpdatesTab(); break;
    default: buildBrowseTab(); break;
    }
  }

  RowCtx *allocCtx(int idx, int arg = 0) {
    if (ctxCount_ >= 96) return nullptr;
    ctxPool_[ctxCount_] = {this, idx, arg};
    return &ctxPool_[ctxCount_++];
  }

  // ------------------------------------------------------------------ Browse
  void fetchCatalog() {
    if (catalogReq_) NetService::cancel(catalogReq_);
    catalogLoading_ = true;
    catalogErr_[0] = 0;
    catalogReq_ = netGet(kCatalogUrl, ParseKind::Raw, 32 * 1024);
    scheduleRebuild();
  }

  void parseCatalog(const char *json, size_t len) {
    catalogCount_ = 0;
    if (!catalog_) return;
    JsonDocument doc(Json::psram());
    if (deserializeJson(doc, json, len) != DeserializationError::Ok) return;
    JsonArray arr = doc["apps"].as<JsonArray>();
    if (arr.isNull()) return;
    for (JsonObject obj : arr) {
      if (catalogCount_ >= kMaxCatalog) break;
      const char *id = obj["id"] | "";
      if (!safeId(id)) continue;
      StoreEntry &e = catalog_[catalogCount_++];
      memset(&e, 0, sizeof(e));
      strlcpy(e.id, id, sizeof(e.id));
      strlcpy(e.name, obj["name"] | id, sizeof(e.name));
      strlcpy(e.version, obj["version"] | "1.0.0", sizeof(e.version));
      strlcpy(e.type, obj["type"] | "app", sizeof(e.type));
      strlcpy(e.author, obj["author"] | "", sizeof(e.author));
      strlcpy(e.desc, obj["desc"] | "", sizeof(e.desc));
      strlcpy(e.url, obj["url"] | "", sizeof(e.url));
    }
  }

  const StoreEntry *findInstalled(const char *id) const {
    if (!installed_) return nullptr;
    for (int i = 0; i < installedCount_; ++i)
      if (strcmp(installed_[i].id, id) == 0) return &installed_[i];
    return nullptr;
  }

  void buildBrowseTab() {
    if (catalogLoading_) {
      lv_obj_t *c = makeCard(body_);
      Ui::labelWrap(c, "Loading store catalog...", Theme::muted());
      return;
    }
    if (catalogErr_[0]) {
      lv_obj_t *c = makeCard(body_, 8);
      Ui::labelWrap(c, catalogErr_, Theme::error());
      lv_obj_t *b = Ui::button(c, LV_SYMBOL_REFRESH " Try again", true,
                               [](void *ud) { static_cast<AppStoreApp *>(ud)->fetchCatalog(); }, this);
      lv_obj_set_width(b, lv_pct(100));
      return;
    }
    if (catalogCount_ == 0) {
      lv_obj_t *c = makeCard(body_);
      Ui::labelWrap(c, "No mini-apps in catalog yet.", Theme::muted());
      return;
    }
    for (int i = 0; i < catalogCount_; ++i) {
      const StoreEntry &e = catalog_[i];
      const StoreEntry *inst = findInstalled(e.id);
      bool busy = installingId_[0] && strcmp(installingId_, e.id) == 0;
      bool hasUpdate = inst && cmpSemver(inst->version, e.version) < 0;

      lv_obj_t *c = makeCard(body_, 4);
      Ui::labelWrap(c, e.name, Theme::title());
      char meta[56];
      snprintf(meta, sizeof(meta), "v%s  \xE2\x80\xA2  %s", e.version, e.type);
      Ui::labelWrap(c, meta, Theme::small());
      if (e.desc[0]) Ui::labelWrap(c, e.desc, Theme::muted());

      lv_obj_t *acts = Ui::row(c, 8);
      lv_obj_set_width(acts, lv_pct(100));
      lv_obj_set_style_pad_top(acts, 4, 0);
      if (busy) {
        lv_obj_t *b = Ui::button(acts, "Installing...", false, nullptr, nullptr);
        lv_obj_set_flex_grow(b, 1);
      } else if (!inst) {
        RowCtx *rc = allocCtx(i, 0);
        lv_obj_t *b = Ui::button(acts, "Install", true,
                                 [](void *ud) {
                                   auto *x = static_cast<RowCtx *>(ud);
                                   x->self->installFromCatalog(x->idx);
                                 },
                                 rc);
        lv_obj_set_flex_grow(b, 1);
      } else {
        if (hasUpdate) {
          RowCtx *rc = allocCtx(i, 0);
          lv_obj_t *bu = Ui::button(acts, "Update", true,
                                    [](void *ud) {
                                      auto *x = static_cast<RowCtx *>(ud);
                                      x->self->installFromCatalog(x->idx);
                                    },
                                    rc);
          lv_obj_set_flex_grow(bu, 1);
        }
        RowCtx *ro = allocCtx(i, 1);
        lv_obj_t *bo = Ui::button(acts, "Open", !hasUpdate,
                                  [](void *ud) {
                                    auto *x = static_cast<RowCtx *>(ud);
                                    x->self->launchMiniApp(x->self->catalog_[x->idx].id);
                                  },
                                  ro);
        lv_obj_set_flex_grow(bo, 1);
        RowCtx *rd = allocCtx(i, 2);
        Ui::button(acts, LV_SYMBOL_TRASH, false,
                   [](void *ud) {
                     auto *x = static_cast<RowCtx *>(ud);
                     x->self->removeMiniApp(x->self->catalog_[x->idx].id);
                   },
                   rd);
      }
    }
  }

  void installFromCatalog(int idx) {
    if (idx < 0 || idx >= catalogCount_ || installReq_) return;
    const StoreEntry &e = catalog_[idx];
    if (!e.url[0]) return;
    strlcpy(installingId_, e.id, sizeof(installingId_));
    installReq_ = netGet(e.url, ParseKind::Raw, 32 * 1024);
    scheduleRebuild();
  }

  void removeMiniApp(const char *id) {
    if (!safeId(id)) return;
    char p[96];
    appFilePath(id, p, sizeof(p));
    Storage::remove(p);
    appDataPath(id, p, sizeof(p));
    Storage::remove(p);
    Toast::info("Removed");
    scanInstalled();
    scheduleRebuild();
  }

  // ------------------------------------------------------------------ Installed
  void scanInstalled() {
    installedCount_ = 0;
    if (!installed_) return;
    DirEntry *entries = static_cast<DirEntry *>(heap_caps_calloc(kMaxInstalled, sizeof(DirEntry), MALLOC_CAP_SPIRAM));
    if (!entries) return;
    int n = Storage::listDir(kAppsDir, entries, kMaxInstalled);
    for (int i = 0; i < n && installedCount_ < kMaxInstalled; ++i) {
      if (entries[i].isDir || !Storage::hasExt(entries[i].name, "json")) continue;
      char path[128];
      Storage::joinPath(path, sizeof(path), kAppsDir, entries[i].name);
      JsonDocument doc(Json::psram());
      if (!Storage::loadJson(path, doc)) continue;
      const char *id = doc["id"] | "";
      if (!safeId(id)) continue;
      StoreEntry &e = installed_[installedCount_++];
      memset(&e, 0, sizeof(e));
      strlcpy(e.id, id, sizeof(e.id));
      strlcpy(e.name, doc["name"] | id, sizeof(e.name));
      strlcpy(e.version, doc["version"] | "1.0.0", sizeof(e.version));
      strlcpy(e.type, doc["type"] | "app", sizeof(e.type));
      strlcpy(e.desc, doc["desc"] | "", sizeof(e.desc));
    }
    free(entries);
  }

  void buildInstalledTab() {
    if (installedCount_ == 0) {
      lv_obj_t *c = makeCard(body_, 8);
      Ui::labelWrap(c, "No mini-apps installed yet.\nOpen the Browse tab to install apps.", Theme::muted());
      lv_obj_t *b = Ui::button(c, "Browse Store", true,
                               [](void *ud) { static_cast<AppStoreApp *>(ud)->setTab(TabBrowse); }, this);
      lv_obj_set_width(b, lv_pct(100));
      return;
    }
    for (int i = 0; i < installedCount_; ++i) {
      const StoreEntry &e = installed_[i];
      lv_obj_t *c = makeCard(body_, 4);
      Ui::labelWrap(c, e.name, Theme::title());
      char meta[56];
      snprintf(meta, sizeof(meta), "v%s  \xE2\x80\xA2  %s", e.version, e.type);
      Ui::labelWrap(c, meta, Theme::small());

      lv_obj_t *acts = Ui::row(c, 8);
      lv_obj_set_width(acts, lv_pct(100));
      lv_obj_set_style_pad_top(acts, 4, 0);
      RowCtx *ro = allocCtx(i, 0);
      lv_obj_t *bo = Ui::button(acts, "Open", true,
                                [](void *ud) {
                                  auto *x = static_cast<RowCtx *>(ud);
                                  x->self->launchMiniApp(x->self->installed_[x->idx].id);
                                },
                                ro);
      lv_obj_set_flex_grow(bo, 1);
      RowCtx *rd = allocCtx(i, 1);
      Ui::button(acts, LV_SYMBOL_TRASH, false,
                 [](void *ud) {
                   auto *x = static_cast<RowCtx *>(ud);
                   x->self->removeMiniApp(x->self->installed_[x->idx].id);
                 },
                 rd);
    }
  }

  // ------------------------------------------------------------------ SD .bin Launcher
  void scanDirForBins(const char *dir, const char *label) {
    if (!bins_ || binCount_ >= kMaxBins || !Storage::isDir(dir)) return;
    DirEntry *entries = static_cast<DirEntry *>(heap_caps_calloc(64, sizeof(DirEntry), MALLOC_CAP_SPIRAM));
    if (!entries) return;
    int n = Storage::listDir(dir, entries, 64);
    for (int i = 0; i < n && binCount_ < kMaxBins; ++i) {
      if (entries[i].isDir || !Storage::hasExt(entries[i].name, "bin")) continue;
      BinEntry &b = bins_[binCount_++];
      memset(&b, 0, sizeof(b));
      Storage::joinPath(b.path, sizeof(b.path), dir, entries[i].name);
      strlcpy(b.name, entries[i].name, sizeof(b.name));
      strlcpy(b.folder, label, sizeof(b.folder));
      b.size = entries[i].size;
    }
    free(entries);
  }

  void scanSdBins() {
    binCount_ = 0;
    if (!Storage::sdMounted()) return;
    scanDirForBins(SD_ROOT "/bins", "/sd/bins");
    scanDirForBins(SD_ROOT "/apps", "/sd/apps");
    scanDirForBins(SD_ROOT, "/sd");
  }

  void startSdFlash(const char *path) {
    if (s_ota.state.load() == (int)OtaState::Running) return;
    if (!path || !path[0]) return;
    strlcpy(s_ota.source, path, sizeof(s_ota.source));
    snprintf(s_ota.label, sizeof(s_ota.label), "Flashing %s", Storage::baseName(path));
    s_ota.err[0] = 0;
    s_ota.pct.store(0);
    s_ota.doneKb.store(0);
    s_ota.totalKb.store(0);
    s_ota.state.store((int)OtaState::Running);
    // CRITICAL: internal RAM stack because Update.write() disables flash cache!
    BaseType_t ok = xTaskCreatePinnedToCore(sdFlashTask, "sd_flash", 8192, nullptr, 3, nullptr, 0);
    if (ok != pdPASS) otaFail("Could not start flash task");
    scheduleRebuild();
  }

  void bootOtherSlotNow() {
    const esp_partition_t *r = esp_ota_get_running_partition();
    const esp_partition_t *o = esp_ota_get_next_update_partition(r);
    if (o && esp_ota_set_boot_partition(o) == ESP_OK) {
      Toast::success("Booting firmware...");
      lv_timer_create(
          [](lv_timer_t *t) {
            lv_timer_del(t);
            esp_restart();
          },
          350, nullptr);
    } else {
      Toast::error("Could not switch slot");
    }
  }

  void launchBinApp(const char *path) {
    if (!path || !path[0]) return;
    if (!Storage::sdMounted()) Storage::remountSd();
    int64_t sz = Storage::fileSize(path);
    const esp_partition_t *r = esp_ota_get_running_partition();
    const esp_partition_t *o = esp_ota_get_next_update_partition(r);
    esp_app_desc_t desc = {};
    if (sz > 0 && o && BinApps::isAlreadyFlashed(path, (uint32_t)sz, o->label) &&
        esp_ota_get_partition_description(o, &desc) == ESP_OK) {
      strlcpy(pendingBinPath_, path, sizeof(pendingBinPath_));
      int idx = BinApps::findByPath(path);
      const char *appName = idx >= 0 ? BinApps::at(idx)->name : Storage::baseName(path);
      char title[48], msg[192];
      snprintf(title, sizeof(title), "Launch %s", appName);
      snprintf(msg, sizeof(msg),
               "\"%s\" is already loaded in the OTA slot!\n\nInstant Boot starts in <1s without re-flashing.\n"
               "Return to PocketlumeOS: RESET + hold BOOT 2s.",
               appName);
      Ui::choice(title, msg, "Instant Boot", "Re-Flash",
                 [](void *ud, int ans) {
                   auto *s = static_cast<AppStoreApp *>(ud);
                   if (ans == 1) s->bootOtherSlotNow();
                   else if (ans == 0) s->startSdFlash(s->pendingBinPath_);
                 },
                 this);
      return;
    }
    if (sz <= 0) {
      Toast::error("SD .bin file not found - insert SD card");
      return;
    }
    promptFlashBinPath(path);
  }

  void promptFlashBinPath(const char *path) {
    strlcpy(pendingBinPath_, path, sizeof(pendingBinPath_));
    char msg[210];
    snprintf(msg, sizeof(msg),
             "Flash \"%s\" into the other OTA slot and reboot?\n\n"
             "Return to PocketlumeOS anytime: tap RESET, then hold BOOT for 2s.",
             Storage::baseName(path));
    bool alreadyPinned = BinApps::findByPath(path) >= 0;
    if (!alreadyPinned) {
      Ui::choice("SD .bin Firmware", msg, "Flash & Boot", "Turn into App",
                 [](void *ud, int ans) {
                   auto *s = static_cast<AppStoreApp *>(ud);
                   if (ans == 1) s->startSdFlash(s->pendingBinPath_);
                   else if (ans == 0) s->openPinBinSheet(s->pendingBinPath_);
                 },
                 this);
    } else {
      Ui::confirm("Flash & Boot .bin?", msg, "Flash",
                  [](void *ud) {
                    auto *s = static_cast<AppStoreApp *>(ud);
                    s->startSdFlash(s->pendingBinPath_);
                  },
                  this);
    }
  }

  static constexpr int kPinIconCount = 8;
  static constexpr IconId kPinIcons[kPinIconCount] = {
      IconId::Wifi, IconId::Reaction, IconId::Binary, IconId::Compass,
      IconId::Settings, IconId::Games, IconId::Password, IconId::Flashlight,
  };
  char pinPath_[128] = {0};
  int pinIconIdx_ = 0;
  bool pinAccent_ = true;
  lv_obj_t *pinNameTa_ = nullptr;
  lv_obj_t *pinIconBtns_[kPinIconCount] = {nullptr};

  void openPinBinSheet(const char *path) {
    if (!path || !path[0]) return;
    strlcpy(pinPath_, path, sizeof(pinPath_));
    char defName[24];
    int existing = BinApps::findByPath(path);
    if (existing >= 0) {
      const BinApps::Entry *en = BinApps::at(existing);
      strlcpy(defName, en->name, sizeof(defName));
      pinAccent_ = en->accent;
      pinIconIdx_ = 0;
      for (int i = 0; i < kPinIconCount; ++i)
        if (kPinIcons[i] == en->icon) pinIconIdx_ = i;
    } else {
      BinApps::suggestName(path, defName, sizeof(defName));
      pinIconIdx_ = 0;
      pinAccent_ = true;
    }

    lv_obj_t *col = Ui::sheet("Turn .bin into Home App", 336);
    Ui::label(col, "App Name:", Theme::small());
    pinNameTa_ = Ui::input(col, "e.g. Marauder", Ui::InputKind::Text, 20);
    lv_textarea_set_text(pinNameTa_, defName);

    Ui::label(col, "Choose Icon:", Theme::small());
    lv_obj_t *r1 = Ui::row(col, 8);
    lv_obj_set_width(r1, lv_pct(100));
    lv_obj_set_flex_align(r1, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *r2 = Ui::row(col, 8);
    lv_obj_set_width(r2, lv_pct(100));
    lv_obj_set_flex_align(r2, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    for (int i = 0; i < kPinIconCount; ++i) {
      RowCtx *rc = allocCtx(i, 0);
      lv_obj_t *b = Ui::vecButton(
          i < 4 ? r1 : r2, kPinIcons[i],
          [](void *ud) {
            auto *x = static_cast<RowCtx *>(ud);
            x->self->pinIconIdx_ = x->idx;
            for (int k = 0; k < kPinIconCount; ++k) {
              if (!x->self->pinIconBtns_[k]) continue;
              Ui::styleAsAccent(x->self->pinIconBtns_[k], k == x->self->pinIconIdx_);
            }
          },
          rc, 48, i == pinIconIdx_);
      pinIconBtns_[i] = b;
    }

    Ui::toggleRow(col, "Accent Tile Color", pinAccent_,
                  [](void *ud, int on) { static_cast<AppStoreApp *>(ud)->pinAccent_ = (on != 0); }, this);

    lv_obj_t *saveBtn = Ui::button(
        col, existing >= 0 ? "Update Home App" : "Add to Home Screen", true,
        [](void *ud) {
          auto *s = static_cast<AppStoreApp *>(ud);
          const char *nm = s->pinNameTa_ ? lv_textarea_get_text(s->pinNameTa_) : "";
          char clean[24];
          strlcpy(clean, nm, sizeof(clean));
          if (!clean[0]) BinApps::suggestName(s->pinPath_, clean, sizeof(clean));
          if (BinApps::upsert(clean, s->pinPath_, kPinIcons[s->pinIconIdx_], s->pinAccent_)) {
            Ui::closeModal();
            Launcher::reloadApps();
            Toast::success("Added to Home Screen!");
            s->scheduleRebuild();
          } else {
            Toast::error("Max 12 .bin apps reached");
          }
        },
        this);
    lv_obj_set_width(saveBtn, lv_pct(100));
    lv_obj_set_height(saveBtn, 42);
  }

  void buildSdBinTab() {
    if (s_ota.state.load() == (int)OtaState::Error) {
      lv_obj_t *ec = makeCard(body_, 6);
      char errBuf[160];
      snprintf(errBuf, sizeof(errBuf), "Flash error: %s", s_ota.err);
      Ui::labelWrap(ec, errBuf, Theme::error());
    }

    lv_obj_t *info = makeCard(body_, 4);
    Ui::labelWrap(info, "SD .bin Apps & Launcher", Theme::title());
    Ui::labelWrap(info,
                  "Put ESP32-S3 app .bin files (like Marauder) in /sd, /sd/bins, or /sd/apps.\n"
                  "Tap '+ App' to pin any .bin onto your Home Screen! Return to PocketlumeOS: RESET + hold BOOT 2s.",
                  Theme::small());

    // Installed Home Screen .bin Apps
    int pinnedN = BinApps::count();
    if (pinnedN > 0) {
      Ui::sectionTitle(body_, "HOME SCREEN .BIN APPS");
      for (int i = 0; i < pinnedN; ++i) {
        const BinApps::Entry *en = BinApps::at(i);
        if (!en) continue;
        lv_obj_t *c = makeCard(body_, 4);
        Ui::labelWrap(c, en->name, Theme::text());
        Ui::labelWrap(c, en->path, Theme::small());
        lv_obj_t *row = Ui::row(c, 8);
        lv_obj_set_width(row, lv_pct(100));
        RowCtx *rcLaunch = allocCtx(i, 1);
        lv_obj_t *lb = Ui::button(
            row, LV_SYMBOL_PLAY " Launch", true,
            [](void *ud) {
              auto *x = static_cast<RowCtx *>(ud);
              const BinApps::Entry *e = BinApps::at(x->idx);
              if (e) x->self->launchBinApp(e->path);
            },
            rcLaunch);
        lv_obj_set_flex_grow(lb, 1);

        RowCtx *rcRm = allocCtx(i, 2);
        lv_obj_t *rb = Ui::button(
            row, "Remove", false,
            [](void *ud) {
              auto *x = static_cast<RowCtx *>(ud);
              if (BinApps::removeAt(x->idx)) {
                Launcher::reloadApps();
                Toast::info("Removed from Home Screen");
                x->self->scheduleRebuild();
              }
            },
            rcRm);
        lv_obj_set_width(rb, 86);
      }
    }

    const esp_partition_t *run = esp_ota_get_running_partition();
    const esp_partition_t *other = esp_ota_get_next_update_partition(run);
    esp_app_desc_t desc = {};
    if (other && esp_ota_get_partition_description(other, &desc) == ESP_OK && desc.project_name[0]) {
      lv_obj_t *sc = makeCard(body_, 6);
      char slotTitle[112];
      snprintf(slotTitle, sizeof(slotTitle), "Other slot (%s): %s %s", other->label, desc.project_name, desc.version);
      Ui::labelWrap(sc, slotTitle, Theme::text());
      lv_obj_t *sb = Ui::button(
          sc, LV_SYMBOL_REFRESH " Boot Other Slot", false,
          [](void *ud) {
            Ui::confirm("Boot other OTA slot?", "Switches immediately to the firmware already in the other OTA slot.",
                        "Boot",
                        [](void *u) { static_cast<AppStoreApp *>(u)->bootOtherSlotNow(); }, ud);
          },
          this);
      lv_obj_set_width(sb, lv_pct(100));
    }

    if (!Storage::sdMounted()) {
      lv_obj_t *c = makeCard(body_, 8);
      Ui::labelWrap(c, "No SD card mounted.", Theme::muted());
      lv_obj_t *b = Ui::button(c, LV_SYMBOL_REFRESH " Remount SD", true,
                               [](void *ud) {
                                 Storage::remountSd();
                                 auto *s = static_cast<AppStoreApp *>(ud);
                                 s->scanSdBins();
                                 s->scheduleRebuild();
                               },
                               this);
      lv_obj_set_width(b, lv_pct(100));
      return;
    }

    if (binCount_ == 0) {
      lv_obj_t *c = makeCard(body_);
      Ui::labelWrap(c, "No .bin files found in /sd, /sd/bins, or /sd/apps.", Theme::muted());
      return;
    }

    Ui::sectionTitle(body_, "SD CARD .BIN FILES");
    for (int i = 0; i < binCount_; ++i) {
      const BinEntry &b = bins_[i];
      bool pinned = BinApps::findByPath(b.path) >= 0;
      bool cached = other && BinApps::isAlreadyFlashed(b.path, b.size, other->label);
      lv_obj_t *c = makeCard(body_, 4);
      Ui::labelWrap(c, b.name, Theme::text());
      char sz[24], meta[96];
      fmtBytes(b.size, sz, sizeof(sz));
      snprintf(meta, sizeof(meta), "%s  \xE2\x80\xA2  %s%s", b.folder, sz, cached ? "  \xE2\x80\xA2  Ready (<1s)" : "");
      Ui::labelWrap(c, meta, Theme::small());

      lv_obj_t *row = Ui::row(c, 8);
      lv_obj_set_width(row, lv_pct(100));

      RowCtx *rcBoot = allocCtx(i, 0);
      lv_obj_t *btn = Ui::button(row, cached ? LV_SYMBOL_PLAY " Boot" : LV_SYMBOL_PLAY " Flash", true,
                                 [](void *ud) {
                                   auto *x = static_cast<RowCtx *>(ud);
                                   x->self->launchBinApp(x->self->bins_[x->idx].path);
                                 },
                                 rcBoot);
      lv_obj_set_flex_grow(btn, 1);

      RowCtx *rcPin = allocCtx(i, 1);
      lv_obj_t *pinBtn = Ui::button(row, pinned ? "Edit App" : "+ App", false,
                                    [](void *ud) {
                                      auto *x = static_cast<RowCtx *>(ud);
                                      x->self->openPinBinSheet(x->self->bins_[x->idx].path);
                                    },
                                    rcPin);
      lv_obj_set_width(pinBtn, 94);
    }
  }

  // ------------------------------------------------------------------ Updates (OTA)
  void checkOta() {
    if (otaCheckReq_) NetService::cancel(otaCheckReq_);
    otaChecking_ = true;
    otaCheckErr_[0] = 0;
    otaCheckReq_ = netGet(kOtaUrl, ParseKind::Raw, 8 * 1024);
    scheduleRebuild();
  }

  void startOta() {
    if (s_ota.state.load() == (int)OtaState::Running) return;
    if (!otaBinUrl_[0]) {
      Toast::error("No firmware URL");
      return;
    }
    if (!SystemState::snapshot().wifiConnected) {
      Toast::error("Connect to Wi-Fi first");
      return;
    }
    strlcpy(s_ota.source, otaBinUrl_, sizeof(s_ota.source));
    snprintf(s_ota.label, sizeof(s_ota.label), "Installing v%s", otaLatestVer_);
    s_ota.err[0] = 0;
    s_ota.pct.store(0);
    s_ota.doneKb.store(0);
    s_ota.totalKb.store(0);
    s_ota.state.store((int)OtaState::Running);
    // CRITICAL: internal RAM stack because Update.write() disables flash cache!
    BaseType_t ok = xTaskCreatePinnedToCore(otaHttpTask, "ota_dl", 8192, nullptr, 3, nullptr, 0);
    if (ok != pdPASS) otaFail("Could not start OTA task");
    scheduleRebuild();
  }

  void buildUpdatesTab() {
    lv_obj_t *c = makeCard(body_, 6);
    Ui::labelWrap(c, "System Update", Theme::title());
    char cur[64];
    snprintf(cur, sizeof(cur), "Installed: v%s", PL_VERSION);
    Ui::labelWrap(c, cur, Theme::muted());

    if (s_ota.state.load() == (int)OtaState::Error) {
      char errBuf[160];
      snprintf(errBuf, sizeof(errBuf), "OTA failed: %s", s_ota.err);
      Ui::labelWrap(c, errBuf, Theme::error());
    }

    if (otaChecking_) {
      Ui::labelWrap(c, "Checking GitHub for updates...", Theme::muted());
      return;
    }
    if (otaCheckErr_[0]) {
      Ui::labelWrap(c, otaCheckErr_, Theme::error());
      lv_obj_t *b = Ui::button(c, LV_SYMBOL_REFRESH " Check again", true,
                               [](void *ud) { static_cast<AppStoreApp *>(ud)->checkOta(); }, this);
      lv_obj_set_width(b, lv_pct(100));
      return;
    }
    if (!otaChecked_) {
      lv_obj_t *b = Ui::button(c, LV_SYMBOL_REFRESH " Check for updates", true,
                               [](void *ud) { static_cast<AppStoreApp *>(ud)->checkOta(); }, this);
      lv_obj_set_width(b, lv_pct(100));
      return;
    }

    int cmp = cmpSemver(PL_VERSION, otaLatestVer_);
    char latestLine[80];
    if (cmp < 0)
      snprintf(latestLine, sizeof(latestLine), "Update available: v%s", otaLatestVer_);
    else
      snprintf(latestLine, sizeof(latestLine), "Up to date (v%s)", otaLatestVer_);
    Ui::labelWrap(c, latestLine, cmp < 0 ? Theme::accentText() : Theme::success());
    if (otaNotes_[0]) Ui::labelWrap(c, otaNotes_, Theme::small());

    char btnTxt[48];
    snprintf(btnTxt, sizeof(btnTxt), cmp < 0 ? "Install v%s" : "Reinstall v%s", otaLatestVer_);
    lv_obj_t *b = Ui::button(
        c, btnTxt, cmp < 0,
        [](void *ud) {
          AppStoreApp *self = static_cast<AppStoreApp *>(ud);
          Ui::confirm("Install OS Update?",
                      "Downloads firmware over Wi-Fi and restarts PocketlumeOS. Keep power connected.", "Install",
                      [](void *u) { static_cast<AppStoreApp *>(u)->startOta(); }, self);
        },
        this);
    lv_obj_set_width(b, lv_pct(100));
  }

  void tick() {
    int st = s_ota.state.load();
    if (st == (int)OtaState::Running) {
      if (otaBar_) lv_bar_set_value(otaBar_, s_ota.pct.load(), LV_ANIM_OFF);
      if (otaStatusLbl_) {
        uint32_t d = s_ota.doneKb.load(), tot = s_ota.totalKb.load();
        if (tot > 0)
          lv_label_set_text_fmt(otaStatusLbl_, "Flashing: %d%% (%lu / %lu KB)", s_ota.pct.load(),
                                (unsigned long)d, (unsigned long)tot);
        else
          lv_label_set_text_fmt(otaStatusLbl_, "Flashing: %lu KB", (unsigned long)d);
      }
    } else if (st == (int)OtaState::Done && !rebootScheduled_) {
      rebootScheduled_ = true;
      if (otaBar_) lv_bar_set_value(otaBar_, 100, LV_ANIM_OFF);
      if (otaStatusLbl_) lv_label_set_text(otaStatusLbl_, "Done! Restarting...");
      Toast::success("Flash complete! Restarting...");
      lv_timer_t *rt = lv_timer_create([](lv_timer_t *t) {
        lv_timer_del(t);
        esp_restart();
      }, 1500, nullptr);
      (void)rt;
    } else if (st == (int)OtaState::Error && lastOtaState_ == (int)OtaState::Running) {
      scheduleRebuild();
    }
    lastOtaState_ = st;
  }

  // ------------------------------------------------------------------ Mini-App Runner
  struct FlashCard {
    char front[128];
    char back[128];
  };
  struct SoundPad {
    char label[24];
    uint16_t freq;
    uint16_t ms;
    bool square;
    char seq[16];
  };
  struct TallyItem {
    char label[48];
    int32_t value;
    int32_t step;
    bool checked;
  };

  void freeRunnerData() {
    if (cards_) {
      free(cards_);
      cards_ = nullptr;
    }
    if (pads_) {
      free(pads_);
      pads_ = nullptr;
    }
    if (items_) {
      free(items_);
      items_ = nullptr;
    }
    cardCount_ = padCount_ = itemCount_ = 0;
  }

  void launchMiniApp(const char *id) {
    if (!safeId(id)) return;
    char path[96];
    appFilePath(id, path, sizeof(path));
    JsonDocument doc(Json::psram());
    if (!Storage::loadJson(path, doc)) {
      Toast::error("Could not open mini-app");
      return;
    }
    freeRunnerData();
    strlcpy(runId_, id, sizeof(runId_));
    strlcpy(runName_, doc["name"] | id, sizeof(runName_));
    strlcpy(runType_, doc["type"] | "", sizeof(runType_));

    if (strcmp(runType_, "flashcards") == 0) {
      cards_ = static_cast<FlashCard *>(heap_caps_calloc(kMaxCards, sizeof(FlashCard), MALLOC_CAP_SPIRAM));
      JsonArray arr = doc["cards"].as<JsonArray>();
      if (cards_ && !arr.isNull()) {
        for (JsonObject o : arr) {
          if (cardCount_ >= kMaxCards) break;
          strlcpy(cards_[cardCount_].front, o["front"] | "", sizeof(cards_[0].front));
          strlcpy(cards_[cardCount_].back, o["back"] | "", sizeof(cards_[0].back));
          ++cardCount_;
        }
      }
      cardIdx_ = 0;
      cardFlipped_ = false;
    } else if (strcmp(runType_, "soundboard") == 0) {
      pads_ = static_cast<SoundPad *>(heap_caps_calloc(kMaxPads, sizeof(SoundPad), MALLOC_CAP_SPIRAM));
      JsonArray arr = doc["pads"].as<JsonArray>();
      if (pads_ && !arr.isNull()) {
        for (JsonObject o : arr) {
          if (padCount_ >= kMaxPads) break;
          strlcpy(pads_[padCount_].label, o["label"] | "Pad", sizeof(pads_[0].label));
          pads_[padCount_].freq = (uint16_t)(o["freq"] | 440);
          pads_[padCount_].ms = (uint16_t)(o["ms"] | 150);
          pads_[padCount_].square = o["square"] | false;
          strlcpy(pads_[padCount_].seq, o["seq"] | "", sizeof(pads_[0].seq));
          ++padCount_;
        }
      }
    } else if (strcmp(runType_, "counter") == 0 || strcmp(runType_, "checklist") == 0) {
      items_ = static_cast<TallyItem *>(heap_caps_calloc(kMaxItems, sizeof(TallyItem), MALLOC_CAP_SPIRAM));
      JsonArray arr = doc["items"].as<JsonArray>();
      if (items_ && !arr.isNull()) {
        for (JsonVariant v : arr) {
          if (itemCount_ >= kMaxItems) break;
          if (v.is<const char *>()) {
            strlcpy(items_[itemCount_].label, v.as<const char *>(), sizeof(items_[0].label));
            items_[itemCount_].step = 1;
          } else {
            strlcpy(items_[itemCount_].label, v["label"] | "Item", sizeof(items_[0].label));
            items_[itemCount_].step = v["step"] | 1;
          }
          ++itemCount_;
        }
      }
      loadItemsState();
    } else if (strcmp(runType_, "webwidget") == 0) {
      strlcpy(widgetTitle_, doc["title"] | runName_, sizeof(widgetTitle_));
      strlcpy(widgetEndpoint_, doc["endpoint"] | "", sizeof(widgetEndpoint_));
      strlcpy(widgetField_, doc["field"] | "", sizeof(widgetField_));
      strlcpy(widgetText_, "Loading...", sizeof(widgetText_));
      fetchWidget();
    }

    running_ = true;
    buildShell();
  }

  void closeRunner() {
    if (widgetReq_) {
      NetService::cancel(widgetReq_);
      widgetReq_ = 0;
    }
    running_ = false;
    freeRunnerData();
    buildShell();
  }

  void loadItemsState() {
    char p[96];
    appDataPath(runId_, p, sizeof(p));
    JsonDocument doc(Json::psram());
    if (!Storage::loadJson(p, doc)) return;
    JsonArray vals = doc["values"].as<JsonArray>();
    JsonArray chks = doc["checked"].as<JsonArray>();
    for (int i = 0; i < itemCount_; ++i) {
      if (!vals.isNull() && i < (int)vals.size()) items_[i].value = vals[i] | 0;
      if (!chks.isNull() && i < (int)chks.size()) items_[i].checked = chks[i] | false;
    }
  }

  void saveItemsState() {
    char p[96];
    appDataPath(runId_, p, sizeof(p));
    JsonDocument doc(Json::psram());
    JsonArray vals = doc["values"].to<JsonArray>();
    JsonArray chks = doc["checked"].to<JsonArray>();
    for (int i = 0; i < itemCount_; ++i) {
      vals.add(items_[i].value);
      chks.add(items_[i].checked);
    }
    Storage::saveJson(p, doc);
  }

  void fetchWidget() {
    if (!widgetEndpoint_[0]) return;
    if (widgetReq_) NetService::cancel(widgetReq_);
    widgetLoading_ = true;
    widgetReq_ = netGet(widgetEndpoint_, ParseKind::Raw, 16 * 1024);
  }

  void extractWidgetText(const char *raw, size_t len) {
    JsonDocument doc(Json::psram());
    if (deserializeJson(doc, raw, len) == DeserializationError::Ok && widgetField_[0]) {
      JsonVariant cur = doc.as<JsonVariant>();
      char path[64];
      strlcpy(path, widgetField_, sizeof(path));
      char *tok = strtok(path, ".");
      while (tok && !cur.isNull()) {
        cur = cur[tok];
        tok = strtok(nullptr, ".");
      }
      if (cur.is<const char *>()) {
        strlcpy(widgetText_, cur.as<const char *>(), sizeof(widgetText_));
        return;
      }
    }
    size_t cp = len < sizeof(widgetText_) - 1 ? len : sizeof(widgetText_) - 1;
    memcpy(widgetText_, raw, cp);
    widgetText_[cp] = 0;
  }

  void buildRunner() {
    Ui::header(root_, runName_, LV_SYMBOL_CLOSE, [](void *ud) { static_cast<AppStoreApp *>(ud)->closeRunner(); }, this);
    lv_obj_t *col = Ui::column(root_, 10);
    lv_obj_set_pos(col, 0, Ui::kHeaderH);
    lv_obj_set_size(col, Ui::kW, Ui::kContentH - Ui::kHeaderH);
    ctxCount_ = 0;

    if (strcmp(runType_, "flashcards") == 0) {
      if (cardCount_ == 0) {
        Ui::labelWrap(col, "No flashcards in this package.", Theme::muted());
        return;
      }
      cardSubLbl_ = Ui::labelWrap(col, "", Theme::small());
      lv_obj_t *card = Ui::card(col);
      lv_obj_set_width(card, lv_pct(100));
      lv_obj_set_height(card, 210);
      lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
      lv_obj_set_style_pad_row(card, 14, 0);
      lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
      lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_add_event_cb(
          card,
          [](lv_event_t *e) {
            auto *self = static_cast<AppStoreApp *>(lv_event_get_user_data(e));
            self->cardFlipped_ = !self->cardFlipped_;
            self->updateFlashcard();
          },
          LV_EVENT_CLICKED, this);
      cardLbl_ = Ui::labelWrap(card, "", Theme::title());
      lv_obj_set_style_text_align(cardLbl_, LV_TEXT_ALIGN_CENTER, 0);
      Ui::label(card, "Tap card to flip", Theme::small());

      lv_obj_t *nav = Ui::row(col, 10);
      lv_obj_set_width(nav, lv_pct(100));
      lv_obj_t *bp = Ui::button(nav, LV_SYMBOL_LEFT " Prev", false,
                                [](void *ud) {
                                  auto *s = static_cast<AppStoreApp *>(ud);
                                  s->cardIdx_ = (s->cardIdx_ + s->cardCount_ - 1) % s->cardCount_;
                                  s->cardFlipped_ = false;
                                  s->updateFlashcard();
                                },
                                this);
      lv_obj_set_flex_grow(bp, 1);
      lv_obj_t *bn = Ui::button(nav, "Next " LV_SYMBOL_RIGHT, true,
                                [](void *ud) {
                                  auto *s = static_cast<AppStoreApp *>(ud);
                                  s->cardIdx_ = (s->cardIdx_ + 1) % s->cardCount_;
                                  s->cardFlipped_ = false;
                                  s->updateFlashcard();
                                },
                                this);
      lv_obj_set_flex_grow(bn, 1);
      updateFlashcard();
    } else if (strcmp(runType_, "soundboard") == 0) {
      lv_obj_t *grid = Ui::plain(col);
      lv_obj_set_width(grid, lv_pct(100));
      lv_obj_set_height(grid, LV_SIZE_CONTENT);
      lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
      lv_obj_set_style_pad_row(grid, 10, 0);
      lv_obj_set_style_pad_column(grid, 10, 0);
      for (int i = 0; i < padCount_; ++i) {
        RowCtx *rc = allocCtx(i, 0);
        lv_obj_t *b = Ui::button(grid, pads_[i].label, (i % 2) == 0,
                                 [](void *ud) {
                                   auto *x = static_cast<RowCtx *>(ud);
                                   x->self->playPad(x->idx);
                                 },
                                 rc);
        lv_obj_set_size(b, 140, 56);
      }
    } else if (strcmp(runType_, "counter") == 0) {
      for (int i = 0; i < itemCount_; ++i) {
        lv_obj_t *c = Ui::card(col);
        lv_obj_set_width(c, lv_pct(100));
        lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(c, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        char txt[72];
        snprintf(txt, sizeof(txt), "%s: %ld", items_[i].label, (long)items_[i].value);
        lv_obj_t *lbl = Ui::label(c, txt, Theme::text());
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
        lv_obj_set_flex_grow(lbl, 1);
        lv_obj_t *btns = Ui::row(c, 6);
        RowCtx *rm = allocCtx(i, -1);
        RowCtx *rp = allocCtx(i, 1);
        Ui::button(btns, "-", false,
                   [](void *ud) {
                     auto *x = static_cast<RowCtx *>(ud);
                     x->self->bumpItem(x->idx, -1);
                   },
                   rm);
        Ui::button(btns, "+", true,
                   [](void *ud) {
                     auto *x = static_cast<RowCtx *>(ud);
                     x->self->bumpItem(x->idx, 1);
                   },
                   rp);
      }
      lv_obj_t *br = Ui::button(col, "Reset all to 0", false,
                                [](void *ud) {
                                  auto *s = static_cast<AppStoreApp *>(ud);
                                  for (int i = 0; i < s->itemCount_; ++i) s->items_[i].value = 0;
                                  s->saveItemsState();
                                  s->scheduleRebuild();
                                },
                                this);
      lv_obj_set_width(br, lv_pct(100));
    } else if (strcmp(runType_, "checklist") == 0) {
      for (int i = 0; i < itemCount_; ++i) {
        RowCtx *rc = allocCtx(i, 0);
        Ui::toggleRow(col, items_[i].label, items_[i].checked,
                      [](void *ud, int on) {
                        auto *x = static_cast<RowCtx *>(ud);
                        x->self->items_[x->idx].checked = (on != 0);
                        x->self->saveItemsState();
                      },
                      rc);
      }
    } else if (strcmp(runType_, "webwidget") == 0) {
      lv_obj_t *c = makeCard(col, 10);
      Ui::labelWrap(c, widgetTitle_, Theme::title());
      widgetLbl_ = Ui::labelWrap(c, widgetText_, Theme::text());
      lv_obj_t *br = Ui::button(c, LV_SYMBOL_REFRESH " Refresh", true,
                                [](void *ud) {
                                  auto *s = static_cast<AppStoreApp *>(ud);
                                  if (s->widgetLbl_) lv_label_set_text(s->widgetLbl_, "Loading...");
                                  s->fetchWidget();
                                },
                                this);
      lv_obj_set_width(br, lv_pct(100));
    } else {
      Ui::labelWrap(col, "Unsupported mini-app type. Update PocketlumeOS to run this app.", Theme::muted());
    }
  }

  void updateFlashcard() {
    if (!cards_ || cardCount_ == 0) return;
    if (cardSubLbl_)
      lv_label_set_text_fmt(cardSubLbl_, "Card %d of %d  \xE2\x80\xA2  %s", cardIdx_ + 1, cardCount_,
                            cardFlipped_ ? "English" : "Albanian");
    if (cardLbl_) lv_label_set_text(cardLbl_, cardFlipped_ ? cards_[cardIdx_].back : cards_[cardIdx_].front);
  }

  void playPad(int idx) {
    if (!pads_ || idx < 0 || idx >= padCount_) return;
    const SoundPad &p = pads_[idx];
    if (strcmp(p.seq, "chime") == 0) {
      AudioService::playSequence(SoundId::Chime);
    } else if (strcmp(p.seq, "ring") == 0) {
      AudioService::playSequence(SoundId::Ringtone);
    } else if (strcmp(p.seq, "alarm") == 0) {
      AudioService::playSequence(SoundId::Alarm);
    } else {
      AudioService::playTone(p.freq, p.ms, 100, p.square);
    }
  }

  void bumpItem(int idx, int dir) {
    if (!items_ || idx < 0 || idx >= itemCount_) return;
    items_[idx].value += dir * (items_[idx].step > 0 ? items_[idx].step : 1);
    if (items_[idx].value < 0) items_[idx].value = 0;
    saveItemsState();
    scheduleRebuild();
  }

  lv_obj_t *root_ = nullptr;
  lv_obj_t *body_ = nullptr;
  lv_obj_t *otaBar_ = nullptr;
  lv_obj_t *otaStatusLbl_ = nullptr;
  lv_obj_t *cardLbl_ = nullptr;
  lv_obj_t *cardSubLbl_ = nullptr;
  lv_obj_t *widgetLbl_ = nullptr;
  lv_timer_t *timer_ = nullptr;

  int tab_ = TabBrowse;
  StoreEntry *catalog_ = nullptr;
  int catalogCount_ = 0;
  bool catalogLoading_ = false;
  char catalogErr_[80] = {0};

  StoreEntry *installed_ = nullptr;
  int installedCount_ = 0;
  char installingId_[40] = {0};

  BinEntry *bins_ = nullptr;
  int binCount_ = 0;
  char pendingBinPath_[256] = {0};

  uint32_t catalogReq_ = 0;
  uint32_t installReq_ = 0;
  uint32_t otaCheckReq_ = 0;
  uint32_t widgetReq_ = 0;

  bool otaChecking_ = false;
  bool otaChecked_ = false;
  char otaCheckErr_[80] = {0};
  char otaLatestVer_[24] = {0};
  char otaNotes_[256] = {0};
  char otaBinUrl_[256] = {0};
  int lastOtaState_ = (int)OtaState::Idle;
  bool rebootScheduled_ = false;

  // Mini-app runner state
  bool running_ = false;
  char runId_[40] = {0};
  char runName_[48] = {0};
  char runType_[20] = {0};
  FlashCard *cards_ = nullptr;
  int cardCount_ = 0;
  int cardIdx_ = 0;
  bool cardFlipped_ = false;
  SoundPad *pads_ = nullptr;
  int padCount_ = 0;
  TallyItem *items_ = nullptr;
  int itemCount_ = 0;
  char widgetTitle_[48] = {0};
  char widgetEndpoint_[224] = {0};
  char widgetField_[64] = {0};
  char widgetText_[512] = {0};
  bool widgetLoading_ = false;

  RowCtx ctxPool_[96];
  int ctxCount_ = 0;
};
} // namespace

AppBase *createAppStoreApp() { return new (std::nothrow) AppStoreApp(); }
