// BinApps — user-pinned SD .bin firmwares that appear as real app tiles on
// the PocketlumeOS Home Screen launcher, plus an NVS instant-boot cache so
// re-launching an already-flashed .bin skips re-flashing and boots in <1 s.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "VectorIcons.h"

namespace BinApps {

constexpr int kMax = 12;

struct Entry {
  char name[24];   // Home screen label, e.g. "Marauder"
  char path[128];  // SD path, e.g. "/sd/bins/marauder.bin"
  IconId icon;     // Vector icon rendered on tile
  bool accent;     // Accent tile vs slate tile
};

void load();
int count();
const Entry *at(int idx);
int findByPath(const char *path);

// Add or update a pinned .bin app (persists to /littlefs/bin_apps.json).
bool upsert(const char *name, const char *path, IconId icon, bool accent);
bool removeByPath(const char *path);
bool removeAt(int idx);

// Derive a clean default app title from a .bin path (e.g. "/sd/esp32_marauder.bin" -> "Marauder")
void suggestName(const char *path, char *out, size_t cap);

// Instant-boot OTA slot cache (persisted in NVS namespace "binapp")
void recordFlashed(const char *path, uint32_t size, const char *partLabel);
bool isAlreadyFlashed(const char *path, uint32_t size, const char *otherPartLabel);

} // namespace BinApps
