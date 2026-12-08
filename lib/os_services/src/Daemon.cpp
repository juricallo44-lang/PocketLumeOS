#include "Daemon.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <time.h>

#include "AudioService.h"
#include "Battery.h"
#include "Buttons.h"
#include "Display.h"
#include "EventBus.h"
#include "LedService.h"
#include "Log.h"
#include "Power.h"
#include "Settings.h"
#include "Stores.h"
#include "SystemState.h"
#include "TimeService.h"
#include "board_pins.h"

namespace {
volatile bool s_locked = true;
volatile uint32_t s_uiBeat = 0;
volatile uint32_t s_uiStallMax = 0;
volatile uint32_t s_minInternal = UINT32_MAX;
volatile uint32_t s_lastHeapLog = 0;

constexpr uint32_t kInternalFloor = 60 * 1024;
constexpr uint32_t kDimLeadMs = 10000;

const SoundId kAlarmTones[4] = {SoundId::Alarm, SoundId::AlarmSoft, SoundId::AlarmBeep, SoundId::AlarmBell};

void startAlarmFeedback(uint8_t tone) {
  AudioService::loopSequence(kAlarmTones[tone & 3]);
  LedService::set(LedService::Layer::Alarm, LedService::Effect::Strobe, 255, 160, 40, 600);
}

// ---------------------------------------------------------------- alarms
int s_lastAlarmMinute = -1;

void checkAlarms(const struct tm &lt, time_t now) {
  int minuteKey = lt.tm_yday * 1440 + lt.tm_hour * 60 + lt.tm_min;
  Alarm items[AlarmStore::kMax];
  int n = AlarmStore::list(items);
  uint8_t dayBit = (uint8_t)(1u << ((lt.tm_wday + 6) % 7)); // bit0 = Monday
  for (int i = 0; i < n; ++i) {
    const Alarm &a = items[i];
    bool fire = false;
    time_t sn = AlarmStore::snoozeUntil(i);
    if (sn && now >= sn) {
      fire = true;
    } else if (a.enabled && minuteKey != s_lastAlarmMinute && a.hour == lt.tm_hour && a.minute == lt.tm_min &&
               (a.days == 0 || (a.days & dayBit))) {
      fire = true;
    }
    if (!fire) continue;
    if (sn) AlarmStore::dismiss(i); // clears the snooze; the UI re-snoozes if asked
    UiEvent ev;
    ev.type = EventType::AlarmFire;
    ev.i0 = i;
    ev.payload = EventBus::dupString(a.label[0] ? a.label : "Alarm");
    EventBus::postUi(ev, 50);
    startAlarmFeedback(a.tone);
  }
  s_lastAlarmMinute = minuteKey;
}

// ---------------------------------------------------------------- reminders / timer / water
void checkReminders(time_t now) {
  Reminder due[4];
  int n = ReminderStore::collectDue(now, due, 4);
  for (int i = 0; i < n; ++i) {
    UiEvent ev;
    ev.type = EventType::ReminderFire;
    ev.i0 = (int32_t)due[i].id;
    ev.payload = EventBus::dupString(due[i].title);
    EventBus::postUi(ev, 50);
    SystemState::update([](SystemStateData &d) { ++d.firedReminders; });
  }
  if (n) {
    AudioService::playSequence(SoundId::Notification);
    LedService::notifyBlink(80, 160, 255, 3);
  }
}

void checkTimer() {
  bool running = CountdownTimer::running();
  SystemState::update([running](SystemStateData &d) { d.timerRunning = running; });
  if (!CountdownTimer::pollFinished()) return;
  EventBus::postUi(EventType::TimerDone);
  startAlarmFeedback(2);
}

time_t s_lastWater = 0;
void checkWater(const struct tm &lt, time_t now) {
  if (!Settings::get().waterRemind) return;
  if (lt.tm_hour < 9 || lt.tm_hour >= 21) return;
  if (s_lastWater == 0) s_lastWater = now;
  if (now - s_lastWater < 2 * 3600) return;
  s_lastWater = now;
  if (WaterLog::today() >= WaterLog::goal()) return;
  EventBus::postUi(EventType::WaterRemind);
  AudioService::playSequence(SoundId::Notification);
  LedService::notifyBlink(40, 140, 255, 2);
}

int64_t s_lastDay = -1;
void checkMidnight(time_t now) {
  int64_t day = TimeService::daysSinceEpochLocal(now);
  if (s_lastDay >= 0 && day != s_lastDay) {
    WaterLog::rollover();
    s_lastWater = 0;
    EventBus::postUi(EventType::Midnight);
  }
  s_lastDay = day;
}

// ---------------------------------------------------------------- auto-lock
bool s_dimPosted = false;
bool s_lockPosted = false;
uint32_t s_lastTouchSeen = 0;

void checkAutolock(uint32_t nowMs) {
  uint32_t lt = Display::lastTouchMs();
  if (lt == 0) {
    Display::noteActivity();
    lt = Display::lastTouchMs();
  }
  if (lt != s_lastTouchSeen || Display::touchPressed()) {
    s_lastTouchSeen = lt;
    s_dimPosted = false;
    s_lockPosted = false;
    if (Display::touchPressed()) return;
  }
  uint16_t secs = Settings::get().autolock;
  if (secs == 0 || Power::awakeRequested() || Display::screenOff()) return;
  if (nowMs < lt) return;
  uint32_t limit = (uint32_t)secs * 1000u;
  uint32_t idle = nowMs - lt;
  if (s_locked) limit = limit < 15000 ? limit : 15000; // the lock screen sleeps sooner
  uint32_t lead = limit <= 15000 ? 3000 : kDimLeadMs;
  if (!s_dimPosted && idle + lead >= limit) {
    s_dimPosted = true;
    EventBus::postUi(EventType::AutolockDim);
  }
  if (!s_lockPosted && idle >= limit) {
    s_lockPosted = true;
    EventBus::postUi(EventType::AutolockLock);
  }
}

// ---------------------------------------------------------------- battery
uint8_t s_lowWarned = 100;
uint32_t s_lastBattLog = 0;
void sampleBattery() {
  // The speaker (up to 1.5 W) makes the voltage sag far more than the
  // gauge's load model expects: hold the percentage while it plays.
  AudioPlayState as = AudioService::state();
  Battery::sample(as == AudioPlayState::Playing || as == AudioPlayState::InCall);
  uint8_t pct = Battery::percent();
  uint16_t mv = Battery::millivolts();
  bool usb = Battery::usbPowered();
  SystemState::update([&](SystemStateData &d) {
    d.batteryPct = pct;
    d.batteryMv = mv;
    d.usbPower = usb;
  });
  uint32_t now = millis();
  if (s_lastBattLog == 0 || now - s_lastBattLog >= 60000) {
    // For calibrating the gauge's load model against a real discharge
    s_lastBattLog = now ? now : 1;
    Log::printf("batt: %u mV, rest %u mV, %u%%, %s, backlight %u%%\n", (unsigned)mv,
                (unsigned)Battery::restMillivolts(), (unsigned)pct,
                usb ? (Battery::usbHost() ? "usb host" : "charger") : "battery", (unsigned)Display::backlight());
  }
  if (usb) {
    s_lowWarned = 100;
    LedService::clear(LedService::Layer::Charging);
    return;
  }
  if (pct <= 5 && s_lowWarned > 5) {
    s_lowWarned = 5;
    EventBus::toast(ToastKind::Error, "Battery critical: 5%");
    LedService::set(LedService::Layer::Charging, LedService::Effect::Pulse, 255, 0, 0, 3000);
  } else if (pct <= 15 && s_lowWarned > 15) {
    s_lowWarned = 15;
    EventBus::toast(ToastKind::Warning, "Battery low: 15%");
  }
}

void heapLog(uint32_t nowMs) {
  uint32_t internal = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  uint32_t minInternal = (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  uint32_t psram = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  uint32_t largest = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  s_minInternal = minInternal;
  s_lastHeapLog = nowMs;
  Log::printf("heap: int %lu (min %lu, blk %lu) psram %lu ui-stall %lu ms\n", (unsigned long)internal,
              (unsigned long)minInternal, (unsigned long)largest, (unsigned long)psram, (unsigned long)s_uiStallMax);
  if (internal < kInternalFloor) Log::printf("heap: WARNING internal RAM below 60 KB floor\n");
}

// Recovery for a dark panel: 3 BOOT presses within kVariantWindowMs of power-on
// step to the next LCD init sequence and restart. Works without a picture.
constexpr uint32_t kVariantWindowMs = 6000;
constexpr int kVariantPresses = 3;
int s_bootPresses = 0;

void countBootPress(uint32_t nowMs) {
  if (nowMs > kVariantWindowMs || ++s_bootPresses < kVariantPresses) return;
  uint8_t next = 0;
  Settings::update([&next](SysSettings &s) {
    s.lcdVar = (uint8_t)((s.lcdVar + 1) % LCD_INIT_VARIANT_COUNT);
    next = s.lcdVar;
  });
  Log::printf("display: BOOT x%d - switching to init sequence %u, restarting\n", kVariantPresses, (unsigned)next);
  Display::setBacklight(0);
  vTaskDelay(pdMS_TO_TICKS(200));
  esp_restart();
}
} // namespace

namespace Daemon {

void task(void *) {
  Buttons::begin();
  uint32_t lastBattery = 0, lastSecond = 0, lastHeap = 0;
  sampleBattery();
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(50));
    uint32_t nowMs = millis();
    switch (Buttons::poll(nowMs)) {
    case Buttons::Event::Short:
      countBootPress(nowMs);
      EventBus::postUi(EventType::ButtonHome);
      break;
    case Buttons::Event::Long: EventBus::postUi(EventType::ButtonLock); break;
    case Buttons::Event::None: break;
    }
    uint32_t beat = s_uiBeat;
    if (beat && nowMs - beat > s_uiStallMax && nowMs - beat < 600000) s_uiStallMax = nowMs - beat;
    if (nowMs - lastBattery >= 5000) {
      lastBattery = nowMs;
      sampleBattery();
    }
    if (nowMs - lastSecond >= 250) {
      lastSecond = nowMs;
      checkAutolock(nowMs);
      checkTimer();
      if (TimeService::valid()) {
        time_t now = TimeService::now();
        struct tm lt;
        TimeService::localFrom(now, lt);
        checkAlarms(lt, now);
        checkReminders(now);
        checkWater(lt, now);
        checkMidnight(now);
      }
    }
    if (nowMs - lastHeap >= 60000 || lastHeap == 0) {
      lastHeap = nowMs;
      heapLog(nowMs);
    }
  }
}

void setLocked(bool locked) { s_locked = locked; }
bool locked() { return s_locked; }
void setUiHeartbeat() { s_uiBeat = millis(); }
uint32_t uiStallMaxMs() { return s_uiStallMax; }
uint32_t minInternalFree() { return s_minInternal; }
uint32_t lastHeapLogMs() { return s_lastHeapLog; }

} // namespace Daemon
