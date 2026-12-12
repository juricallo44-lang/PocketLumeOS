# PocketlumeOS DevTools Edition — USB Screen, Touch & Audio Capture Guide

The **DevTools Edition** (`[env:devtools]` / `PocketlumeOS_ES3C35P_DevTools.bin`) is a developer & content-creator build of PocketlumeOS that lets you **control the touchscreen, capture pixel-perfect screenshots/video, and record live audio over USB** — while audio continues playing through the board's speaker at the same time.

> **Security note:** DevTools accepts unauthenticated screen-capture, touch-injection, and audio-tap commands over USB Serial. Use it for recording demos, automated UI testing, and debugging, then flash the **Phone (Standard)** build back for daily use (leave **"Erase device?"** unticked to keep all your data).

---

## 1. Install the DevTools Firmware

### Option A — Browser Web Flasher (Easiest)
1. Open the **[PocketlumeOS Web Flasher](https://juricallo44-lang.github.io/PocketLumeOS/)** in Chrome or Edge.
2. Select **DevTools (USB A/V)** under Step 1 and pick **v1.0.2 (latest)** under Step 2.
3. Plug your ES3C35P board in with a USB data cable and click **Connect**.
4. Leave **"Erase device?"** unticked if you are upgrading from Standard PocketlumeOS so your settings, apps, and files stay intact.

### Option B — PlatformIO (From Source)
```bash
pio run -e devtools -t upload
```

### Option C — `esptool` (Manual Binary Flash)
Download `PocketlumeOS_ES3C35P_DevTools.bin` from [GitHub Releases](https://github.com/juricallo44-lang/PocketLumeOS/releases) and flash at `0x0`:
```bash
esptool.py --chip esp32s3 write_flash 0x0 PocketlumeOS_ES3C35P_DevTools.bin
```

---

## 2. Host Setup (Linux / macOS / Windows)

You only need Python 3, `pyserial`, and `ffmpeg` (for MP4 video encoding):

```bash
pip install pyserial
```

Install `ffmpeg`:
- **Ubuntu / Debian:** `sudo apt install ffmpeg`
- **macOS (Homebrew):** `brew install ffmpeg`
- **Windows (winget):** `winget install Gyan.FFmpeg`

Find your board's serial port:
- **Linux:** `/dev/ttyACM0` (default in `scripts/usb_capture.py`)
- **macOS:** `/dev/cu.usbmodem*`
- **Windows:** `COM3`, `COM4`, etc. (pass `--port COM4`)

---

## 3. Capture Screenshots, Live Audio, and Video

All host capture workflows are built into [`scripts/usb_capture.py`](../scripts/usb_capture.py).

### Take a Pixel-Perfect Screenshot (320×480 PNG)
```bash
python3 scripts/usb_capture.py shot --out screen.png
```

### Record Simultaneous Speaker + USB Audio (`.wav`)
Play anything on your CYD — **Music (FLAC, MP3, WAV)**, **Drum Machine**, **Chiptunes**, or UI sounds. The audio plays through the CYD's speaker **and** streams 16-bit PCM over USB into a 44.1 kHz WAV file at the same time:

```bash
# Stereo 16-bit Hi-Fi capture (great for Music / FLAC playback):
python3 scripts/usb_capture.py audio --out music.wav --seconds 20 --stereo

# Mono 16-bit capture (lower USB bandwidth):
python3 scripts/usb_capture.py audio --out drums.wav --seconds 15
```

### Record Synced Live Screen Video + Live Audio (`.mp4`)
Captures live RLE-compressed framebuffer frames (`RSHOT`) interleaved with live audio (`AUDPULL`), upscales 2× pixel-sharp to `640×960` H.264, and muxes AAC audio ready for Reddit, YouTube Shorts, X, and Discord:

```bash
python3 scripts/usb_capture.py video --out pocketlumeos_demo.mp4 --seconds 25
```

> **Windows / custom port example:**
> ```bash
> python scripts/usb_capture.py --port COM4 video --out demo.mp4 --seconds 20
> ```

---

## 4. USB Serial Command Reference (Advanced / Custom Scripts)

Connect at **115200 baud** over USB CDC (with `DTR=False, RTS=False` so opening the port does not reset the ESP32-S3) and send newline-terminated (`\n`) ASCII commands:

| Command | Description |
|---|---|
| `SHOT` | Legacy base64 RGB565 screenshot (`SSBEGIN w h swap` … `SS:<y>:<b64>` … `SSEND`) |
| `RSHOT` | Fast PackBits-style RLE binary RGB565 frame dump (`RSH1` 14-byte header + RLE payload; ~10–12 FPS over USB) |
| `TAP x y` | Inject an 80 ms tap at display coordinates `(x, y)` (`0..319`, `0..479`) |
| `LONG x y` | Inject a 900 ms long-press at `(x, y)` |
| `SWIPE x1 y1 x2 y2 ms` | Inject a smooth interpolated drag from `(x1, y1)` to `(x2, y2)` over `ms` milliseconds |
| `HIT x y` | Print the LVGL widget hierarchy at `(x, y)` for debugging hitboxes |
| `AUDON` / `AUDON 2` | Allocate a lazy 512 KB PSRAM ring buffer and start tapping all I2S audio (`1` = mono, `2` = stereo). Replies `AUDOK <rate> <ch>` |
| `AUDPULL` | Drain buffered 16-bit signed LE PCM samples (`AUD1` 14-byte header: magic + `uint32 rate` + `uint8 ch` + `uint8 bits` + `uint32 bytes` + PCM payload) |
| `AUDOFF` | Stop tapping audio and free the 512 KB PSRAM ring buffer. Replies `AUDOFF` |

### Privacy Tip When Recording Public Demos
Before recording demos to share online, pull down the **Control Center** and toggle **Wi-Fi OFF** so your Wi-Fi SSID never appears on the Home Screen, and avoid opening personal apps (Messages, Phone, Contacts, Mail, Photos Gallery, About/Diagnostics).

---

## 5. Returning to Standard Release
When you finish recording, open the **[Web Flasher](https://juricallo44-lang.github.io/PocketLumeOS/)**, choose **Phone (Standard)**, leave **"Erase device?"** unticked, and click **Connect** (or run `pio run -e es3c35p -t upload`). All your data stays preserved and DevTools USB access is completely removed (0 bytes in release builds).
