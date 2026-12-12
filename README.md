<div align="center">

# PocketlumeOS

**An open-source smartphone operating system for ESP32-S3 3.5" touchscreen boards.**
49 built-in apps, native FLAC/MP3/WAV music player, 17 board games (FIDE Chess with timers & Elo bots), 16-step Drum Machine, BLE HID Remote, AI Assistant, Hybrid App Store with Wi-Fi OTA, SD `.bin`-to-App launcher with Hold-BOOT recovery, Linphone SIP calls/SMS, wireless ESP-NOW camera streaming, and multi-board support (**6 Phone boards + 7 Camera Node boards**).

[![CI](https://github.com/juricallo44-lang/PocketLumeOS/actions/workflows/ci.yml/badge.svg)](https://github.com/juricallo44-lang/PocketLumeOS/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/juricallo44-lang/PocketLumeOS?color=ff6b1a)](https://github.com/juricallo44-lang/PocketLumeOS/releases)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
![Platform](https://img.shields.io/badge/platform-ESP32--S3-orange)
![LVGL](https://img.shields.io/badge/LVGL-8.3.11-informational)
![Apps](https://img.shields.io/badge/apps-49-success)

**[Web Flasher](https://juricallo44-lang.github.io/PocketLumeOS/)** •
[Flash it](#flash-it-in-2-minutes) •
[Supported Boards](docs/BOARDS.md) •
[DevTools USB Capture](docs/DEVTOOLS.md) •
[Build from source](#build-from-source) •
[First boot](#first-boot-checklist) •
[Handover Guide](docs/HANDOVER.md)

</div>

---

## Highlights

- **Feels like a real smartphone.** Slide-to-unlock Lock Screen (with optional 4-digit PIN), 5-page launcher with dock, status bar, Control Center (pull down from top with Now Playing music controls), live snapshot Recents switcher (swipe up), swipe-up minimize, edge-swipe Back, toasts, Albanian & European character keyboard (`Ç Ë ç ë À–Ü €`), and true ESP32-S3 deep sleep on `BOOT`.
- **49 built-in apps.** Communication, productivity, tools, 17 board/puzzle games, audio synth, BLE HID remote, AI assistant, and media. See the [full list below](#the-49-apps).
- **Native FLAC, MP3 & WAV music player.** Full library scanner (SD + internal flash), embedded cover art, 5-band parametric EQ, playlists, chiptunes, and a **16-step 5-voice synthesized Drum Machine** (808 Kick, Snare, Hat, Clap, Synth Bass).
- **17 Board & Puzzle Games.** Full FIDE Chess (Chess.com-style Bullet/Blitz/Rapid timers, 200/500/750/1000 Elo bots, illegal-move blocking, castling, en passant, and pawn promotion), Ludo, Checkers, Connect Four, Othello, Mancala, Gomoku, Nine Men's Morris, Battleship, Minesweeper, and more.
- **No router needed to talk + Internet SIP calls.** Messages, Mail, and intercom voice calls work peer-to-peer over ESP-NOW or LAN, plus full Wi-Fi **SIP VoIP calls & texting** (Linphone) with `esp-sr` echo cancellation.
- **Hybrid App Store, Wi-Fi OTA & SD `.bin`-to-App Launcher.** Install lightweight JSON mini-apps, update PocketlumeOS over Wi-Fi, or pin up to 12 ESP32-S3 `.bin` firmwares from your microSD card directly onto the Home Screen — with a custom hold-`BOOT` (2 s) factory-recovery bootloader so you can always return to PocketlumeOS without losing user data.
- **Multi-board hardware support.** Ready-to-build PlatformIO & Web Flasher targets for **6 ESP32-S3 3.5" Phone boards** and **7 ESP32 / ESP32-S3 Camera Node boards** — see [docs/BOARDS.md](docs/BOARDS.md).
- **DevTools Edition (USB Screen, Touch & Live Audio Capture).** Flash the optional DevTools build to control the phone over USB, record crisp screen video (`RSHOT`), and tap simultaneous speaker + USB 16-bit PCM audio (`AUDON`/`AUDPULL`) — see [docs/DEVTOOLS.md](docs/DEVTOOLS.md).
- **Three live themes.** Obsidian (dark), Ember (orange on charcoal), and Light — switch instantly with no reboot.

## Supported Hardware

### Primary Board: LCDWIKI / Hosyond **ES3C35P**

| Part | Details |
|---|---|
| Board | LCDWIKI / Hosyond **ES3C35P** 3.5" ESP32-S3 display module |
| MCU | ESP32-S3-N16R8: 2 × 240 MHz, 16 MB QIO Flash, 8 MB OPI PSRAM |
| Screen | 3.5" IPS, 320×480, ST77922 controller on QSPI |
| Touch | Capacitive I2C (`ST7123` / `FT6336` at `0x55` or `0x38`) |
| Audio | ES8311 codec, SC8002B speaker amplifier, onboard microphone |
| Extras | WS2812B RGB LED, microSD slot (4-bit `SD_MMC`), battery ADC, `BOOT` button |

### Additional Supported Boards ([docs/BOARDS.md](docs/BOARDS.md))
- **Phone boards (6 total):** `es3c35p`, `jc3248w535` (Guition/Sunton AXS15231B), `waveshare_s3_35` (Waveshare ST7796 + TCA9554 + ES8311), `cyd_s3_3248s035` (3.5" S3 CYD ST7796 + GT911), `s3_devkit_st7796`, and `s3_devkit_ili9488` (DIY kits with FT6336/GT911/XPT2046 + SPI SD).
- **Camera Node boards (7 total):** `camera_node` (ESP32-S3 + OV7670 SW JPEG), `esp32s3_cam` (Freenove/Goouuu/YD N16R8), `xiao_esp32s3_sense`, `esp32s3_eye`, `m5stack_cams3`, `esp32_cam_aithinker` (classic ESP32), and `esp32_wrover_cam` (classic ESP32).

## Flash it in 2 minutes

**Easiest: the [PocketlumeOS Web Flasher](https://juricallo44-lang.github.io/PocketLumeOS/).**
Open it in Chrome or Edge on a computer, pick **Phone (Standard)**, **DevTools (USB A/V)**, or **Camera Node**, select your board model and version (latest is pre-selected), plug in via USB, and click **Connect**.
- Tick **"Erase device?"** for a brand-new install.
- Leave **"Erase device?"** unticked when updating or switching between Standard and DevTools so your settings, notes, messages, and paired cameras stay safe.

Each [GitHub Release](https://github.com/juricallo44-lang/PocketLumeOS/releases) also ships merged factory `.bin` images (bootloader + partition table + app) that flash at address `0x0`:

```bash
pip install esptool
# ESP32-S3 Phone (ES3C35P):
esptool.py --chip esp32s3 write_flash 0x0 PocketlumeOS_ES3C35P.bin
# DevTools USB Screen + Audio Capture Edition:
esptool.py --chip esp32s3 write_flash 0x0 PocketlumeOS_ES3C35P_DevTools.bin
# Classic ESP32 Camera Node (AI-Thinker / WROVER):
esptool.py --chip esp32 write_flash 0x0 PocketlumeOS_Cam_AI_Thinker.bin
```

> If the port isn't detected, hold **BOOT**, tap **RESET**, release **BOOT**, then try again.

## DevTools USB Screen & Audio Capture

Want to record crisp demo videos or stream live CYD music/drums over USB while they also play out of the speaker? Flash the **DevTools** build from the Web Flasher (or `pio run -e devtools -t upload`) and use [`scripts/usb_capture.py`](scripts/usb_capture.py):

```bash
pip install pyserial
python3 scripts/usb_capture.py shot  --out screen.png
python3 scripts/usb_capture.py audio --out music.wav --seconds 20 --stereo
python3 scripts/usb_capture.py video --out demo.mp4  --seconds 25
```

Full step-by-step tutorial & serial command protocol: **[docs/DEVTOOLS.md](docs/DEVTOOLS.md)**.

## Build from source

You need [PlatformIO](https://platformio.org/install) (CLI or VS Code extension). Everything else downloads automatically on the first build.

```bash
git clone https://github.com/juricallo44-lang/PocketLumeOS.git
cd PocketLumeOS
pio run -e es3c35p -t upload             # build & flash default ES3C35P phone
pio run -e devtools -t upload            # build & flash DevTools USB capture edition
pio run -e jc3248w535 -t upload          # or any board env in docs/BOARDS.md
pio run -d camera_node -e esp32s3_cam -t upload  # build & flash a camera node
```

| Task | Command |
|---|---|
| Build default phone (`es3c35p`) | `pio run` |
| Build DevTools edition | `pio run -e devtools` |
| Build another phone board | `pio run -e <env>` (see [docs/BOARDS.md](docs/BOARDS.md)) |
| Build a camera node board | `pio run -d camera_node -e <env>` |
| Flash LittleFS data (`data/`) | `pio run -t uploadfs` (erases user files on internal flash) |
| Serial monitor | `pio device monitor -b 115200` |
| Host unit tests (102 cases) | `pio test -e native` (needs `gcc`/`g++` on PATH) |
| Leak-check stress build | `pio run -e stress -t upload` |

## Making a release

Push an annotated version tag:

```bash
git tag -a v1.0.2 -m "PocketlumeOS v1.0.2"
git push origin v1.0.2
```

GitHub Actions automatically runs all 102 native tests, builds all 6 phone boards + DevTools + all 7 camera node boards with `v1.0.2` stamped in, publishes the GitHub Release + `SHA256SUMS.txt`, and rebuilds the [Web Flasher](https://juricallo44-lang.github.io/PocketLumeOS/) on GitHub Pages.

## First boot checklist

Every display and touch panel batch can differ slightly. PocketlumeOS lets you fix all of these on the device and saves your settings:

1. **Serial log.** Look for `boot: ESP32-S3 ... flash 16 MB, PSRAM 8192 KB`, `i2c: device at 0x18` (ES8311) and `0x55`/`0x38` (touch), and `heap: int ~110 KB`.
2. **Colours.** Open *About & Help → Screen → Show patterns*. Toggle **Invert**, **BGR**, **Byte swap**, or **Init variant** (or press **BOOT 3 times during splash**) if needed.
3. **Touch.** Open *About & Help → Hardware → Digitizer* or *Settings → Display → Touch calibration* to adjust orientation or calibrate resistive/capacitive touch.
4. **LED.** Open *About & Help → Hardware → LED colour order* if Red/Green are swapped.

## Wireless Camera Node

Any of the 7 supported camera boards ([docs/BOARDS.md](docs/BOARDS.md)) pairs automatically with any PocketlumeOS phone over encrypted ESP-NOW — no router required, and it follows your Wi-Fi channel when connected. See [camera_node/README.md](camera_node/README.md) for wiring and LED status codes.

## The 49 Apps

| Communication & Core | Productivity & Life | Tools & Utilities | Games, Media & Extras |
|---|---|---|---|
| **Phone:** dialpad, call log, ESP-NOW intercom & Linphone SIP calls | **Maps:** offline world map, pins, distances | **Convert:** unit converter | **Games (17):** Chess (timers & 200–1000 Elo bots), Ludo, Checkers, Connect Four, Othello, Mancala, Gomoku, Battleship, Minesweeper, etc. |
| **Messages:** ESP-NOW, LAN & SIP texting | **Tasks:** prioritized to-dos | **Tip Split** | **Drums:** 16-step 5-voice synthesized drum machine & pads |
| **Weather:** now, 48 h chart, 16-day forecast | **Reminders:** background alerts | **Percent** | **BT Remote:** lazy BLE HID Keyboard & Media remote |
| **News:** Hacker News reader | **Journal:** daily entries & mood | **Password:** entropy generator | **Music:** FLAC / MP3 / WAV player, cover art, 5-band EQ, playlists, chiptunes, voice recorder |
| **Clock:** world clock, alarms, stopwatch, timer | **Shopping:** list by aisle | **Morse:** text to audio/LED | **Photos:** baseline/progressive JPEG, PNG, BMP gallery + procedural generator |
| **Calculator:** standard & scientific | **Habits:** 8 habits with streaks | **Binary:** dec / hex / bin / oct | **Camera:** live ESP-NOW viewfinder, snapshots, AVI recording, QR scanner & generator |
| **Notes:** plain-text notes | **Water:** daily goal & history | **Colors:** HEX / RGB565 / HSV | **AI Assistant:** Google Gemini & NVIDIA NIM with photo/file attachments |
| **Files:** SD & LittleFS manager + `.bin` launcher | **Breathe:** guided breathing | **Flashlight:** white, warm, red, SOS | **App Store:** mini-app catalog, Wi-Fi OTA updates & SD `.bin`-to-App installer |
| **Calendar:** month view & agenda | **Wallet:** income & expenses | **Dice:** D4–D100 roller | **Metro Run:** 3-lane endless runner |
| **Contacts** | **Books:** `.txt` e-reader | **Coin:** flip with stats | **2048** & **Reaction** |
| **Mail:** device-to-device mail | **Compass:** dial & sun direction | **Random:** picker & shuffler | **Settings** & **About & Help** |
| **Browser:** HTTPS reader with progressive JPEGs | **Bookmarks** | **Multiply:** times-table drill | |

## Repository Structure

```text
src/main.cpp                  boot sequence and FreeRTOS task creation
include/lv_conf.h             LVGL 8.3 configuration (PSRAM allocator)
lib/es3c35p_hal/              multi-board HAL (6 phone boards, QSPI/SPI displays, touch, I2S + DEVTOOLS tap, SD)
lib/Arduino_ST77922/          QSPI ST77922 panel driver for Arduino_GFX
lib/dr_flac/                  native FLAC decoder (PSRAM)
lib/os_services/              storage, settings, network/TLS, audio, ESP-NOW chat/camera, SIP VoIP, daemon
lib/ui_shell/                 themes, widgets, keyboard, launcher, Control Center, Recents, BinApps
lib/os_logic/                 pure C++17 engines (chess, board games, FLAC/MP3/JPEG/QR/SIP/HTML), host-tested
lib/apps/                     all 49 built-in apps
lib/cam_crypto/               X25519 pairing crypto shared with camera nodes
camera_node/                  7-board ESP32 / ESP32-S3 wireless camera firmware
web/                          ESP Web Tools flasher, OTA manifest & mini-app store
scripts/                      USB capture CLI, Web Flasher builder, bootloader hook & publish_all.sh
test/                         102 Unity host unit tests for os_logic
docs/                         BOARDS.md, DEVTOOLS.md, HANDOVER.md, INTENTS.md
```

## Contributing & License

Bug reports, new board ports, apps, and fixes are welcome — see [CONTRIBUTING.md](CONTRIBUTING.md), [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md), and [SECURITY.md](SECURITY.md).

Released under the **[MIT License](LICENSE)**. Third-party libraries are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). PocketlumeOS is an independent community project and is not affiliated with LCDWIKI, Hosyond, Waveshare, Guition, or Espressif.
