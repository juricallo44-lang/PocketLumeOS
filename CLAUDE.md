# CLAUDE.md

PocketlumeOS (formerly ObsidianOS; repository juricallo44-lang/PocketLumeOS):
firmware for the ES3C35P (3.5" ESP32-S3 display board, "CYD") plus the
`camera_node/` firmware for the ESP32-S3 + OV7670 wireless camera.
PlatformIO, Arduino on ESP-IDF 5.5, LVGL 8.3. Design notes are in
DECISIONS.md, status in PROGRESS.md, app intents in docs/INTENTS.md.

## Finishing a change: commit and push

When a change is finished and the checks below pass:

1. Commit it in logical steps (message ends with the Co-Authored-By line).
2. Push it to GitHub: `git push origin <branch>` (the default branch is `main`).

Push only finished, building work. Never force-push, never rewrite pushed
history, and never push secrets (Wi-Fi or SIP passwords, keys, `.env`).

Releases: a pushed tag `vX.Y.Z` (dash = pre-release) makes
`.github/workflows/release.yml` build both firmwares with that version
(`scripts/progname.py` -> `pl_version.h`), publish the GitHub release and
rebuild the web flasher (`web/`, `scripts/flasher_site.py`, GitHub Pages).
Tag a release only when the owner asks for one.

## Checks before every commit

```
pio run                         # 0 warnings from our own code (lib/, src/)
pio run -e stress
pio test -e native              # needs a host g++ (WinLibs on Windows)
pio run -t buildfs
pio run -d camera_node
```

## Code rules

- C++17, no exceptions, no RTTI; allocate with `new (std::nothrow)` or `heap_caps_malloc`.
- LVGL only on the UI task. Other tasks talk to the UI through EventBus.
- No blocking `delay()` outside `setup()`.
- No stubs or TODOs.
- Montserrat glyphs and LV_SYMBOL_* only.
- Apps clean up their timers and `lv_async_call`s in `onDestroy`.
- Pure logic goes in `lib/os_logic` with native unit tests.
- Prefer proven libraries over hand-written code when one fits the board.
- Compare `millis()` times as `(int32_t)(a - b)`, never with unsigned subtraction alone.

## Hardware

- Read the board's MAC before any flash or serial test, and never retarget a port on your own:
  - CYD = `cc:68:c7:8c:83:ac` (native USB)
  - camera node = `dc:da:0c:77:de:9c` (CH343 UART)
- Flash only with the owner's yes, each time.
- Never write the SD launcher at 0x0.
- On Windows, run esptool/`pio run -t upload` with `PYTHONIOENCODING=utf-8 PYTHONUTF8=1`.
- Credentials (Wi-Fi, SIP) live in NVS and are never logged or shown.
