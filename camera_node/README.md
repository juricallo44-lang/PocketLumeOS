# PocketlumeOS camera node

Firmware for a wireless camera: an ESP32-S3 with an OV7670 sensor. It finds
PocketlumeOS devices in range over ESP-NOW, pairs with them, and streams JPEG
frames to the Camera app.

- 320x240 (QVGA) or 160x120 (QQVGA, more frames per second)
- Software JPEG (the OV7670 has no JPEG engine) at a quality the device sets;
  the node lowers quality, then frame rate, when frames arrive late
- Snapshots at quality 90, re-sent until the device has every chunk
- Encrypted link after pairing (X25519 key exchange, ESP-NOW peer key)
- One viewer at a time; other devices get "busy"

## Hardware

- ESP32-S3 board with PSRAM (for example a DevKitC-1 N16R8 or N8R8)
- OV7670 module without FIFO (the common 18-pin board)
- Short jumper wires (under 10 cm if you can) and a 3.3 V supply

## Wiring

| OV7670 pin | ESP32-S3 GPIO | Macro in `include/cam_pins.h` |
|---|---|---|
| 3V3 | 3V3 | |
| GND | GND | |
| SIOD (SDA) | 4 | `CAM_PIN_SIOD` |
| SIOC (SCL) | 5 | `CAM_PIN_SIOC` |
| VSYNC | 6 | `CAM_PIN_VSYNC` |
| HREF | 7 | `CAM_PIN_HREF` |
| PCLK | 9 | `CAM_PIN_PCLK` |
| XCLK | 15 | `CAM_PIN_XCLK` |
| D0 | 16 | `CAM_PIN_D0` |
| D1 | 17 | `CAM_PIN_D1` |
| D2 | 18 | `CAM_PIN_D2` |
| D3 | 47 | `CAM_PIN_D3` |
| D4 | 39 | `CAM_PIN_D4` |
| D5 | 40 | `CAM_PIN_D5` |
| D6 | 41 | `CAM_PIN_D6` |
| D7 | 42 | `CAM_PIN_D7` |
| RESET | 3V3 | `CAM_PIN_RESET` (-1 = tied high) |
| PWDN | GND | `CAM_PIN_PWDN` (-1 = tied low) |

The SCCB lines need pull-ups. Most OV7670 boards have them; if yours does not,
add 4.7 kΩ from SIOD and SIOC to 3V3.

Pins are macros, so you can change them in `include/cam_pins.h` or on the
command line, for example `build_flags = -DCAM_PIN_XCLK=21`. `CAM_XCLK_HZ`
(default 12 MHz) can go up to 20 MHz with short wires.

Avoid GPIO 26–37 on boards with octal PSRAM (N8R8, N16R8): the flash and PSRAM
use them. GPIO 0, 3, 45 and 46 are strapping pins.

## Status LED

`CAM_LED_PIN` (default 48, the RGB LED on DevKitC-1 v1.0; v1.1 boards use 38)
and `CAM_LED_RGB` (1 = WS2812, 0 = plain LED). Set `CAM_LED_PIN` to -1 for none.

| LED | Meaning |
|---|---|
| Blue blink | Searching for PocketlumeOS devices |
| Blue | Found devices, not linked to a paired one |
| Green | Linked to a paired device |
| Red | Streaming or sending a snapshot |
| Fast red blink | Camera not found: check the wiring |

## Build and flash

```
pio run -d camera_node
pio run -d camera_node -t upload --upload-port COMx
pio device monitor -d camera_node
```

The node logs to the USB-to-serial port (UART0, 115200 baud). If you only use
the board's native USB port, set `-DARDUINO_USB_CDC_ON_BOOT=1` in
`camera_node/platformio.ini`.

Modules with quad PSRAM (N8R2, N4R2) need `memory_type = qio_qspi` and
`psram_type = qio` in `camera_node/platformio.ini`.

## Pairing

1. Power the node. It hops channels 1–13 and announces itself.
2. Open **Camera** on the PocketlumeOS device. The node shows up under
   **Nodes**; tap **Connect**.
3. PocketlumeOS asks "Camera node <name> wants to connect". Tap **Allow**.

A node accepts new pairings while it has none, for 5 minutes after power-on,
and for 5 minutes after a press of BOOT (`CAM_PAIR_BUTTON`, GPIO 0; -1 = none).
At other times it answers "pairing closed". It remembers up to 4 devices.

Paired devices reconnect on their own. Forget a node in **Settings > Camera**
on the device; the node removes the device too.

## Picture and radio

**Settings > Camera** on the device sets the live view size (160 x 120,
320 x 240 or 640 x 480) and quality, the photo size and format (JPEG or
lossless PNG), flip, mirror and the radio:

- **Auto** starts at 26 Mbit/s and moves between 1 and 65 Mbit/s with the
  link: down when many packets fail, up when none do.
- **Long range** stays at 1 Mbit/s: slow, but it reaches farthest.
- **Maximum speed** stays at 65 Mbit/s: the most frames per second, at short
  range.

The node and the device must run the same protocol version (2 since the
640 x 480 update): flash both.

## How it finds the device

While searching, the node spends about 200 ms on each channel. On each channel
it broadcasts a hello and sends a heartbeat to every paired device. PocketlumeOS
answers a hello on its current channel; a paired device's radio acknowledges
the heartbeat. Either locks the node to that channel. When a device joins a
Wi-Fi network its channel changes: its heartbeats report the new channel and
the node follows. After 6 s with no packet from any paired device it searches
again.

The protocol is in `lib/os_logic/include/os_logic/camproto.h`; the design
notes are in DECISIONS.md.
