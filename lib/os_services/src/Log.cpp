#include "Log.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

namespace {
constexpr int kLines = 40;
constexpr int kLen = 96;
char (*s_ring)[kLen] = nullptr;
int s_head = 0;
int s_count = 0;
SemaphoreHandle_t s_mutex = nullptr;
} // namespace

namespace Log {
void begin() {
  if (!s_mutex) s_mutex = xSemaphoreCreateMutex();
  if (!s_ring) {
    s_ring = static_cast<char (*)[kLen]>(
        heap_caps_calloc(kLines, kLen, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  }
}

void printf(const char *fmt, ...) {
  char buf[kLen];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  Serial.printf("[%lu] %s\n", (unsigned long)millis(), buf);
  if (s_ring && s_mutex && xSemaphoreTake(s_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
    strncpy(s_ring[s_head], buf, kLen - 1);
    s_ring[s_head][kLen - 1] = 0;
    s_head = (s_head + 1) % kLines;
    if (s_count < kLines) ++s_count;
    xSemaphoreGive(s_mutex);
  }
}

int lineCount() { return s_ring ? s_count : 0; }

bool line(int idx, char *out, size_t cap) {
  if (!s_ring || idx < 0 || idx >= s_count || !s_mutex) return false;
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  int i = (s_head - 1 - idx + kLines) % kLines;
  strncpy(out, s_ring[i], cap - 1);
  out[cap - 1] = 0;
  xSemaphoreGive(s_mutex);
  return true;
}
} // namespace Log
