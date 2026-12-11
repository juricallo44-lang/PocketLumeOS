// PocketlumeOS — boot sequence (§3) and task creation (§4.1). Everything after
// setup() runs in the FreeRTOS tasks; loop() deletes itself.
#include <Arduino.h>
#include <driver/rtc_io.h>
#include <esp_chip_info.h>
#include <esp_flash.h>
#include <esp_sleep.h>
#include <lvgl.h>

#include "AppRegistry.h"
#include "pl_version.h"
#include "AudioHal.h"
#include "AudioService.h"
#include "Battery.h"
#include "Buttons.h"
#include "CameraLink.h"
#include "ChatService.h"
#include "Daemon.h"
#include "Display.h"
#include "Es8311.h"
#include "EventBus.h"
#include "FsJobs.h"
#include "I2CBus.h"
#include "LedHal.h"
#include "LedService.h"
#include "Log.h"
#include "MessageStores.h"
#include "NetService.h"
#include "Notifications.h"
#include "Settings.h"
#include "Shell.h"
#include "SipService.h"
#include "Storage.h"
#include "Stores.h"
#include "SystemState.h"
#include "TimeService.h"
#include "TouchDriver.h"
#include "board_pins.h"
#include "os_logic/touchcal.h"

namespace {
TaskHandle_t s_tasks[8] = {nullptr};
Shell::Config s_shellCfg;

void logChip() {
  esp_chip_info_t ci;
  esp_chip_info(&ci);
  uint32_t flash = 0;
  esp_flash_get_size(nullptr, &flash);
  Log::printf("boot: PocketlumeOS %s\n", PL_VERSION);
  Log::printf("boot: %s rev %u.%u, %d cores, flash %lu MB, PSRAM %lu KB\n", ESP.getChipModel(),
              (unsigned)(ci.revision / 100), (unsigned)(ci.revision % 100), ci.cores, (unsigned long)(flash >> 20),
              (unsigned long)(ESP.getPsramSize() >> 10));
  Log::printf("boot: heap internal %lu KB free, PSRAM %lu KB free\n",
              (unsigned long)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >> 10),
              (unsigned long)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) >> 10));
}

void scanI2c() {
  uint8_t found[16];
  int n = I2CBus::scan(found, 16);
  bool codec = false, touch = false;
  for (int i = 0; i < n; ++i) {
    Log::printf("i2c: device at 0x%02X\n", found[i]);
    if (found[i] == 0x18) codec = true;
    if (found[i] == TOUCH_ADDR_PRIMARY || found[i] == TOUCH_ADDR_FALLBACK) touch = true;
  }
  if (!codec) Log::printf("i2c: ES8311 (0x18) missing - audio disabled\n");
  if (!touch) Log::printf("i2c: touch controller (0x55/0x38) missing\n");
}

void spawn(int slot, TaskFunction_t fn, const char *name, uint32_t stack, UBaseType_t prio, BaseType_t core,
           void *arg = nullptr, bool psramStack = false) {
  BaseType_t rc = psramStack ? xTaskCreatePinnedToCoreWithCaps(fn, name, stack, arg, prio, &s_tasks[slot], core,
                                                               MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
                             : xTaskCreatePinnedToCore(fn, name, stack, arg, prio, &s_tasks[slot], core);
  if (rc != pdPASS) Log::printf("boot: failed to start task %s\n", name);
}
} // namespace

void setup() {
  // Release RTC hold on BOOT button if waking from true deep sleep
  rtc_gpio_deinit(GPIO_NUM_0);
  pinMode(BOOT_BTN, INPUT_PULLUP);
  if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT0) {
    uint32_t w0 = millis();
    while (digitalRead(BOOT_BTN) == LOW && millis() - w0 < 2000) delay(10);
  }
  // 1. amp muted, LED off, backlight off
  AudioHal::ampMuteEarly();
  pinMode(LCD_BL, OUTPUT);
  digitalWrite(LCD_BL, LOW);
  // 2. serial (bounded wait for USB CDC)
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 1500) delay(10);
  Log::begin();
  // 3. PSRAM check + chip log
  logChip();
  bool psramOk = psramFound() && ESP.getPsramSize() >= 4u * 1024u * 1024u;
  // Route general malloc/new >= 128 B to 8 MB PSRAM so internal RAM stays large
  // and unfragmented for Wi-Fi, BLE, DMA, and mbedTLS HTTPS handshakes.
  if (psramOk) heap_caps_malloc_extmem_enable(128);
  // NVS settings are needed before the panel/touch init (variant, inversion, touch map)
  Settings::begin();
  SysSettings set = Settings::get();
  // 4. I2C, touch reset, bus scan
  I2CBus::begin(I2C_SDA, I2C_SCL, I2C_HZ);
  TouchDriver::resetPulse();
  scanI2c();
  TouchDriver::begin(set.tmap);
  TouchDriver::setTransform(set.tswap, set.tinvx, set.tinvy);
  {
    oslogic::TouchCal cal; // Settings > Display > Touch calibration; ignored if it is not sane
    if (Settings::getBlob("touch", "cal", &cal, sizeof(cal)) == sizeof(cal) &&
        oslogic::touchCalPlausible(cal, LCD_WIDTH, LCD_HEIGHT)) {
      const float m[6] = {cal.a, cal.b, cal.c, cal.d, cal.e, cal.f};
      TouchDriver::setCalibration(m);
    }
  }
  // 5. codec muted
  Es8311::begin();
  // 6. panel + LVGL
  Display::backlightBegin();
  Display::Config cfg{set.lcdVar, set.inv, set.bgr, set.swap};
  Display::begin(cfg);
  if (!psramOk) {
    Display::fatal("PSRAM missing", "PocketlumeOS needs the 8 MB OPI PSRAM. Check the board_build.psram_type "
                                    "and memory_type settings in platformio.ini.");
    for (;;) delay(1000);
  }
  Display::lvglBegin();
  LedHal::begin();
  LedHal::setOrder(set.ledOrder);
  Battery::begin();
  Buttons::begin();
  // 7. file systems + first-boot content
  EventBus::begin();
  SystemState::begin();
  if (!Storage::begin()) Log::printf("boot: LittleFS unavailable\n");
  NotificationCenter::begin();
  AlarmStore::begin();
  ReminderStore::begin();
  WaterLog::begin();
  ContactsStore::begin();
  ChatStore::begin();
  MailStore::begin();
  // 8. settings applied: time zone, LED, audio volume
  TimeService::begin(set.tz, set.ntp);
  LedService::begin();
  AudioService::begin(set.vol);
  NetService::begin();
  ChatService::begin();
  CameraLink::begin();
  SipService::begin();
  // 9. tasks (§4.1); the UI task shows the splash, fades in and plays the chime
  s_shellCfg.apps = AppRegistry::table();
  s_shellCfg.appCount = AppRegistry::count();
  spawn(0, Shell::uiTask, "ui", 16 * 1024, 5, 1, &s_shellCfg);
  spawn(1, NetService::task, "net", 10 * 1024, 3, 0);
  spawn(2, AudioService::task, "audio", 10 * 1024, 6, 0); // AEC runs here during SIP calls
  spawn(3, ChatService::task, "chat", 6 * 1024, 4, 0);
  spawn(4, Daemon::task, "daemon", 4 * 1024, 2, 0);
  spawn(5, FsJobs::task, "fsjob", 4 * 1024, 2, 0);
  // SipService spawns its own 8 KB task lazily only when a SIP account is enabled.
  spawn(7, CameraLink::task, "cam", 6 * 1024, 3, 0);
  Log::printf("boot: setup done in %lu ms\n", (unsigned long)millis());
  // 10. the UI task shows the lock screen (or onboarding on first boot)
}

void loop() { vTaskDelete(nullptr); }
