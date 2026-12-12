# PocketlumeOS — Project Handover & Continuity Guide

Use this document to pick up development on any PC or in a fresh AI coding session.

- **Repository:** https://github.com/juricallo44-lang/PocketLumeOS
- **Web Flasher (GitHub Pages):** https://juricallo44-lang.github.io/PocketLumeOS/
- **Branch:** `main` (latest release: `v1.0.2` with 6 Phone boards, DevTools USB A/V edition, and 7 Camera Node boards)

---

## 1. Current Hardware Setup

### Primary Phone: LCDWIKI / Hosyond **ES3C35P ("CYD")**
- **MCU:** ESP32-S3-N16R8 (dual-core 240 MHz, 16 MB QIO Flash, 8 MB OPI PSRAM)
- **Display:** 3.5" 320×480 IPS, ST77922 QSPI (`CS 10, SCLK 12, D0 11, D1 13, D2 14, D3 9, BL 41`)
- **Touch:** Capacitive I2C (`SDA 38, SCL 39`, addr `0x55` / `0x38`, `RST 48, INT 47`)
- **Audio:** ES8311 codec (`0x18`) + SC8002B amp (`AMP_EN 1`, active LOW) + onboard mic
- **Storage:** microSD (`SD_MMC` 4-bit on `GPIO 2–7`) + LittleFS (`spiffs` partition at `0xc90000`, 3.375 MB)
- **Expansion:** 4-pin UART connector (`5V, GND, TX 43, RX 44`) + shared I2C (`38/39`) + `BOOT` button (`GPIO 0`)
- **Pin map:** `lib/es3c35p_hal/include/board_pins.h`

### Companion Camera Node (`camera_node/`)
- **MCU:** Separate ESP32-S3 or ESP32 camera board streaming JPEG over encrypted ESP-NOW using shared `lib/os_logic` and `lib/cam_crypto` (plus `lib/esp_new_jpeg` for OV7670 software JPEG; native hardware JPEG for OV2640/OV3660/OV5640 boards).
- **Multi-board Ports:** See [`docs/BOARDS.md`](BOARDS.md) for all **6 Phone board ports** (`es3c35p`, `jc3248w535`, `waveshare_s3_35`, `cyd_s3_3248s035`, `s3_devkit_st7796`, `s3_devkit_ili9488`) and **7 Camera Node ports** (`camera_node`, `esp32s3_cam`, `xiao_esp32s3_sense`, `esp32s3_eye`, `m5stack_cams3`, `esp32_cam_aithinker`, `esp32_wrover_cam`).
- **Important:** Always verify the serial port (`pio device list`) before flashing so you never flash the phone firmware onto the camera node (or vice versa).

### Planned Future Hardware Upgrades (Discussed)
- **4G LTE + GPS:** `SIMCOM A7670E-FASE` Core Board (5V VIN, 3.3V UART → `TX 43 / RX 44`, Europe/Albania LTE bands + GPS)
- **Compact Rear Camera:** `ESP32-S3-CAM N16R8` (`OV3660` / `OV5640`, powered by 2 wires `5V/GND`, streaming over ESP-NOW)
- **Future 7" Tablet Port:** VIEWE `UEP4S070H1024V600C-WBA` (7" 1024×600 `JD9165BA` MIPI-DSI, `GT911` touch, ESP32-P4 + 32 MB PSRAM + ESP32-C6 Wi-Fi 6, `MSM261D` mic + `NS4168` amp, 15-pin 1.0 mm MIPI-CSI `OV5647` 5 MP Pi 3/4 camera, `IP5306` 5V 2A UPS)

---

## 2. Implemented Features & Recent Fixes (on `main`)

### Core OS & UI Shell (`lib/ui_shell/`)
- **49 built-in apps** (`AppId::Count == 49` in `AppBase.h` and `AppRegistry.cpp`), including:
  - **Games** (`lib/apps/Games/`): 17 classic board and puzzle games (FIDE Chess with Chess.com-style timer, 200/500/750/1000 Elo bots & illegal-move blocking, Ludo, Checkers, Connect Four, Othello, Mancala, Gomoku, Nine Men's Morris, Snakes & Ladders, Dots & Boxes, Battleship, Mastermind, Tic-Tac-Toe, Peg Solitaire, Lights Out, Minesweeper, and Memory Match).
  - **Drums** (`lib/apps/Drums/`, `AudioService.cpp`): 16-step real-time 5-voice synthesized drum machine & pocket synth (808 Kick, Snare, Hi-Hat, Clap, Synth Bass), live finger-drum pads, BPM control, 5 beat presets, and LittleFS save/load.
  - **BT Remote** (`lib/apps/BtRemote/`): Lazy-initialized BLE HID Keyboard & Consumer Media remote (`"Pocketlume Remote"`) with **Media**, **Slides** (presentation clicker), and **Keys** (text typer + PC shortcuts) tabs — uses 0 BLE RAM until started.
- **`.bin`-to-App Home Screen Installer (`BinApps.h/cpp`, `Launcher.cpp`, `AppStoreApp.cpp`):** Pin up to 12 ESP32-S3 `.bin` files from the SD card (e.g., ESP32 Marauder) directly onto the Home Screen as real app tiles with custom name, icon, and accent toggle, plus NVS-tracked OTA slot caching for instant `<1s` re-boot when the `.bin` is already flashed in the inactive OTA slot.
- **Albanian & European Special Characters:** 45 anti-aliased 4-bpp fallback glyphs (`Ç Ë ç ë À–Ü à–ü €`) at sizes 12/14/16/20 (`LatinExtFonts.c`, wired in `Theme.cpp`, `Keyboard.cpp`, `os_logic/src/misc.cpp`, `aichat.cpp`).
- **Control Center Music Controls:** Now Playing card (title, artist, Prev / Play-Pause / Next, tap to open Music) in `ControlCenter.cpp` & `MusicPlayer.cpp`.
- **Bottom Swipe-Up Minimize:** Swiping up from the bottom bar while an app is open minimizes to Home (`HomeBar.cpp`); swiping up on Home or long-pressing opens Recents.
- **Auto-Sleep & True Deep Sleep ("Off Mode"):**
  - Fixed mid-tap sleep bug (`Display::noteActivity()`, `Display::touchPressed()`, real idle re-check in `Daemon.cpp` & `Shell.cpp`).
  - Added **15 seconds** and **30 seconds** options in **Settings → Display → Auto-lock** (`SettingsApp.cpp`).
  - Pressing **`BOOT` (`GPIO 0`)** mutes audio, shuts off backlight/LED/Wi-Fi, waits for release, and enters **true ESP32-S3 deep sleep** (`ext0` wakeup on `GPIO 0`). Pressing `BOOT` again wakes cleanly.
- **Widgets `extDelete` Crash Fix:** `Widgets.cpp` passes `Ext *` directly in the `LV_EVENT_DELETE` callback user data instead of reading `obj->user_data`, preventing heap crashes when apps (like `MusicApp`) store row indices in `user_data`.

### Hybrid App Store, Wi-Fi OTA & SD `.bin` Launcher (`lib/apps/AppStore/AppStoreApp.cpp`)
- **4 Tabs:** `Browse` (GitHub JSON mini-app catalog `web/store/catalog.json` + 4 starter apps in `web/store/apps/`), `Apps` (installed mini-app runner supporting `flashcards`, `soundboard`, `counter`, `checklist`, `webwidget`), `SD .bin` (flash & boot ESP32-S3 app `.bin`s from `/sd`, `/sd/bins`, `/sd/apps`, or by tapping any `.bin` in **Files**), and `OTA` (Wi-Fi OS updates via `web/store/ota.json` + GitHub Releases `PocketlumeOS_ES3C35P_ota.bin`).
- **Universal Hold-`BOOT` Factory Recovery:**
  - Partition table (`partitions_16mb_factory.csv`): `nvs` (`0x9000`), `otadata` (`0xe000`), `factory` (`0x10000`, 4.1 MB — PocketlumeOS), `app0` (`0x430000`, 4.2 MB), `app1` (`0x860000`, 4.2 MB), `spiffs` (`0xc90000`, 3.375 MB — preserves user data), `coredump` (`0xff0000`).
  - Custom ESP-IDF 5.5.4 bootloader (`boards/bootloader_qio_80m_factory_gpio0.bin`, wired by `scripts/custom_bootloader.py`): `CONFIG_BOOTLOADER_FACTORY_RESET=y` on `GPIO 0` (2s hold, OTA data erase only — preserves NVS & LittleFS).
  - **How to return to PocketlumeOS from ANY `.bin`:** Tap `RESET`, then immediately hold `BOOT` for 2 seconds.

### Key App & Service Improvements
- **AI Assistant (`lib/apps/AiAssistant/`, `lib/os_logic/src/aichat.cpp`):** Google Gemini & NVIDIA NIM with live `/models` picker, photo/text file attachments, and proper LVGL 8.3 line wrapping.
- **Linphone SIP (`lib/os_services/src/SipService.cpp`, `MessagesApp.cpp`):** TCP `;alias` + public `Contact` re-registration, RFC 3862 `message/cpim` unwrapping, 512-char messages, fast STUN caching, Dynamic Island call notification, fixed keyboard ancestor scroll.
- **Music (`lib/apps/Music/MusicLibrary.cpp`, `lib/dr_flac/`):** Supports MP3, WAV, and native **FLAC** (`dr_flac` in PSRAM + `os_logic/flacmeta`); replaced recursive `qsort` on `Track` structs with O(1)-stack iterative heapsort with periodic `vTaskDelay(1)` yields.
- **DevTools USB Capture & Publish Automation:** [`docs/DEVTOOLS.md`](DEVTOOLS.md) (`RSHOT` fast RLE screen capture + `AUDON`/`AUDPULL` simultaneous speaker & USB PCM audio tap + `scripts/usb_capture.py`) and one-command GitHub + Google Drive sync (`scripts/publish_all.sh` + `.agents/skills/pocketlume-publish/`).

---

## 3. Critical Engineering Rules (Do Not Violate)

1. **ESP-IDF 5.5 Flash Cache Rule:** ANY FreeRTOS task that touches NVS, LittleFS, or `Update.write()` (`NetService`, `MusicLibrary::scanTask`, `Shell::uiTask`, `SipService`, `FsJobs`, `ChatService`, `CameraLink`, `AudioService`, `otaHttpTask`, `sdFlashTask`, `ble_hid_init`) **MUST** have its stack in **internal RAM** (`xTaskCreatePinnedToCore`), NOT PSRAM — otherwise flash writes assert `esp_task_stack_is_sane_cache_disabled()`. Only pure-RAM tasks like `WebImage` can use PSRAM stacks.
2. **Internal RAM for mbedTLS:** `heap_caps_malloc_extmem_enable(512)` in `src/main.cpp` routes ≥ 512 B allocations to 8 MB PSRAM so mbedTLS always has contiguous internal RAM for HTTPS.
3. **LVGL 8.3 Wrapping Rule:** Avoid `LV_SIZE_CONTENT` + `max_width` + `LV_LABEL_LONG_WRAP` (it clips horizontally). Use explicit pixel widths (`lv_txt_get_size`) or full-width `lv_pct(100)` inside sized cards.
4. **Code Style & Verification:** C++17, no exceptions/RTTI (`new (std::nothrow)`), **0 warnings** (`-Wall -Wextra`). Before releasing, verify all 5 targets:
   ```bash
   pio test -e native
   pio run -e es3c35p
   pio run -e stress
   pio run -t buildfs
   pio run -d camera_node
   ```

---

## 4. Suggested Next Steps

1. **Publish `v1.0.2` Release:** Update `web/store/ota.json` to `1.0.2`, run all 5 verification checks, tag `v1.0.2`, and push tag (`git tag -a v1.0.2 -m "..." && git push origin v1.0.2`) — `.github/workflows/release.yml` automatically builds both firmwares + OTA `.bin`, publishes the GitHub Release, and updates the web flasher.
2. **Optional Hardware Drivers (when parts arrive):**
   - `CellularService` for `SIMCOM A7670E-FASE` (UART0 `GPIO 43/44`: 4G PPP data, SMS, signal bars, GPS).
   - `p4_hal` + 1024×600 tablet layout for the VIEWE 7" ESP32-P4 board.
