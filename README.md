<div align="center">

# PocketlumeOS

**A phone-style operating system for the ES3C35P ESP32-S3 ("CYD") board.**
46 built-in apps, a real launcher, lock screen, AI Assistant, Hybrid App Store with Wi-Fi OTA, SD `.bin` launcher with Hold-BOOT recovery, Linphone SIP calls/SMS, three themes, and ESP-NOW device-to-device messaging.

[![CI](https://github.com/juricallo44-lang/PocketLumeOS/actions/workflows/ci.yml/badge.svg)](https://github.com/juricallo44-lang/PocketLumeOS/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
![Platform](https://img.shields.io/badge/platform-ESP32--S3-orange)
![LVGL](https://img.shields.io/badge/LVGL-8.3.11-informational)
![Apps](https://img.shields.io/badge/apps-46-success)

**[Web Flasher](https://juricallo44-lang.github.io/PocketLumeOS/)** •
[Flash it](#flash-it-in-2-minutes) •
[Build it](#build-from-source) •
[First boot](#first-boot-checklist) •
[Write an app](docs/WRITING_AN_APP.md) •
[Contribute](CONTRIBUTING.md)

</div>

---

## Highlights

- **Feels like a phone.** Lock screen with an optional 4-digit PIN, a 4-page
  launcher with a dock, status bar, Control Center (pull down from the top),
  Recents (swipe up), edge-swipe Back, toasts and a full on-screen keyboard.
- **44 built-in apps.** Communication, productivity, tools, games and media.
  The [full list is below](#the-44-apps).
- **No router needed to talk.** Messages, Mail and Phone (intercom calls with
  real audio) work between nearby PocketlumeOS boards over ESP-NOW. They also
  work over your LAN.
- **Internet calls.** Phone calls Linphone users (free sip.linphone.org
  accounts) over Wi-Fi: SIP with G.711 audio, echo cancellation and NAT
  handling. In Linphone set Media encryption to None.
- **Wireless camera.** An ESP32-S3 with an OV7670 runs the
  [camera node firmware](camera_node/README.md), finds PocketlumeOS devices in
  range over ESP-NOW and streams live video to the Camera app after you allow
  it once. Take photos, or scan QR codes for links, Wi-Fi, contacts and text.
- **Online when you want it.** Weather (Open-Meteo), Hacker News, and a
  web browser that shows pictures, all over verified HTTPS with an offline cache.
- **Three live themes.** Obsidian (dark), Ember (orange on charcoal) and
  Light. They switch instantly, with no reboot.
- **Hardware-friendly.** Every board quirk (colour order, inversion, touch
  orientation, screen start-up sequence, LED order) can be fixed **on the
  device** in About & Help, with no rebuild needed.
- **Built to be hacked on.** About 39k lines of plain C++17 in small modules.
  Pure logic is unit-tested on your PC, and a leak-check build opens and
  closes every app 20 times.

## Hardware

| Part | Details |
|---|---|
| Board | LCDWIKI / Hosyond **ES3C35P** 3.5" ESP32-S3 display module |
| MCU | ESP32-S3-N16R8: 2 x 240 MHz, 16 MB flash, 8 MB OPI PSRAM |
| Screen | 3.5" IPS, 320x480, ST77922 controller on QSPI |
| Touch | Capacitive, I2C (address 0x55 or 0x38) |
| Audio | ES8311 codec, speaker amplifier and microphone |
| Extras | WS2812B RGB LED, microSD slot (SD_MMC 4-bit), battery input |

See [docs/HARDWARE.md](docs/HARDWARE.md) for the full pin map.

## Flash it in 2 minutes

**Easiest: the [PocketlumeOS web flasher](https://juricallo44-lang.github.io/PocketLumeOS/).**
Open it in Chrome or Edge on a computer, pick **Phone** or **Camera node** and a
version (the latest is selected), plug the board in and click **Connect**. When
it asks "Erase device?", tick it for a first install and leave it unticked for
an update, so your settings and messages stay. It uses
[ESP Web Tools](https://esphome.github.io/esp-web-tools/).

Each [release](https://github.com/juricallo44-lang/PocketLumeOS/releases) also has
the files to flash by hand: **`PocketlumeOS_ES3C35P.bin`** for the phone and
**`PocketlumeOS_CameraNode.bin`** for a camera node. Each one contains the
bootloader, the partition table and the app, and goes to address `0x0`.

**From a terminal:**

```bash
pip install esptool
esptool.py --chip esp32s3 write_flash 0x0 PocketlumeOS_ES3C35P.bin
```

> If the port isn't found, hold **BOOT**, tap **RESET**, release **BOOT**, then try again.

More options are in [docs/FLASHING.md](docs/FLASHING.md).

## Build from source

You need [PlatformIO](https://platformio.org/install), either the CLI or the
VS Code extension. Everything else downloads on the first build.

```bash
git clone https://github.com/juricallo44-lang/PocketLumeOS.git
cd PocketLumeOS
pio run                    # build the firmware
pio run -t upload          # flash it over USB
pio device monitor         # watch the serial log (115200 baud)
```

| Task | Command |
|---|---|
| Build | `pio run` |
| Flash firmware | `pio run -t upload` |
| Flash the internal file system (`data/`) | `pio run -t uploadfs` (erases notes, messages and photos on the device) |
| Serial monitor | `pio device monitor -b 115200` |
| Host unit tests | `pio test -e native` (needs `gcc`/`g++` on PATH) |
| Leak-check build | `pio run -e stress -t upload`, then read the serial log |

The first build takes a few minutes while PlatformIO downloads the ESP32
toolchain. After that, builds are incremental.

## Making a release

Push a version tag:

```bash
git tag v1.12.0
git push origin v1.12.0
```

GitHub Actions then runs the tests, builds the phone and camera node firmware
with that version stamped in (About shows it), publishes a release with both
`.bin` files, and adds the version to the web flasher. A tag with a dash, such
as `v1.13.0-beta.1`, becomes a pre-release. Builds made without a tag show the
`git describe` version, for example `1.12.0-3-gab12cd3`.

## First boot checklist

Every display and touch panel batch can differ slightly. PocketlumeOS lets you
fix all of these on the device, and saves the fix.

1. **Serial log.** Look for `boot: ESP32-S3 ... flash 16 MB, PSRAM 8192 KB`, then
   `i2c: device at 0x18` (audio codec) and `0x55` or `0x38` (touch). Then
   the splash screen and setup wizard appear.
2. **Colours.** Open *About & Help > Screen > Show patterns*. The bars should
   read white, yellow, cyan, green, magenta, red, blue, black.
   - Black looks white: toggle **Invert** (`LCD_INVERT`).
   - Red and blue are swapped: toggle **BGR** (`LCD_BGR`).
   - Speckled colours everywhere: toggle **Byte swap** (`LV_COLOR_16_SWAP`).
   - Garbage or a blank screen: use the second start-up sequence
     (`LCD_INIT_VARIANT 1`). Pick it in About & Help, or press **BOOT 3 times
     during the splash**.
3. **Touch.** Open *About & Help > Hardware > Digitizer* and reach the 8 edge
   targets. If the dot moves the wrong way, set **Swap X/Y** or **Invert X/Y**
   (`TOUCH_SWAP_XY`, `TOUCH_INVERT_X`, `TOUCH_INVERT_Y`). If taps land a
   little off, run *Settings > Display > Calibrate touch*.
4. **Flicker or tearing.** Lower `LCD_QSPI_HZ` (default 40 MHz).
5. **LED.** Open *About & Help > Hardware > LED colour order* and tap Red. If
   the LED shows another colour, change the order (`LED_ORDER`).

To bake a fix into the firmware, set the macro in
[`lib/es3c35p_hal/include/board_pins.h`](lib/es3c35p_hal/include/board_pins.h).

## Camera node

A camera node is a second board: an ESP32-S3 with PSRAM and an OV7670 sensor
module (the 18-pin board without FIFO). Build and flash it with
`pio run -d camera_node -t upload`. Full instructions, the status LED and
pin changes are in [camera_node/README.md](camera_node/README.md).

| OV7670 | ESP32-S3 GPIO | | OV7670 | ESP32-S3 GPIO |
|---|---|---|---|---|
| 3V3 | 3V3 | | D0 | 16 |
| GND | GND | | D1 | 17 |
| SIOD (SDA) | 4 | | D2 | 18 |
| SIOC (SCL) | 5 | | D3 | 47 |
| VSYNC | 6 | | D4 | 39 |
| HREF | 7 | | D5 | 40 |
| PCLK | 9 | | D6 | 41 |
| XCLK | 15 | | D7 | 42 |
| RESET | 3V3 | | PWDN | GND |

1. Power the node. Its LED blinks blue while it searches.
2. Open **Camera**, tab **Viewfinder**. PocketlumeOS asks "Camera node Cam-XXXX
   wants to connect". Tap **Allow** (or tap the list button and **Connect**).
3. The picture appears. Paired nodes reconnect on their own, with a "Camera
   connected" toast and a camera glyph in the status bar.

A node accepts new devices only while it has none, for 5 minutes after power-on
or after a press of its BOOT button. Rename or forget nodes in
**Settings > Camera**. The link is encrypted after pairing, and it keeps working
while PocketlumeOS is connected to Wi-Fi: the node follows the router's channel.

## The 44 apps

| Communication & core | Productivity & life | Tools | Games & media |
|---|---|---|---|
| Phone: dialpad, call log, intercom and SIP internet calls | Maps: offline world map, pins, distances | Convert: units | Metro Run: 3-lane endless runner |
| Messages: chat between devices | Tasks: to-dos with priorities | Tip Split | Reaction: reflex test |
| Weather: now, 48 h chart, 16 days, day details | Reminders: fire even when closed | Percent | 2048 |
| News: Hacker News reader | Journal: daily entry and mood | Password: generator | Music: MP3/WAV player, equalizer, playlists, chiptunes, recorder |
| Clock: world, alarms, stopwatch, timer | Shopping: list by aisle | Morse: text to beeps | Photos: BMP / PNG / JPG gallery |
| Calculator: standard and scientific | Habits: 8 habits with streaks | Binary: dec / hex / bin / oct | Camera: live view from camera nodes, photos, QR scan and maker |
| Notes: plain-text notes | Water: daily goal and history | Colors: HEX / RGB565 / HSV | Settings |
| Files: flash and SD browser | Breathe: guided breathing | Flashlight: white, warm, red, SOS | About & Help: diagnostics and guide |
| Calendar: month view and agenda | Wallet: income and expenses | Dice: D4 to D100 | |
| Contacts | Books: .txt e-reader | Coin: flip with stats | |
| Mail: device-to-device mail | Compass: dial, sun direction | Random: numbers and picker | |
| Browser: web pages with pictures | Bookmarks: saved pages | Multiply: times-table drill | |

## How it is put together

```
src/main.cpp            boot sequence and task creation
include/lv_conf.h       LVGL configuration
lib/es3c35p_hal/        board pins, display + LVGL glue, touch, I2C, codec, LED, battery, SD
lib/Arduino_ST77922/    QSPI panel driver for Arduino_GFX
lib/os_services/        storage, settings, network, time, audio, LED, ESP-NOW chat and camera link, stores, daemon
lib/ui_shell/           theme, widgets, keyboard, launcher, status bar, lock screen, app manager
lib/os_logic/           pure C++ logic, unit-tested on the host
lib/apps/               the 44 apps and the shared app kit
lib/cam_crypto/         X25519 pairing helpers shared with the camera node
camera_node/            firmware for the ESP32-S3 + OV7670 camera node
test/                   Unity tests for os_logic
data/                   LittleFS image content
docs/                   architecture, hardware, flashing, app guide, intents
```

Read [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for how the tasks, services,
shell and apps fit together. To add your own app, read
[docs/WRITING_AN_APP.md](docs/WRITING_AN_APP.md).

## Contributing

Bug reports, ideas, new apps and fixes are all welcome. Start with
[CONTRIBUTING.md](CONTRIBUTING.md). Please follow the
[Code of Conduct](CODE_OF_CONDUCT.md). To report a security issue, see
[SECURITY.md](SECURITY.md).

## License

PocketlumeOS is released under the [MIT License](LICENSE). Use it, change it,
share it or sell it, as long as you keep the copyright notice. Third-party
code and libraries are listed in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

PocketlumeOS is a community project. It is not affiliated with LCDWIKI,
Hosyond or Espressif.
