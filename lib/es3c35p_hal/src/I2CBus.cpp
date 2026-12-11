#include "I2CBus.h"

#include <Arduino.h>
#include <Wire.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace {
SemaphoreHandle_t s_mutex = nullptr;
volatile uint32_t s_timeouts = 0;
volatile uint32_t s_errors = 0;
constexpr TickType_t kLockTicks = pdMS_TO_TICKS(5);

struct Guard {
  bool ok;
  Guard() : ok(s_mutex && xSemaphoreTake(s_mutex, kLockTicks) == pdTRUE) {
    if (!ok) s_timeouts = s_timeouts + 1;
  }
  ~Guard() {
    if (ok) xSemaphoreGive(s_mutex);
  }
};
} // namespace

namespace I2CBus {

bool begin(int sda, int scl, uint32_t hz) {
  if (sda < 0 || scl < 0) return false;
  if (!s_mutex) s_mutex = xSemaphoreCreateMutex();
  bool ok = Wire.begin(sda, scl, hz);
  Wire.setTimeOut(20);
  return ok;
}

bool probe(uint8_t addr) {
  Guard g;
  if (!g.ok) return false;
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

bool writeReg(uint8_t addr, uint8_t reg, const uint8_t *data, size_t len) {
  Guard g;
  if (!g.ok) return false;
  Wire.beginTransmission(addr);
  Wire.write(reg);
  if (len) Wire.write(data, len);
  bool ok = Wire.endTransmission() == 0;
  if (!ok) s_errors = s_errors + 1;
  return ok;
}

bool writeReg8(uint8_t addr, uint8_t reg, uint8_t value) { return writeReg(addr, reg, &value, 1); }

bool readRegs(uint8_t addr, uint8_t reg, uint8_t *buf, size_t len) {
  Guard g;
  if (!g.ok) return false;
  Wire.beginTransmission(addr);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) {
    s_errors = s_errors + 1;
    return false;
  }
  size_t got = Wire.requestFrom(addr, len);
  if (got != len) {
    s_errors = s_errors + 1;
    while (Wire.available()) Wire.read();
    return false;
  }
  for (size_t i = 0; i < len; ++i) buf[i] = (uint8_t)Wire.read();
  return true;
}

bool writeReg16(uint8_t addr, uint16_t reg, uint8_t value) {
  Guard g;
  if (!g.ok) return false;
  Wire.beginTransmission(addr);
  Wire.write((uint8_t)(reg >> 8));
  Wire.write((uint8_t)(reg & 0xFF));
  Wire.write(value);
  bool ok = Wire.endTransmission() == 0;
  if (!ok) s_errors = s_errors + 1;
  return ok;
}

bool writeRead(uint8_t addr, const uint8_t *tx, size_t txLen, uint8_t *rx, size_t rxLen) {
  Guard g;
  if (!g.ok) return false;
  Wire.beginTransmission(addr);
  if (txLen) Wire.write(tx, txLen);
  if (Wire.endTransmission(false) != 0) {
    s_errors = s_errors + 1;
    return false;
  }
  size_t got = Wire.requestFrom(addr, rxLen);
  if (got != rxLen) {
    s_errors = s_errors + 1;
    while (Wire.available()) Wire.read();
    return false;
  }
  for (size_t i = 0; i < rxLen; ++i) rx[i] = (uint8_t)Wire.read();
  return true;
}

bool readReg8(uint8_t addr, uint8_t reg, uint8_t &value) { return readRegs(addr, reg, &value, 1); }

bool readRegs16(uint8_t addr, uint16_t reg, uint8_t *buf, size_t len) {
  Guard g;
  if (!g.ok) return false;
  Wire.beginTransmission(addr);
  Wire.write((uint8_t)(reg >> 8));
  Wire.write((uint8_t)(reg & 0xFF));
  if (Wire.endTransmission(false) != 0) {
    s_errors = s_errors + 1;
    return false;
  }
  size_t got = Wire.requestFrom(addr, len);
  if (got != len) {
    s_errors = s_errors + 1;
    while (Wire.available()) Wire.read();
    return false;
  }
  for (size_t i = 0; i < len; ++i) buf[i] = (uint8_t)Wire.read();
  return true;
}

int scan(uint8_t *found, int max) {
  int n = 0;
  for (uint8_t a = 0x08; a <= 0x77 && n < max; ++a) {
    if (probe(a)) found[n++] = a;
  }
  return n;
}

uint32_t timeoutCount() { return s_timeouts; }
uint32_t errorCount() { return s_errors; }

} // namespace I2CBus
