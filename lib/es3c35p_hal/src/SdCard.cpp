#include "SdCard.h"

#include <Arduino.h>
#include <SD_MMC.h>

#include "board_pins.h"

namespace {
bool s_mounted = false;
bool s_oneBit = false;
} // namespace

namespace SdCard {

bool mount() {
  if (SD_MMC.setPins(SD_CLK, SD_CMD, SD_D0, SD_D1, SD_D2, SD_D3) && SD_MMC.begin("/sd", false, false)) {
    s_mounted = true;
    s_oneBit = false;
  } else {
    SD_MMC.end();
    if (SD_MMC.setPins(SD_CLK, SD_CMD, SD_D0) && SD_MMC.begin("/sd", true, false)) {
      s_mounted = true;
      s_oneBit = true;
    }
  }
  if (s_mounted && SD_MMC.cardType() == CARD_NONE) {
    SD_MMC.end();
    s_mounted = false;
  }
  if (s_mounted) log_i("sd: mounted (%s), %llu MB", s_oneBit ? "1-bit" : "4-bit", SD_MMC.cardSize() >> 20);
  else log_w("sd: no card");
  return s_mounted;
}

void unmount() {
  if (s_mounted) SD_MMC.end();
  s_mounted = false;
  s_oneBit = false;
}

bool remount() {
  unmount();
  return mount();
}

bool mounted() { return s_mounted; }
bool oneBitMode() { return s_oneBit; }

const char *typeName() {
  if (!s_mounted) return "none";
  switch (SD_MMC.cardType()) {
  case CARD_MMC: return "MMC";
  case CARD_SD: return "SDSC";
  case CARD_SDHC: return "SDHC/SDXC";
  default: return "unknown";
  }
}

uint64_t cardSize() { return s_mounted ? SD_MMC.cardSize() : 0; }
uint64_t totalBytes() { return s_mounted ? SD_MMC.totalBytes() : 0; }
uint64_t usedBytes() { return s_mounted ? SD_MMC.usedBytes() : 0; }

} // namespace SdCard
