#include "Battery.h"

#include <Arduino.h>
#include <driver/usb_serial_jtag.h>

#include "Display.h"
#include "board_pins.h"
#include "os_logic/battery.h"

namespace {
constexpr int kReads = 32; // ADC reads per sample
constexpr int kKeep = 16;  // the middle ones are averaged: Wi-Fi TX spikes and noise fall away

oslogic::BatteryGauge s_gauge; // daemon task only
// Published copies for other tasks
volatile uint16_t s_mv = 0;
volatile uint16_t s_rest = 0;
volatile uint8_t s_pct = 0;
volatile bool s_ext = false;
volatile bool s_host = false;
bool s_lastHost = false; // daemon task only

// Terminal voltage in mV: trimmed mean of kReads calibrated reads, x2 for the divider
uint16_t measure() {
#if BAT_ADC < 0
  return 4200; // USB-powered / PMIC-managed board without direct ADC divider
#else
  uint16_t v[kReads];
  for (int i = 0; i < kReads; ++i) {
    uint16_t x = (uint16_t)analogReadMilliVolts(BAT_ADC);
    int j = i;
    while (j > 0 && v[j - 1] > x) {
      v[j] = v[j - 1];
      --j;
    }
    v[j] = x;
  }
  uint32_t sum = 0;
  const int from = (kReads - kKeep) / 2;
  for (int i = from; i < from + kKeep; ++i) sum += v[i];
  return (uint16_t)(sum * 2u / kKeep);
#endif
}

void publish() {
  s_rest = s_gauge.restMv();
  s_pct = s_gauge.percent();
  s_ext = s_gauge.external();
}
} // namespace

namespace Battery {

void begin() {
#if BAT_ADC >= 0
  analogReadResolution(12);
  // the first read attaches the pin as an ADC channel; attenuation can only
  // be set on an attached channel (arduino-esp32 3.x)
  (void)analogReadMilliVolts(BAT_ADC);
  analogSetPinAttenuation(BAT_ADC, ADC_11db);
#endif
  sample();
}

void sample(bool hold) {
  uint16_t mv = measure();
  bool host = usb_serial_jtag_is_connected();
  s_mv = mv;
  s_host = host;
  // Hold only while the gauge has a value and the USB host has not come or gone
  bool changed = host != s_lastHost;
  s_lastHost = host;
  if (hold && s_gauge.valid() && !changed) return;
  s_gauge.update(mv, Display::backlight(), host, millis());
  publish();
}

uint16_t millivolts() { return s_mv; }
uint16_t restMillivolts() { return s_rest; }
uint8_t percent() { return s_pct; }
bool usbPowered() { return s_ext; }
bool usbHost() { return s_host; }
uint8_t percentFromMv(uint16_t restMv) { return oslogic::lipoPercent(restMv); }

} // namespace Battery
