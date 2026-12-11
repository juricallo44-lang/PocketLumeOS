#include "AboutApp.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp_arduino_version.h>
#include <esp_chip_info.h>
#include <esp_heap_caps.h>
#include <esp_idf_version.h>
#include <esp_mac.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <new>
#include <stdio.h>
#include <string.h>

#include "AppKit.h"
#include "pl_version.h"
#include "AppManager.h"
#include "AudioService.h"
#include "Battery.h"
#include "Display.h"
#include "Es8311.h"
#include "I2CBus.h"
#include "LedHal.h"
#include "LedService.h"
#include "NetService.h"
#include "SdCard.h"
#include "Settings.h"
#include "SystemState.h"
#include "Settings/TouchCalScreen.h"
#include "Toast.h"
#include "TouchDriver.h"
#include "board_pins.h"

namespace {
enum Tab : int { TabInfo = 0, TabHardware, TabScreen, TabHelp };
enum Telemetry : int {
  TChip, TCores, TCpu, TFlash, TPsram, THeap, THeapMin, TLargest, TLvgl, TFps, TFlush, TStacks, TUptime, TMac, TIp,
  TRssi, TChannel, TTls, TBuild, TLibs, TCount
};
const char *const kTeleNames[TCount] = {"Chip",          "Cores",       "CPU",          "Flash",   "PSRAM free",
                                        "Heap free",     "Heap min",    "Largest block", "LVGL mem", "UI FPS",
                                        "Flush",         "Stacks free", "Uptime",        "Wi-Fi MAC", "IP",
                                        "RSSI",          "Channel",     "TLS",           "Built",    "Libraries"};
const char *const kTaskNames[] = {"ui", "net", "audio", "chat", "daemon", "fsjob", "sip"};
constexpr int kTaskCount = 6;
constexpr int kTrail = 48;
constexpr int kTargets = 8;
const lv_point_t kTargetPts[kTargets] = {{12, 12},   {160, 12},  {307, 12},  {12, 240},
                                         {307, 240}, {12, 467},  {160, 467}, {307, 467}};
constexpr int kPatterns = 5;
const char *const kPatternNames[kPatterns] = {"Colour bars", "Gradients", "Pixel grid", "White", "Black"};

const char *i2cName(uint8_t a) {
  switch (a) {
  case 0x18: return "ES8311 audio codec";
  case 0x55: return "touch controller (primary)";
  case 0x38: return "touch controller (fallback)";
  case 0x0D: return "QMC5883L magnetometer";
  case 0x1E: return "HMC5883L magnetometer";
  default: return "unknown device";
  }
}

void fmtKB(uint32_t bytes, char *out, size_t cap) {
  if (bytes >= 1024u * 1024u)
    snprintf(out, cap, "%.2f MB", bytes / (1024.0 * 1024.0));
  else
    snprintf(out, cap, "%lu KB", (unsigned long)(bytes / 1024u));
}

class AboutApp : public AppBase {
public:
  AppId id() const override { return AppId::About; }
  const char *title() const override { return "About & Help"; }

  void onCreate(lv_obj_t *root, const Intent &) override {
    root_ = root;
    Ui::header(root, "About & Help");
    lv_obj_t *wrap = Ui::plain(root);
    lv_obj_set_pos(wrap, 0, Ui::kHeaderH);
    lv_obj_set_size(wrap, Ui::kW, Ui::kContentH - Ui::kHeaderH);
    lv_obj_set_flex_flow(wrap, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(wrap, 0, 0);
    lv_obj_set_style_pad_top(wrap, 6, 0);
    lv_obj_set_style_pad_row(wrap, 2, 0);
    lv_obj_set_flex_align(wrap, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    static const char *const kTabs[] = {"Info", "Hardware", "Screen", "Help"};
    lv_obj_t *tabs = Ui::tabs(wrap, kTabs, 4, tab_, [](void *ud, int i) { static_cast<AboutApp *>(ud)->setTab(i); },
                              this);
    lv_obj_set_width(tabs, Ui::kW - 2 * Ui::kPad);
    body_ = Ui::column(wrap, 8);
    lv_obj_set_width(body_, lv_pct(100));
    lv_obj_set_flex_grow(body_, 1);
    timer_ = lv_timer_create([](lv_timer_t *t) { static_cast<AboutApp *>(t->user_data)->tick(); }, 100, this);
    build();
  }

  void onPause() override {
    stopMic();
    closePattern(); // lives on lv_layer_top, above every app
    if (timer_) lv_timer_pause(timer_);
  }

  void onResume() override {
    if (timer_) lv_timer_resume(timer_);
  }

  void onDestroy() override {
    lv_async_call_cancel(asyncBuild, this);
    lv_async_call_cancel(asyncClosePattern, this);
    lv_async_call_cancel(asyncCloseDigitizer, this);
    if (timer_) lv_timer_del(timer_);
    timer_ = nullptr;
    stopMic();
    closePattern();
    digi_ = digiLbl_ = nullptr; // deleted with the root; chrome is the shell's job once the app is gone
  }

  bool onBack() override {
    if (pattern_) {
      closePattern();
      return true;
    }
    if (digi_) {
      closeDigitizer();
      return true;
    }
    return false;
  }

private:
  struct Ctx {
    AboutApp *self;
    int idx;
  };

  // ------------------------------------------------------------ tabs
  void setTab(int t) {
    if (t == tab_) return;
    tab_ = t;
    lv_async_call_cancel(asyncBuild, this);
    lv_async_call(asyncBuild, this);
  }
  static void asyncBuild(void *ud) { static_cast<AboutApp *>(ud)->build(); }

  void build() {
    stopMic();
    lv_obj_clean(body_);
    lv_obj_scroll_to_y(body_, 0, LV_ANIM_OFF);
    for (auto &l : tele_) l = nullptr;
    i2cLbl_ = touchLbl_ = dumpLbl_ = micBar_ = micLbl_ = sdLbl_ = batLbl_ = fpsLbl_ = nullptr;
    dumpLive_ = false;
    switch (tab_) {
    case TabHardware: buildHardware(); break;
    case TabScreen: buildScreen(); break;
    case TabHelp: buildHelp(); break;
    default: buildInfo(); break;
    }
    ticks_ = 0;
    tick();
  }

  lv_obj_t *section(const char *title) {
    Ui::sectionTitle(body_, title);
    lv_obj_t *c = Ui::card(body_);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, 6, 0);
    return c;
  }

  // ------------------------------------------------------------ Info
  void buildInfo() {
    lv_obj_t *hero = Ui::card(body_);
    lv_obj_set_flex_flow(hero, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(hero, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    Ui::label(hero, "PocketlumeOS", Theme::big());
    lv_obj_t *sub = Ui::labelWrap(hero, "Version " PL_VERSION " - 49 apps for " BOARD_NAME " (ESP32-S3, 320 x 480)",
                                  Theme::small());
    lv_obj_set_style_text_align(sub, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *c = section("Live telemetry (1 s)");
    for (int i = 0; i < TCount; ++i) {
      lv_obj_t *r = Ui::row(c, 8);
      lv_obj_set_width(r, lv_pct(100));
      lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
      lv_obj_t *k = Ui::label(r, kTeleNames[i], Theme::muted());
      lv_obj_set_width(k, 92);
      tele_[i] = Ui::label(r, "-");
      lv_label_set_long_mode(tele_[i], LV_LABEL_LONG_WRAP);
      lv_obj_set_flex_grow(tele_[i], 1);
      lv_obj_set_style_text_align(tele_[i], LV_TEXT_ALIGN_RIGHT, 0);
    }
    staticTelemetry();
  }

  void setTele(int i, const char *text) {
    if (tele_[i]) lv_label_set_text(tele_[i], text);
  }

  void staticTelemetry() {
    char b[160];
    esp_chip_info_t ci;
    esp_chip_info(&ci);
    snprintf(b, sizeof(b), "%s rev %u.%u", ESP.getChipModel(), (unsigned)(ci.revision / 100),
             (unsigned)(ci.revision % 100));
    setTele(TChip, b);
    snprintf(b, sizeof(b), "%d", ci.cores);
    setTele(TCores, b);
    snprintf(b, sizeof(b), "%lu MHz", (unsigned long)ESP.getCpuFreqMHz());
    setTele(TCpu, b);
    snprintf(b, sizeof(b), "%lu MB @ %lu MHz", (unsigned long)(ESP.getFlashChipSize() >> 20),
             (unsigned long)(ESP.getFlashChipSpeed() / 1000000u));
    setTele(TFlash, b);
    setTele(TLvgl, "custom allocator in PSRAM");
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(b, sizeof(b), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    setTele(TMac, b);
    setTele(TTls, NetService::tlsVerified() ? "verified (CA bundle)" : "TLS: unverified");
    setTele(TBuild, PL_VERSION ", " __DATE__ " " __TIME__);
    snprintf(b, sizeof(b), "LVGL %d.%d.%d, ArduinoJson %s, Arduino-ESP32 %d.%d.%d, ESP-IDF %s, Arduino_GFX + "
                           "own ST77922 driver",
             LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH, ARDUINOJSON_VERSION,
             ESP_ARDUINO_VERSION_MAJOR, ESP_ARDUINO_VERSION_MINOR, ESP_ARDUINO_VERSION_PATCH, esp_get_idf_version());
    setTele(TLibs, b);
  }

  void liveTelemetry() {
    char b[160], x[24], y[24];
    fmtKB(ESP.getFreePsram(), x, sizeof(x));
    fmtKB(ESP.getPsramSize(), y, sizeof(y));
    snprintf(b, sizeof(b), "%s of %s", x, y);
    setTele(TPsram, b);
    fmtKB(heap_caps_get_free_size(MALLOC_CAP_INTERNAL), x, sizeof(x));
    setTele(THeap, x);
    fmtKB(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL), x, sizeof(x));
    setTele(THeapMin, x);
    fmtKB(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), x, sizeof(x));
    setTele(TLargest, x);
    snprintf(b, sizeof(b), "%lu (%lu frames)", (unsigned long)Display::fps(), (unsigned long)Display::frameCount());
    setTele(TFps, b);
    snprintf(b, sizeof(b), "%.1f ms last, %.1f ms max", Display::lastFlushUs() / 1000.0,
             Display::maxFlushUs() / 1000.0);
    setTele(TFlush, b);
    size_t n = 0;
    b[0] = 0;
    for (int i = 0; i < kTaskCount; ++i) {
      TaskHandle_t h = xTaskGetHandle(kTaskNames[i]);
      int w = h ? snprintf(b + n, sizeof(b) - n, "%s%s %lu", n ? ", " : "", kTaskNames[i],
                           (unsigned long)uxTaskGetStackHighWaterMark(h))
                : snprintf(b + n, sizeof(b) - n, "%s%s -", n ? ", " : "", kTaskNames[i]);
      if (w < 0 || (size_t)w >= sizeof(b) - n) break;
      n += (size_t)w;
    }
    setTele(TStacks, b);
    uint64_t s = (uint64_t)(esp_timer_get_time() / 1000000);
    snprintf(b, sizeof(b), "%lud %02u:%02u:%02u", (unsigned long)(s / 86400), (unsigned)(s / 3600 % 24),
             (unsigned)(s / 60 % 60), (unsigned)(s % 60));
    setTele(TUptime, b);
    SystemStateData st = SystemState::snapshot();
    setTele(TIp, st.wifiConnected ? st.ip : "not connected");
    snprintf(b, sizeof(b), st.wifiConnected ? "%d dBm" : "-", st.rssi);
    setTele(TRssi, b);
    snprintf(b, sizeof(b), "%u", (unsigned)st.channel);
    setTele(TChannel, st.wifiConnected ? b : "-");
  }

  // ------------------------------------------------------------ Hardware
  void buildHardware() {
    lv_obj_t *c = section("I2C bus (SDA 38 / SCL 39)");
    i2cLbl_ = Ui::labelWrap(c, "", Theme::small());
    lv_obj_t *b = Ui::button(c, LV_SYMBOL_REFRESH " Scan", false,
                             [](void *ud) { static_cast<AboutApp *>(ud)->scanI2c(); }, this);
    lv_obj_set_width(b, lv_pct(100));
    scanI2c();

    c = section("Touch controller");
    touchLbl_ = Ui::labelWrap(c, "", Theme::small());
    touchInfo();
    bool sw, ix, iy;
    TouchDriver::getTransform(sw, ix, iy);
    Ui::toggleRow(c, "Swap X/Y (TOUCH_SWAP_XY)", sw, [](void *ud, int) { static_cast<AboutApp *>(ud)->setTouch(0); },
                  this);
    Ui::toggleRow(c, "Invert X (TOUCH_INVERT_X)", ix, [](void *ud, int) { static_cast<AboutApp *>(ud)->setTouch(1); },
                  this);
    Ui::toggleRow(c, "Invert Y (TOUCH_INVERT_Y)", iy, [](void *ud, int) { static_cast<AboutApp *>(ud)->setTouch(2); },
                  this);
    char opts[96];
    snprintf(opts, sizeof(opts), "%s\n%s\n%s", TouchDriver::mapName(0), TouchDriver::mapName(1),
             TouchDriver::mapName(2));
    Ui::labelWrap(c, "Register map (used first after a restart)", Theme::small());
    lv_obj_t *dd = Ui::dropdown(c, opts, Settings::get().tmap < TouchDriver::kMapCount ? Settings::get().tmap : 0,
                                [](void *, int i) {
                                  Settings::update([i](SysSettings &s) { s.tmap = (uint8_t)i; });
                                  Toast::info("Saved - used first after the next restart");
                                },
                                nullptr);
    lv_obj_set_width(dd, lv_pct(100));
    lv_obj_t *r = Ui::row(c, 8);
    lv_obj_set_width(r, lv_pct(100));
    b = Ui::button(r, "Raw dump", false, [](void *ud) { static_cast<AboutApp *>(ud)->toggleDump(); }, this);
    lv_obj_set_flex_grow(b, 1);
    b = Ui::button(r, "Digitizer", true, [](void *ud) { static_cast<AboutApp *>(ud)->openDigitizer(); }, this);
    lv_obj_set_flex_grow(b, 1);
    dumpLbl_ = Ui::labelWrap(c, "", Theme::small());
    lv_obj_set_style_text_font(dumpLbl_, Theme::font12(), 0);

    c = section(BOARD_HAS_ES8311 ? "Audio (ES8311)" : "Audio (I2S DAC)");
    uint8_t id1 = 0, id2 = 0;
    char line[96];
#if BOARD_HAS_ES8311
    if (Es8311::chipId(id1, id2))
      snprintf(line, sizeof(line), "Chip ID 0x%02X 0x%02X (expected 0x83 0x11)%s", id1, id2,
               id1 == 0x83 && id2 == 0x11 ? " - OK" : " - unexpected");
    else
      snprintf(line, sizeof(line), "Codec not answering at 0x18 - software volume fallback");
#else
    (void)id1;
    (void)id2;
    snprintf(line, sizeof(line), "Direct I2S DAC (BCLK=%d LRCK=%d DOUT=%d)", I2S_BCLK, I2S_LRCK, I2S_DOUT);
#endif
    Ui::labelWrap(c, line, Theme::small());
    r = Ui::row(c, 6);
    lv_obj_set_width(r, lv_pct(100));
    static const char *const kTones[] = {"440 Hz", "1 kHz", "3 kHz", "Chime"};
    for (int i = 0; i < 4; ++i) {
      toneCtx_[i] = {this, i};
      lv_obj_t *t = Ui::button(r, kTones[i], false,
                               [](void *ud) {
                                 int k = static_cast<Ctx *>(ud)->idx;
                                 static const uint16_t kHz[] = {440, 1000, 3000};
                                 if (k < 3)
                                   AudioService::playTone(kHz[k], 600, 100);
                                 else
                                   AudioService::playSequence(SoundId::Chime);
                               },
                               &toneCtx_[i]);
      lv_obj_set_flex_grow(t, 1);
    }
    Ui::toggleRow(c, "Microphone level", false,
                  [](void *ud, int on) {
                    AboutApp *self = static_cast<AboutApp *>(ud);
                    if (on)
                      self->startMic();
                    else
                      self->stopMic();
                  },
                  this);
    micBar_ = Ui::progressBar(c, lv_pct(100), 12);
    micLbl_ = Ui::label(c, "Mic off", Theme::small());

    c = section("SD card");
    sdLbl_ = Ui::labelWrap(c, "", Theme::small());
    c = section("Battery (IO8, 1:2 divider, no charge-status pin)");
    batLbl_ = Ui::labelWrap(c, "", Theme::small());

    c = section("LED colour order (LED_ORDER)");
    Ui::labelWrap(c, "Tap Red: the LED must light red. If it shows another colour, change the order below until "
                     "Red, Green and Blue all match.",
                  Theme::small());
    r = Ui::row(c, 6);
    lv_obj_set_width(r, lv_pct(100));
    static const char *const kRgb[] = {"Red", "Green", "Blue"};
    for (int i = 0; i < 3; ++i) {
      ledCtx_[i] = {this, i};
      lv_obj_t *t = Ui::button(r, kRgb[i], false,
                               [](void *ud) {
                                 int k = static_cast<Ctx *>(ud)->idx;
                                 LedService::preview(k == 0 ? 255 : 0, k == 1 ? 255 : 0, k == 2 ? 255 : 0);
                               },
                               &ledCtx_[i]);
      lv_obj_set_flex_grow(t, 1);
    }
    char ord[64];
    size_t n = 0;
    for (int i = 0; i < 6; ++i) n += (size_t)snprintf(ord + n, sizeof(ord) - n, "%s%s", i ? "\n" : "", LedHal::orderName((uint8_t)i));
    dd = Ui::dropdown(c, ord, LedHal::order() < 6 ? LedHal::order() : 0,
                      [](void *, int i) {
                        LedHal::setOrder((uint8_t)i);
                        Settings::update([i](SysSettings &s) { s.ledOrder = (uint8_t)i; });
                        LedService::preview(255, 0, 0);
                      },
                      nullptr);
    lv_obj_set_width(dd, lv_pct(100));
  }

  void scanI2c() {
    if (!i2cLbl_) return;
    uint8_t found[24];
    int n = I2CBus::scan(found, 24);
    char buf[512];
    size_t used = 0;
    buf[0] = 0;
    if (!n) used = (size_t)snprintf(buf, sizeof(buf), "No devices answered.");
    for (int i = 0; i < n && used < sizeof(buf); ++i) {
      int w = snprintf(buf + used, sizeof(buf) - used, "%s0x%02X  %s", i ? "\n" : "", found[i], i2cName(found[i]));
      if (w < 0) break;
      used += (size_t)w;
    }
    if (used < sizeof(buf))
      snprintf(buf + used, sizeof(buf) - used, "\nBus errors %lu, mutex timeouts %lu", (unsigned long)I2CBus::errorCount(),
               (unsigned long)I2CBus::timeoutCount());
    lv_label_set_text(i2cLbl_, buf);
  }

  void touchInfo() {
    if (!touchLbl_) return;
    char id[48];
    if (TouchDriver::chipIdString(id, sizeof(id)) <= 0) strlcpy(id, "-", sizeof(id));
    lv_label_set_text_fmt(touchLbl_,
                          "%s at 0x%02X\nChip ID: %s\nMap: %s (%s)\nReads %lu, invalid %lu, map switches %lu\nINT "
                          "line %s",
                          TouchDriver::present() ? "Controller" : "No controller", TouchDriver::address(), id,
                          TouchDriver::mapName(TouchDriver::mapIndex()),
                          TouchDriver::mapValidated() ? "validated" : "not validated yet",
                          (unsigned long)TouchDriver::readCount(), (unsigned long)TouchDriver::invalidCount(),
                          (unsigned long)TouchDriver::mapSwitches(),
                          TouchDriver::intEverLow() ? "seen low (OK)" : "never low - polled mode");
  }

  void setTouch(int which) {
    bool sw, ix, iy;
    TouchDriver::getTransform(sw, ix, iy);
    if (which == 0) sw = !sw;
    if (which == 1) ix = !ix;
    if (which == 2) iy = !iy;
    TouchDriver::setTransform(sw, ix, iy);
    if (TouchCalScreen::calibrated()) {
      TouchCalScreen::reset(); // it was measured for the old orientation
      Toast::show(ToastKind::Info, "Touch calibration reset for the new orientation");
    }
    Settings::update([sw, ix, iy](SysSettings &s) {
      s.tswap = sw;
      s.tinvx = ix;
      s.tinvy = iy;
    });
  }

  void toggleDump() {
    dumpLive_ = !dumpLive_;
    if (!dumpLive_ && dumpLbl_) lv_label_set_text(dumpLbl_, "");
  }

  void rawDump() {
    if (!dumpLbl_ || !dumpLive_) return;
    uint8_t b[16];
    if (!TouchDriver::rawDump(0x00, b)) {
      lv_label_set_text(dumpLbl_, "Raw read failed");
      return;
    }
    lv_label_set_text_fmt(dumpLbl_,
                          "reg 00: %02X %02X %02X %02X %02X %02X %02X %02X\nreg 08: %02X %02X %02X %02X %02X %02X "
                          "%02X %02X",
                          b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14],
                          b[15]);
  }

  void startMic() {
    if (micOn_) return;
    micOn_ = true;
    AudioService::micMonitor(true);
  }

  void stopMic() {
    if (!micOn_) return;
    micOn_ = false;
    AudioService::micMonitor(false);
    if (micLbl_) lv_label_set_text(micLbl_, "Mic off");
    if (micBar_) lv_bar_set_value(micBar_, 0, LV_ANIM_OFF);
  }

  void hardwareLive() {
    if (sdLbl_) {
      if (SdCard::mounted()) {
        char size[24], used[24];
        snprintf(size, sizeof(size), "%.1f GB", SdCard::cardSize() / (1024.0 * 1024 * 1024));
        snprintf(used, sizeof(used), "%.1f GB", SdCard::usedBytes() / (1024.0 * 1024 * 1024));
        lv_label_set_text_fmt(sdLbl_, "%s card, %s, %s used\nBus: %s", SdCard::typeName(), size, used,
                              SdCard::oneBitMode() ? "SD_MMC 1-bit (fallback)" : "SD_MMC 4-bit");
      } else {
        lv_label_set_text(sdLbl_, "No card mounted (FAT32 cards only; the card is never formatted).");
      }
    }
    if (batLbl_)
      lv_label_set_text_fmt(batLbl_, "%u mV (resting %u mV)  \xE2\x80\xA2  %u%%  \xE2\x80\xA2  %s",
                            (unsigned)Battery::millivolts(), (unsigned)Battery::restMillivolts(),
                            (unsigned)Battery::percent(),
                            !Battery::usbPowered() ? "on battery"
                            : Battery::usbHost()   ? "charging from USB"
                                                   : "charging");
    touchInfo();
  }

  // ------------------------------------------------------------ Screen
  void buildScreen() {
    lv_obj_t *c = section("Refresh");
    fpsLbl_ = Ui::labelWrap(c, "", Theme::small());
    c = section("Test patterns");
    Ui::labelWrap(c,
                  "Colour bars read white, yellow, cyan, green, magenta, red, blue, black from the left. "
                  "Tap the pattern for the next one; Back closes it.",
                  Theme::small());
    lv_obj_t *b = Ui::button(c, "Show patterns", true, [](void *ud) { static_cast<AboutApp *>(ud)->openPattern(); },
                             this);
    lv_obj_set_width(b, lv_pct(100));

    c = section("Panel knobs");
    Ui::labelWrap(c,
                  "Red and blue swapped: toggle BGR (LCD_BGR). Black looks white: toggle Invert (LCD_INVERT). "
                  "Colours speckled everywhere: toggle Byte swap (LV_COLOR_16_SWAP with draw16bitBeRGBBitmap "
                  "vs draw16bitRGBBitmap). Changes apply at once and are saved; to bake them in, set the macro "
                  "in board_pins.h.",
                  Theme::small());
    Ui::toggleRow(c, "Invert (LCD_INVERT)", Display::invert(),
                  [](void *, int on) {
                    Display::setInvert(on != 0);
                    Settings::update([on](SysSettings &s) { s.inv = on != 0; });
                  },
                  nullptr);
    Ui::toggleRow(c, "BGR order (LCD_BGR)", Display::bgr(),
                  [](void *, int on) {
                    Display::setBGR(on != 0);
                    Settings::update([on](SysSettings &s) { s.bgr = on != 0; });
                  },
                  nullptr);
    Ui::toggleRow(c, "Byte swap (16_SWAP)", Display::byteSwap(),
                  [](void *, int on) {
                    Display::setByteSwap(on != 0);
                    Settings::update([on](SysSettings &s) { s.swap = on != 0; });
                  },
                  nullptr);
    Ui::label(c, "Init sequence (LCD_INIT_VARIANT)", Theme::small());
    char opts[96];
    size_t n = 0;
    opts[0] = 0;
    for (int i = 0; i < LCD_INIT_VARIANT_COUNT; ++i)
      n += (size_t)snprintf(opts + n, sizeof(opts) - n, "%s%s", i ? "\n" : "", Display::initVariantName((uint8_t)i));
    lv_obj_t *dd = Ui::dropdown(c, opts, Display::initVariant(),
                                [](void *, int i) {
                                  Settings::update([i](SysSettings &s) { s.lcdVar = (uint8_t)i; });
                                  Toast::info("Saved - applies after a restart");
                                },
                                nullptr);
    lv_obj_set_width(dd, lv_pct(100));
    b = Ui::button(c, LV_SYMBOL_REFRESH " Restart now", false,
                   [](void *) {
                     Ui::confirm("Restart?", "The device restarts with the saved panel settings.", "Restart",
                                 [](void *) { esp_restart(); }, nullptr);
                   },
                   nullptr);
    lv_obj_set_width(b, lv_pct(100));
  }

  void screenLive() {
    if (!fpsLbl_) return;
    lv_label_set_text_fmt(fpsLbl_, "%lu FPS  \xE2\x80\xA2  flush %.1f ms (max %.1f ms)  \xE2\x80\xA2  %lu frames",
                          (unsigned long)Display::fps(), Display::lastFlushUs() / 1000.0,
                          Display::maxFlushUs() / 1000.0, (unsigned long)Display::frameCount());
  }

  void openPattern() {
    if (pattern_) return;
    patternIdx_ = 0;
    pattern_ = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(pattern_);
    lv_obj_set_size(pattern_, 320, 480);
    lv_obj_add_flag(pattern_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(pattern_, LV_OBJ_FLAG_SCROLLABLE);
    KIT_EVENT(pattern_, AboutApp, onPatternDraw, LV_EVENT_DRAW_MAIN);
    KIT_EVENT(pattern_, AboutApp, onPatternTap, LV_EVENT_CLICKED);
    patternCap_ = lv_label_create(pattern_);
    lv_obj_set_style_bg_color(patternCap_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(patternCap_, LV_OPA_70, 0);
    lv_obj_set_style_text_color(patternCap_, lv_color_white(), 0);
    lv_obj_set_style_pad_all(patternCap_, 6, 0);
    lv_obj_set_style_radius(patternCap_, 6, 0);
    lv_obj_align(patternCap_, LV_ALIGN_BOTTOM_MID, 0, -40);
    patternCaption();
  }

  void patternCaption() {
    lv_label_set_text_fmt(patternCap_, "%d/%d %s - tap for next", patternIdx_ + 1, kPatterns,
                          kPatternNames[patternIdx_]);
  }

  void onPatternTap(lv_event_t *) {
    if (++patternIdx_ >= kPatterns) {
      lv_async_call(asyncClosePattern, this);
      return;
    }
    patternCaption();
    lv_obj_invalidate(pattern_);
  }

  static void asyncClosePattern(void *ud) { static_cast<AboutApp *>(ud)->closePattern(); }
  static void asyncCloseDigitizer(void *ud) { static_cast<AboutApp *>(ud)->closeDigitizer(); }

  void closePattern() {
    if (!pattern_) return;
    lv_async_call_cancel(asyncClosePattern, this);
    lv_obj_del(pattern_);
    pattern_ = patternCap_ = nullptr;
  }

  static void fill(lv_draw_ctx_t *dc, lv_coord_t x1, lv_coord_t y1, lv_coord_t x2, lv_coord_t y2, lv_color_t c) {
    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    rd.bg_color = c;
    rd.bg_opa = LV_OPA_COVER;
    lv_area_t a{x1, y1, x2, y2};
    lv_draw_rect(dc, &rd, &a);
  }

  void onPatternDraw(lv_event_t *e) {
    lv_draw_ctx_t *dc = lv_event_get_draw_ctx(e);
    switch (patternIdx_) {
    case 0: {
      static const uint32_t kBars[8] = {0xFFFFFF, 0xFFFF00, 0x00FFFF, 0x00FF00, 0xFF00FF, 0xFF0000, 0x0000FF, 0x000000};
      for (int i = 0; i < 8; ++i)
        fill(dc, (lv_coord_t)(i * 40), 0, (lv_coord_t)(i * 40 + 39), 479, lv_color_hex(kBars[i]));
      break;
    }
    case 1: {
      static const uint32_t kRamp[4] = {0xFF0000, 0x00FF00, 0x0000FF, 0xFFFFFF};
      for (int i = 0; i < 4; ++i) {
        lv_draw_rect_dsc_t rd;
        lv_draw_rect_dsc_init(&rd);
        rd.bg_opa = LV_OPA_COVER;
        rd.bg_grad.dir = LV_GRAD_DIR_HOR;
        rd.bg_grad.stops_count = 2;
        rd.bg_grad.stops[0].color = lv_color_black();
        rd.bg_grad.stops[0].frac = 0;
        rd.bg_grad.stops[1].color = lv_color_hex(kRamp[i]);
        rd.bg_grad.stops[1].frac = 255;
        lv_area_t a{0, (lv_coord_t)(i * 120), 319, (lv_coord_t)(i * 120 + 119)};
        lv_draw_rect(dc, &rd, &a);
      }
      break;
    }
    case 2: {
      fill(dc, 0, 0, 319, 479, lv_color_black());
      lv_draw_line_dsc_t ld;
      lv_draw_line_dsc_init(&ld);
      ld.width = 1;
      ld.color = lv_color_white();
      for (lv_coord_t x = 0; x < 320; x += 16) {
        lv_point_t a{x, 0}, b{x, 479};
        lv_draw_line(dc, &ld, &a, &b);
      }
      for (lv_coord_t y = 0; y < 480; y += 16) {
        lv_point_t a{0, y}, b{319, y};
        lv_draw_line(dc, &ld, &a, &b);
      }
      // the outermost pixel rows/columns in red: all four must be visible
      fill(dc, 0, 0, 319, 0, lv_color_hex(0xFF0000));
      fill(dc, 0, 479, 319, 479, lv_color_hex(0xFF0000));
      fill(dc, 0, 0, 0, 479, lv_color_hex(0xFF0000));
      fill(dc, 319, 0, 319, 479, lv_color_hex(0xFF0000));
      break;
    }
    case 3: fill(dc, 0, 0, 319, 479, lv_color_white()); break;
    default: fill(dc, 0, 0, 319, 479, lv_color_black()); break;
    }
  }

  // ------------------------------------------------------------ digitizer
  void openDigitizer() {
    if (digi_) return;
    AppManager::setFullscreen(true);
    memset(trailN_, 0, sizeof(trailN_));
    memset(hit_, 0, sizeof(hit_));
    digi_ = lv_obj_create(root_);
    lv_obj_remove_style_all(digi_);
    lv_obj_set_size(digi_, 320, 480);
    lv_obj_set_pos(digi_, 0, 0);
    lv_obj_add_flag(digi_, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_set_style_bg_color(digi_, lv_color_hex(0x0C0E12), 0);
    lv_obj_set_style_bg_opa(digi_, LV_OPA_COVER, 0);
    lv_obj_add_flag(digi_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(digi_, LV_OBJ_FLAG_SCROLLABLE);
    KIT_EVENT(digi_, AboutApp, onDigiDraw, LV_EVENT_DRAW_MAIN);
    digiLbl_ = lv_label_create(digi_);
    lv_obj_set_style_text_color(digiLbl_, lv_color_white(), 0);
    lv_obj_align(digiLbl_, LV_ALIGN_TOP_MID, 0, 40);
    lv_obj_set_style_text_align(digiLbl_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *done =
        Ui::button(digi_, "Done", true, [](void *ud) { lv_async_call(asyncCloseDigitizer, ud); }, this);
    lv_obj_align(done, LV_ALIGN_CENTER, 0, 0);
    lv_obj_move_foreground(digi_);
  }

  void closeDigitizer() { // only while this app is the current one
    if (!digi_) return;
    lv_async_call_cancel(asyncCloseDigitizer, this);
    lv_obj_del(digi_);
    digi_ = digiLbl_ = nullptr;
    AppManager::setFullscreen(false);
  }

  void digitizerSample() {
    if (!digi_) return;
    TouchPoint pts[TouchDriver::kMaxPoints];
    int n = TouchDriver::lastPoints(pts);
    for (int i = 0; i < n && i < 2; ++i) {
      int k = trailN_[i] % kTrail;
      trail_[i][k] = {pts[i].x, pts[i].y};
      ++trailN_[i];
      for (int t = 0; t < kTargets; ++t)
        if (abs(pts[i].x - kTargetPts[t].x) <= 14 && abs(pts[i].y - kTargetPts[t].y) <= 14) hit_[t] = true;
    }
    if (n == 0) {
      lv_label_set_text(digiLbl_, "Touch with one or two fingers.\nReach all 8 edge targets.");
    } else if (n == 1) {
      lv_label_set_text_fmt(digiLbl_, "P1  x %d  y %d", pts[0].x, pts[0].y);
    } else {
      lv_label_set_text_fmt(digiLbl_, "P1  x %d  y %d\nP2  x %d  y %d", pts[0].x, pts[0].y, pts[1].x, pts[1].y);
    }
    if (n || lastDigiN_) lv_obj_invalidate(digi_);
    lastDigiN_ = n;
    cur_[0] = n > 0 ? pts[0] : TouchPoint{-1, -1, 0};
    cur_[1] = n > 1 ? pts[1] : TouchPoint{-1, -1, 0};
  }

  void onDigiDraw(lv_event_t *e) {
    lv_draw_ctx_t *dc = lv_event_get_draw_ctx(e);
    const Palette &p = Theme::pal();
    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    rd.radius = LV_RADIUS_CIRCLE;
    rd.bg_opa = LV_OPA_TRANSP;
    rd.border_width = 2;
    for (int t = 0; t < kTargets; ++t) {
      rd.border_color = hit_[t] ? p.success : lv_color_hex(0x808890);
      rd.bg_color = p.success;
      rd.bg_opa = hit_[t] ? LV_OPA_50 : LV_OPA_TRANSP;
      lv_area_t a{(lv_coord_t)(kTargetPts[t].x - 10), (lv_coord_t)(kTargetPts[t].y - 10),
                  (lv_coord_t)(kTargetPts[t].x + 10), (lv_coord_t)(kTargetPts[t].y + 10)};
      lv_draw_rect(dc, &rd, &a);
    }
    static const uint32_t kCol[2] = {0xF28A30, 0x40B0F0};
    lv_draw_line_dsc_t ld;
    lv_draw_line_dsc_init(&ld);
    ld.width = 3;
    ld.round_start = 1;
    ld.round_end = 1;
    for (int i = 0; i < 2; ++i) {
      ld.color = lv_color_hex(kCol[i]);
      int n = trailN_[i] < kTrail ? trailN_[i] : kTrail;
      int start = trailN_[i] - n;
      for (int k = 1; k < n; ++k) {
        lv_point_t a = trail_[i][(start + k - 1) % kTrail], b = trail_[i][(start + k) % kTrail];
        if (abs(a.x - b.x) > 80 || abs(a.y - b.y) > 80) continue; // finger lifted between samples
        lv_draw_line(dc, &ld, &a, &b);
      }
      if (cur_[i].x >= 0) {
        lv_draw_line_dsc_t cl;
        lv_draw_line_dsc_init(&cl);
        cl.color = lv_color_hex(kCol[i]);
        cl.width = 1;
        cl.opa = LV_OPA_60;
        lv_point_t h1{0, cur_[i].y}, h2{319, cur_[i].y}, v1{cur_[i].x, 0}, v2{cur_[i].x, 479};
        lv_draw_line(dc, &cl, &h1, &h2);
        lv_draw_line(dc, &cl, &v1, &v2);
        lv_draw_rect_dsc_t dd;
        lv_draw_rect_dsc_init(&dd);
        dd.radius = LV_RADIUS_CIRCLE;
        dd.bg_color = lv_color_hex(kCol[i]);
        dd.bg_opa = LV_OPA_COVER;
        lv_area_t a{(lv_coord_t)(cur_[i].x - 14), (lv_coord_t)(cur_[i].y - 14), (lv_coord_t)(cur_[i].x + 14),
                    (lv_coord_t)(cur_[i].y + 14)};
        lv_draw_rect(dc, &dd, &a);
      }
    }
  }

  // ------------------------------------------------------------ Help
  lv_obj_t *demo(const char *title, const char *text) {
    lv_obj_t *c = Ui::card(body_);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(c, 12, 0);
    lv_obj_t *phone = lv_obj_create(c);
    lv_obj_remove_style_all(phone);
    lv_obj_set_size(phone, 64, 96);
    lv_obj_set_style_radius(phone, 10, 0);
    lv_obj_set_style_border_width(phone, 2, 0);
    lv_obj_set_style_border_color(phone, Theme::pal().muted, 0);
    lv_obj_set_style_bg_color(phone, Theme::pal().bg, 0);
    lv_obj_set_style_bg_opa(phone, LV_OPA_COVER, 0);
    lv_obj_clear_flag(phone, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *bar = lv_obj_create(phone); // home bar
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, 24, 3);
    lv_obj_set_style_radius(bar, 2, 0);
    lv_obj_set_style_bg_color(bar, Theme::pal().muted, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, -4);
    lv_obj_t *col = Ui::plain(c);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 4, 0);
    Ui::label(col, title, Theme::title());
    Ui::labelWrap(col, text, Theme::small());
    // the finger
    lv_obj_t *dot = lv_obj_create(phone);
    lv_obj_remove_style_all(dot);
    lv_obj_set_size(dot, 14, 14);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot, Theme::pal().accent, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_add_flag(dot, LV_OBJ_FLAG_IGNORE_LAYOUT);
    return dot;
  }

  static void animXY(lv_obj_t *dot, lv_anim_exec_xcb_t cb, int32_t from, int32_t to, uint32_t ms, uint32_t delay) {
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, dot);
    lv_anim_set_exec_cb(&a, cb);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_time(&a, ms);
    lv_anim_set_delay(&a, delay);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_repeat_delay(&a, 700);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_start(&a);
  }
  static void setX(void *o, int32_t v) { lv_obj_set_x(static_cast<lv_obj_t *>(o), (lv_coord_t)v); }
  static void setY(void *o, int32_t v) { lv_obj_set_y(static_cast<lv_obj_t *>(o), (lv_coord_t)v); }
  static void setOpa(void *o, int32_t v) { lv_obj_set_style_opa(static_cast<lv_obj_t *>(o), (lv_opa_t)v, 0); }

  void buildHelp() {
    Ui::sectionTitle(body_, "Gestures");
    lv_obj_t *d = demo("Home", "Tap the bar at the bottom to go to the home screen.");
    lv_obj_set_pos(d, 23, 76);
    animXY(d, setOpa, 0, 255, 500, 0);

    d = demo("Back", "Swipe right from the left edge, or swipe left along the home bar.");
    lv_obj_set_pos(d, 0, 40);
    animXY(d, setX, 0, 40, 700, 0);

    d = demo("Control Center", "Pull down from the status bar for toggles, sliders and notifications.");
    lv_obj_set_pos(d, 40, 2);
    animXY(d, setY, 2, 56, 700, 0);

    d = demo("Recents", "Swipe up from the home bar, or long-press it, to switch between open apps.");
    lv_obj_set_pos(d, 23, 76);
    animXY(d, setY, 76, 24, 700, 0);

    Ui::sectionTitle(body_, "Tips");
    lv_obj_t *c = Ui::card(body_);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    Ui::labelWrap(c,
                  "\xE2\x80\xA2 Long-press a launcher tile to learn what the app does.\n"
                  "\xE2\x80\xA2 Messages, Mail and calls reach other PocketlumeOS devices nearby over ESP-NOW, no "
                  "router needed.\n"
                  "\xE2\x80\xA2 Put music (WAV), photos and books on a FAT32 SD card in /music, /photos and /books.\n"
                  "\xE2\x80\xA2 Wrong colours or touch? The Screen and Hardware tabs fix both without rebuilding.",
                  Theme::small());

    Ui::sectionTitle(body_, "Internet calls (Linphone)");
    c = Ui::card(body_);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    Ui::labelWrap(c,
                  "1. Create a free SIP account at subscribe.linphone.org (or in the Linphone app on a phone or "
                  "computer).\n"
                  "2. Phone > Internet > " LV_SYMBOL_SETTINGS ": server sip.linphone.org, your username and password, "
                  "then Save. The status line turns green when registered.\n"
                  "3. In Linphone on the other side open Settings > Calls and set Media encryption to None "
                  "(this device speaks plain G.711 audio, not SRTP or ZRTP).\n"
                  "4. Type a username (alice) or a full address (alice@sip.linphone.org) and tap " LV_SYMBOL_CALL
                  ". Add SIP addresses to contacts for one-tap calls.\n"
                  "\xE2\x80\xA2 Needs Wi-Fi. The password stays on this device and is never shown.",
                  Theme::small());
  }

  // ------------------------------------------------------------ timer
  void tick() {
    digitizerSample();
    ++ticks_;
    if (tab_ == TabHardware) rawDump();
    if (tab_ == TabHardware && micOn_ && micBar_) {
      uint8_t lv = AudioService::inputLevel();
      lv_bar_set_value(micBar_, lv, LV_ANIM_OFF);
      lv_label_set_text_fmt(micLbl_, "Level %u%%", (unsigned)lv);
    }
    if (ticks_ % 10 != 1) return; // the rest once per second
    switch (tab_) {
    case TabInfo: liveTelemetry(); break;
    case TabHardware: hardwareLive(); break;
    case TabScreen: screenLive(); break;
    default: break;
    }
  }

  // state
  int tab_ = TabInfo;
  uint32_t ticks_ = 0;
  lv_timer_t *timer_ = nullptr;
  lv_obj_t *root_ = nullptr, *body_ = nullptr;
  lv_obj_t *tele_[TCount] = {};
  lv_obj_t *i2cLbl_ = nullptr, *touchLbl_ = nullptr, *dumpLbl_ = nullptr, *micBar_ = nullptr, *micLbl_ = nullptr,
           *sdLbl_ = nullptr, *batLbl_ = nullptr, *fpsLbl_ = nullptr;
  bool dumpLive_ = false, micOn_ = false;
  Ctx toneCtx_[4], ledCtx_[3];
  lv_obj_t *pattern_ = nullptr, *patternCap_ = nullptr;
  int patternIdx_ = 0;
  lv_obj_t *digi_ = nullptr, *digiLbl_ = nullptr;
  lv_point_t trail_[2][kTrail];
  int trailN_[2] = {0, 0};
  bool hit_[kTargets] = {};
  TouchPoint cur_[2] = {{-1, -1, 0}, {-1, -1, 0}};
  int lastDigiN_ = 0;
};
} // namespace

AppBase *createAboutApp() { return new (std::nothrow) AboutApp(); }
