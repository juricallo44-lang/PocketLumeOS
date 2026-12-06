// AppStoreApp — Hybrid App Store & Wi-Fi System Updater (Option C).
// Browse & install lightweight JSON mini-apps from GitHub (flashcards,
// soundboard, tally counter, checklist, live web widget) into /littlefs/apps/,
// run installed mini-apps directly, and install official OS updates over Wi-Fi
// via ESP32 OTA (Update.h).
#pragma once
#include "AppBase.h"

AppBase *createAppStoreApp();
