# Contributing to PocketlumeOS

Thanks for wanting to help! Bug reports, new apps, fixes, docs and
translations of the user guide are all welcome.

## Ways to help

- **Report a bug.** Open an issue with the *Bug report* template. Include the
  serial log (`pio device monitor`). A photo of the screen helps a lot with
  display problems.
- **Share what your board needed.** If your panel needed a different Invert,
  BGR, byte swap, start-up sequence or touch setting, open a *Board report*
  issue. This helps other people with the same batch.
- **Suggest a feature** with the *Feature request* template.
- **Send a pull request.** For anything bigger than a small fix, open an issue
  first so we can agree on the approach.

## Development setup

1. Install [PlatformIO](https://platformio.org/install) (the CLI or the VS Code extension).
2. Clone the repository and build:
   ```bash
   git clone https://github.com/juricallo44-lang/PocketLumeOS.git
   cd PocketLumeOS
   pio run
   ```
3. For host tests you also need `gcc`/`g++` on PATH:
   - Linux: `sudo apt install build-essential`
   - macOS: `xcode-select --install`
   - Windows: [WinLibs](https://winlibs.com/) (`winget install BrechtSanders.WinLibs.POSIX.UCRT`)

   Then run `pio test -e native`.

Use one PlatformIO install consistently. The build cache records the
PlatformIO Core version, and switching between two installs wipes `.pio/build`.

## Before you open a pull request

CI runs these checks on every pull request. Please run them locally first:

```bash
pio run                 # 0 errors, 0 warnings in src/ and lib/
pio run -e stress       # the leak-check variant still builds
pio test -e native      # all host tests pass
pio run -t buildfs      # the LittleFS image still builds
```

If you changed an app's lifecycle (timers, async calls, allocations), flash
the `stress` build and check the serial log. Every app should report `OK`.

## Code rules

These keep a 44-app OS stable on a microcontroller:

- **C++17, no exceptions, no RTTI.** Allocate with `new (std::nothrow)` and
  handle `nullptr`.
- **Zero warnings** in our own code (`-Wall -Wextra`). Don't silence them with
  pragmas. Fix the cause.
- **LVGL only on the UI task.** Other tasks post to the `EventBus`, and the UI
  task applies the change.
- **No blocking `delay()`** outside `setup()`. Use `lv_timer`, the daemon or
  a service task.
- **Clean up in `onDestroy`.** Delete your timers and cancel every
  `lv_async_call` you started. Don't call `AppManager::setFullscreen` from
  `onDestroy`: it acts on the current app, which may be a different one.
- **Text uses the built-in Montserrat glyphs:** ASCII, `°`, `•` and
  `LV_SYMBOL_*`. Other characters show as boxes.
- **No unfinished code.** Don't commit stubs, `TODO` / `FIXME` markers or
  buttons that do nothing. CI greps for them.
- **Hardware unknowns go behind a macro** in `board_pins.h`. They also get an
  on-device check or toggle in About & Help.
- **Original content only.** Bundled text, images, sounds and map data must
  be your own or public domain. Don't add third-party logos or branding.
- **Pure logic goes in `lib/os_logic`** with a test in `test/test_os_logic`.

## Style

- 2-space indent, braces on the same line, about 120 columns. `.editorconfig`
  sets this up for most editors.
- Files: `PascalCase.cpp/.h` for classes and services, `snake_case` for
  `os_logic`.
- Comments explain *why*, not *what*.
- Commit messages: a short imperative summary line (`Maps: keep zoom when
  rotating`), then a blank line and details if needed.

## Writing a new app

See [docs/WRITING_AN_APP.md](docs/WRITING_AN_APP.md) for a step-by-step guide.
It covers the lifecycle, the widget kit, saving settings, intents and how to
register your app.

## License of contributions

By contributing, you agree that your contribution is licensed under the
project's [MIT License](LICENSE).
