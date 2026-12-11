#include "SdCard.h"

#include "board_pins.h"

#include <Arduino.h>
#if BOARD_SD_MODE == SD_MODE_SPI
#include <SD.h>
#include <SPI.h>
#else
#include <SD_MMC.h>
#endif

namespace {
bool s_mounted = false;
bool s_oneBit = false;
#if BOARD_SD_MODE == SD_MODE_SPI
SPIClass s_sdSpi(HSPI);
#endif
} // namespace

namespace SdCard {

bool mount() {
#if BOARD_SD_MODE == SD_MODE_SPI
  s_sdSpi.begin(SD_SPI_SCK, SD_SPI_MISO, SD_SPI_MOSI, SD_SPI_CS);
  if (SD.begin(SD_SPI_CS, s_sdSpi, 20000000, "/sd")) {
    s_mounted = (SD.cardType() != CARD_NONE);
    if (!s_mounted) SD.end();
  } else {
    s_mounted = false;
  }
  s_oneBit = true;
  if (s_mounted) log_i("sd: mounted (SPI CS=%d), %llu MB", SD_SPI_CS, SD.cardSize() >> 20);
  else log_w("sd: no card (SPI)");
  return s_mounted;
#elif BOARD_SD_MODE == SD_MODE_MMC_1BIT
  if (SD_MMC.setPins(SD_CLK, SD_CMD, SD_D0) && SD_MMC.begin("/sd", true, false)) {
    s_mounted = true;
    s_oneBit = true;
  }
  if (s_mounted && SD_MMC.cardType() == CARD_NONE) {
    SD_MMC.end();
    s_mounted = false;
  }
  if (s_mounted) log_i("sd: mounted (1-bit), %llu MB", SD_MMC.cardSize() >> 20);
  else log_w("sd: no card");
  return s_mounted;
#else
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
#endif
}

void unmount() {
#if BOARD_SD_MODE == SD_MODE_SPI
  if (s_mounted) SD.end();
#else
  if (s_mounted) SD_MMC.end();
#endif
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
#if BOARD_SD_MODE == SD_MODE_SPI
  sdcard_type_t ct = SD.cardType();
#else
  sdcard_type_t ct = SD_MMC.cardType();
#endif
  switch (ct) {
  case CARD_MMC: return "MMC";
  case CARD_SD: return "SDSC";
  case CARD_SDHC: return "SDHC/SDXC";
  default: return "unknown";
  }
}

uint64_t cardSize() {
  if (!s_mounted) return 0;
#if BOARD_SD_MODE == SD_MODE_SPI
  return SD.cardSize();
#else
  return SD_MMC.cardSize();
#endif
}

uint64_t totalBytes() {
  if (!s_mounted) return 0;
#if BOARD_SD_MODE == SD_MODE_SPI
  return SD.totalBytes();
#else
  return SD_MMC.totalBytes();
#endif
}

uint64_t usedBytes() {
  if (!s_mounted) return 0;
#if BOARD_SD_MODE == SD_MODE_SPI
  return SD.usedBytes();
#else
  return SD_MMC.usedBytes();
#endif
}

} // namespace SdCard
