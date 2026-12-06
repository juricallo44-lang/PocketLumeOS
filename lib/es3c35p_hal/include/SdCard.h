// SdCard — SD_MMC 4-bit (CLK 5, CMD 4, D0-D3 6/7/2/3) with 1-bit fallback.
// Never formats the card.
#pragma once
#include <stdint.h>

namespace SdCard {
bool mount();
void unmount();
bool remount();
bool mounted();
bool oneBitMode();
const char *typeName();
uint64_t cardSize();
uint64_t totalBytes();
uint64_t usedBytes();
} // namespace SdCard
