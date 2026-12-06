# PROGRESS

| Phase | Status | Build |
|---|---|---|
| 0 — Environment, pins, decisions | done | — |
| 1 — Board bring-up skeleton | done | `pio run` 0 errors / 0 own warnings |
| 2 — Services and UI shell | done | `pio run` 0 errors / 0 own warnings, RAM 22.8 %, flash 29.7 % (1.95 MB of 6.25 MB) |
| 3 — Logic tests (`pio test -e native`) | done | 25 test cases, 25 passed, 0 warnings (GCC 16.2.0 host) |
| 4 — The 44 apps | done | `pio run` 0 errors / 0 own warnings, flash 35.6 % (2.33 MB of 6.25 MB), all 44 factories required |
| 5 — Hardening and stress test | done | `pio run` and `pio run -e stress` 0 errors / 0 own warnings, flash 35.6 % (2.33 MB); stress run needs the board |
| 6 — Final checks | done | clean `pio run`: 0 errors, 0 warnings in the whole log; `pio test -e native`: 25/25 passed; `buildfs` OK; firmware.bin 2.23 MB, static DRAM 87,980 B (26.8 %) |

## Phase 2 notes
- Services: EventBus, SystemState, Settings/NVS, Storage (LittleFS + SD), Net (Wi-Fi, HTTPS, NTP, cache), Audio (synth, WAV, chiptunes, recorder, intercom), LED layers, Chat (ESP-NOW + UDP, calls, mail transfer), message/mail/contact stores, notifications, file jobs, daemon (alarms, reminders, timer, water, autolock, battery, heap log), first-boot content.
- Shell: theme engine (Obsidian / Ember / Light, live switch), vector icon set, widget kit, global keyboard, toasts, status bar, home bar gestures, Recents, Control Center, lock screen with PIN, launcher in the reference style, alarm / timer / incoming-call overlays, onboarding wizard, splash, UI task with watchdog.
- Phases 0–2 were committed together: the repository had no commits before this point.

## Phase 4 notes
- 44 apps in `lib/apps/<Name>/`, one factory each (`OS_REQUIRE_ALL_FACTORIES 1`), committed in batches 1–13.
- Shared app kit (`lib/apps/kit`): keypads, value cards, pickers, undo bar, BMP writer, map pins, date helpers, `KIT_EVENT`.
- New services along the way: `NetService::cancel`, `NetService::cacheRemove`, `CallLog` store.

## Phase 5 notes
- Lifecycle audit: every app cancels its `lv_async_call`s and timers in `onDestroy`; no app calls `setFullscreen` from `onDestroy` (it acts on the current slot, which may be another app when closing from Recents).
- Theme switch: `AppManager::themeChanged()` marks background slots stale (rebuilt on next open) and asks the current app to restyle (`onThemeChanged`); apps that do not restyle in place are reopened.
- Intents completed: Settings `page`, Notes `open_path` (from Files), Reminders `create` (from Calendar), Weather follows a changed location; see `docs/INTENTS.md`.
- Status bar: running timer countdown, spinner while Wi-Fi connects.
- Text fields draw their own hint label (shown while empty).
- `[env:stress]` (`-DSTRESS_TEST`): after boot opens and closes each of the 44 apps 20 times after a warm-up cycle and compares internal and PSRAM free heap (tolerance 2 KB); results go to serial, `/littlefs/stress_report.txt` and a dialog. It compiles and links; it has not been run, because no board is attached to this build machine.

## Phase 6 notes
- `pio run -t clean && pio run -e es3c35p`: rc 0, 0 errors, 0 warnings (own or third-party). Flash 35.6 % of the 6.25 MB app slot; firmware.bin 2,334,384 bytes (limit 6 MB).
- `pio run -e stress`: rc 0, 0 warnings, links `StressTest::start`.
- `pio test -e native`: 25 test cases, 25 passed.
- `pio run -t buildfs`: littlefs.bin built from `data/` (3,538,944 bytes, the size of the partition).
- `static_assert(kAppCount == 44)` in `AppBase.h`; `OS_REQUIRE_ALL_FACTORIES 1` makes a missing factory a link error.
- Search for TODO / FIXME / placeholder / stub and third-party branding in sources and docs: 0 hits.
- 38,840 lines of C/C++ in 207 files.
- Build machine note: two PlatformIO Core installs exist (6.2.0 on PATH, 6.2.0.post1 in `~/.platformio/penv`). The build checksum includes the core version, so alternating between them makes PlatformIO wipe `.pio/build`; use one of them consistently.
- Not done here: flashing and running on the board (no board attached), so the stress run and the first-boot checklist in README.md are still to do on hardware.

## Internet calls (SIP)
- Commits: os_logic (SIP, digest, SDP, RTP/RTCP/STUN, jitter buffer, PLC, resamplers + tests), SipService, AudioService SIP mode with esp-sr AEC, Phone/Contacts/Shell UI, docs.
- Verified by build and tests: `pio run -e es3c35p` rc 0 with 0 own warnings (flash 37.2 %); `pio run -e stress` rc 0; `pio test -e native` 44/44 pass; `pio run -t buildfs` rc 0.
- Verified on the board: Phone's five tabs, the Internet tab (status line, set-up text), the account sheet and its validation.
- Still needs a real call against a Linphone account: registration on sip.linphone.org, audio quality, echo cancellation, NAT traversal on the user's network, and the incoming-call path.

## Weather, graphical browser, music player, touch calibration
- Commits: app text-overlap audit fixes; Weather 48 h / 16 days / day details; os_logic rich HTML (pictures, quotes, rules, captions); Browser pictures; os_logic equalizer + ID3/MP3 parsing; AudioService MP3 + EQ; os_logic play queue; Music app; touch calibration.
- Verified by build and tests: `pio run -e es3c35p` rc 0 with 0 own warnings (flash 38.6 %); `pio test -e native` 58/58 pass (new: weather, rich HTML, EQ filters, ID3/Xing parsing, play queue, touch-calibration fit).
- Not verified on the board yet (it was not connected): MP3 decoding speed and sound, the equalizer by ear, the library scan on a real SD card, cover art, the Music screens, the calibration screen with a finger, and picture decoding in the Browser.

## Browser: real-site test, progressive JPEG, forms, tables, viewer
- Commits: os_logic tables/GET forms/form URL; progressive JPEG decoder + cleaner page text; NetService mobile user agent and Accept; Browser tables, search forms, picture viewer, text size, find in page.
- Real-site check on the PC (board not connected): pizzabulevard.al fetched with the new headers and run through the firmware's `htmlToText` and `pjpegDecode` compiled for the PC. Text, headings, links and all 12 photos come through; every photo is a progressive JPEG and decodes at all four sizes (full size matches Pillow at 42-48 dB PSNR). Its dish menu is built by JavaScript and does not appear.
- Fuzzing: 1,200 randomly corrupted or truncated copies of two real photos decode or are rejected without a crash.
- Verified by build and tests: `pio run -e es3c35p` rc 0 with 0 own warnings (flash 38.9 %); `pio test -e native` 62/62 pass (new: tables and forms, form URL encoding, progressive/baseline/grayscale/restart-marker JPEGs, memory limit, stop, truncated and corrupted files, box spacing, dropped symbols).
- Not verified on the board: decoding speed of progressive photos on the ESP32-S3, the viewer's zoom and panning by finger, the on-screen keyboard in page search boxes, find-in-page highlighting, and text size switching.

## Browser on the board (ES3C35P, MAC cc:68:c7:8c:83:ac)
- Flashed the `devtools` build and drove it over serial (screenshots and injected taps).
- Verified on the board: the on-screen keyboard typed `pizzabulevard.al`; the real page loaded with its title, headings, links and lists; its progressive JPEG photos decoded on the ESP32-S3 and showed in the page; tapping a photo opened the picture viewer, which fetched and showed the sharper 334x500 copy; Fit and 1x zoom work; the "..." menu opens with Find in page, Text size, Share page and Turn pictures off.
- Fixed: closing the viewer logged two LVGL warnings (`lv_img_set_src` with no source). The viewer's image object is now made when the viewer opens and deleted when it closes.
- Not verified on the board: 2x zoom and finger panning, Find in page, Text size, a search form, and how long the UI pauses while a page lays out. The log showed a longest UI stall of 4.2 s, but serial screenshot dumps block the UI task in this build, so that number is not a real measurement. The test stopped because the board was in use for Linphone setup.

## Camera nodes (ESP32-S3 + OV7670 over ESP-NOW)
- Commits: os_logic camera protocol, QR reader and tests; camera_node firmware (+ cam_crypto); CameraLink service with the shared EspNowHub, shell pairing prompt, status bar glyph and Settings > Camera; Camera app viewfinder, capture, QR scan and nodes sheet; docs.
- Verified by build and tests: `pio run -e es3c35p` rc 0 with 0 own warnings (flash 39.5 %); `pio run -e stress` rc 0; `pio run -t buildfs` rc 0; `pio run -d camera_node` rc 0 with 0 own warnings; `pio test -e native` 72/72 pass (new: packet encode/decode and version checks, chunking and reassembly with out-of-order, missing, duplicate and corrupt chunks, CRC32, channel scan state machine, rate control, QR decoding across rotation, perspective, uneven light, noise and damage, Wi-Fi/contact QR parsing).
- Not verified on the boards: discovery range, frames per second, channel following when the device joins Wi-Fi, pairing and the encrypted link, whether ESP-NOW drops unencrypted frames from an encrypted peer as expected, colour byte order of the decoded preview, QR decoding speed on the ESP32-S3, the stress run, and the node's camera wiring (the OV7670 board has not run this firmware yet).

## Battery gauge
- Reworked from the ES3C35P specification (IO8, charge current 290 mA, charge saturation 4.24 V, backlight 120 mA): `oslogic::BatteryGauge` estimates the resting voltage from the load (backlight level + about 110 mA base, 250 mOhm) or the charge current (tapering from 4.10 V to 4.24 V), smooths it (about 1 min), maps it through a resting-voltage LiPo table, and moves the shown percentage only down on battery and only up while charging. Each sample is a trimmed mean of 32 ADC reads. External power: a USB host (USB Serial/JTAG sees the host), a voltage above 4.30 V, or a lasting rise of 10 points (a wall charger). The percentage is held while the speaker plays or a call runs.
- Verified by build and tests: `pio run -e es3c35p` rc 0 with 0 own warnings; `pio run -e stress` rc 0; `pio test -e native` 81/81 pass (new: curve, load compensation, screen off, boot settling, USB charging, no battery, wall charger plug and unplug, false charger, charger stall).
- Not verified on the board: the 250 mOhm and 110 mA estimates, the divider ratio, `usb_serial_jtag_is_connected()` with a wall charger and with a computer, and the wall-charger detection. A full discharge with the `batt:` log line (once a minute: terminal and resting mV, %, source, backlight) will show whether the resistance and base current need changing.

## Camera v2: 640 x 480, faster radio, lossless photos
- Commits: camera protocol v2 with ESP-NOW v2 packets, radio modes and pixel conversion (+ tests); camera node with radio rates, a pipelined encoder and YUV422; CameraLink with a decoder task, lossless PNG photos and saved options; Settings > Camera picture and radio options; docs.
- Verified by build and tests: `pio run -e es3c35p` rc 0 with 0 own warnings; `pio run -e stress` rc 0; `pio run -t buildfs` rc 0; `pio run -d camera_node` rc 0 with 0 own warnings; `pio test -e native` 88/88 pass (new: protocol v2 sizes, VGA, radio command, heartbeat rate, raw snapshot, YUV and RGB565 conversion, thumbnails, 2 x 2 halving).
- Verified on the boards (CYD cc:68:c7:8c:83:ac, node dc:da:0c:77:de:9c): the OV7670 driver accepts YUV422; the existing pairing reconnects over protocol v2; 320 x 240 and 640 x 480 stream; a size change restarts the camera in 144-146 ms; Auto climbs from 26 to 65 Mbit/s with no failed chunks and stepped down to 52 and 26 Mbit/s when 33 and 43 of 64 chunks failed, then back up.
- Fixed on the boards: starting the camera at 640 x 480 and switching sizes dropped every frame (the driver only takes frames of its start size); the driver's 160 x 120 mode gave 30720-byte frames and dropped them all, so 160 x 120 is now halved from 320 x 240 on the node.
- Not verified on the boards: 160 x 120 after the halving fix, frames per second at each size and radio mode, range at each mode, the YUV byte order (colours), PNG save time and memory, 640 x 480 decode speed on the CYD.

## Music redesign, part 1: the engine (branch music-redesign)
- Commits: radio, station list and playlist parsing (+ tests); ADTS and M4A probing (+ tests); ID3 tag writing (+ tests); indexer over all storage with folder covers and Recently added; Helix AAC decoder with AAC/M4A playback and a spectrum feed; tag saving on a background task; internet radio stream task; MediaSession and the player's radio mode.
- Verified by build and tests: `pio run` rc 0 with 0 warnings (RAM 33.7 %, flash 41.5 %, 2.72 MB of 6.25 MB); `pio run -e stress` rc 0 with 0 warnings; `pio run -t buildfs` rc 0; `pio run -d camera_node` rc 0 with 0 warnings; `pio test -e native` 132/132 pass (new: ICY metadata, playlists, stations, ADTS, M4A atoms and sample tables, ID3 writing, scan rules).
- Not verified on the board: AAC and M4A playback, seeking and duration; the whole-storage scan time; tag saving in place and by rewrite; radio connect, titles, reconnect and calls during radio. These are batched with parts 2 and 3 before the branch is merged.

## Music redesign, parts 2 and 3: shell and app (branch music-redesign)
- Part 2 commits: Neon system theme (Settings and Onboarding), the shared media card in Control Center and on the lock screen.
- Part 3 commits: style kit and 26 music icons; MusicWorker (covers at four sizes with a disk cache, lyrics); the app frame with a back stack, mini player and Home; Now Playing with the spectrum (files and radio); Library hub and track lists; albums grid, artists, folders and the artist page; playlists and Up Next; equalizer and sleep timer; visualizer and synced lyrics; file info and the MP3 tag editor; internet radio with station storage; the lock-screen cover.
- Final review fixes: hard caps on the cover cache and covers released for rows far off screen; the back stack remapped after a rescan; sheets closed before a screen is deleted; cover file I/O in 16 KB pieces; no stale radio song title; radio retries when headers never arrive and reports a decoder that cannot start.
- Verified by build and tests: `pio run` rc 0 with 0 warnings (RAM 34.1 %, flash 42.3 %, 2.77 MB of 6.25 MB); `pio run -e stress` rc 0 with 0 warnings; `pio run -t buildfs` rc 0; `pio run -d camera_node` rc 0 with 0 warnings; `pio test -e native` 142/142 pass. The 11 built-in radio streams answered with audio/mpeg or audio/aac from a PC on 2026-12-06.
- Not verified on the board yet (batched, each flash needs the owner's yes): every screen in all four themes; 1,000+ songs fling-scrolled while playing; covers filling in; tag edits (in place, with a large cover, while playing); MP3 and AAC radio, Wi-Fi off and on, a bad URL and a `.pls` link; the lock-screen card and Control Center tile; the stress build's heap over 20 opens of Music; that playlists, favourites, EQ and repeat/shuffle survive the update.
