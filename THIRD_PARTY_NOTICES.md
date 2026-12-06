# Third-party notices

PocketlumeOS itself is released under the MIT License (see `LICENSE`).

## Code adapted into this repository

Two hardware register sequences were adapted from Espressif sources licensed
under the Apache License, Version 2.0
(https://www.apache.org/licenses/LICENSE-2.0):

- `lib/Arduino_ST77922/src/Arduino_ST77922.cpp`: the "vendor" panel init
  table is converted from `vendor_specific_init_default` in Espressif's
  `esp_lcd_st77922` component (esp-iot-solution). Changed: converted to
  Arduino_GFX batch operations, and the column/row window was changed from
  532x300 to 320x480.
- `lib/es3c35p_hal/src/Es8311.cpp`: the ES8311 codec register sequence and
  clock coefficients are ported from Espressif's `es8311` driver (esp-bsp /
  esp-adf). Changed: rewritten for the Arduino `Wire` bus and reduced to the
  MCLK = 256 x fs configurations this board uses.

Copyright for those sequences: Espressif Systems (Shanghai) Co., Ltd.,
licensed under the Apache License 2.0. You may not use these files except in
compliance with that License. Unless required by applicable law or agreed to
in writing, they are distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
CONDITIONS OF ANY KIND.

## Helix AAC decoder (lib/helix_aac)

`lib/helix_aac/src` holds the RealNetworks Helix fixed-point HE-AAC decoder,
copied unmodified from `src/libhelix-aac` of
https://github.com/pschatzmann/arduino-libhelix (tag v0.9.4). Those files
are Portions Copyright (c) 1995-2005 RealNetworks, Inc. and are licensed
under the RealNetworks Public Source License (`lib/helix_aac/RPSL.txt`) or,
for RCSL licensees, the RealNetworks Community Source License
(`lib/helix_aac/RCSL.txt`); they are not under the MIT License. The small
shims next to them (`ConfigHelix.h` and `utils/`) are this project's own
(MIT). The MP3 decoder is the same Helix code, from the framework's
`esp-libhelix-mp3` component.

## Libraries downloaded at build time

These are not stored in this repository. PlatformIO downloads them when you
build, and each stays under its own license:

| Library | Source | License |
|---|---|---|
| LVGL 8.3.11 | https://github.com/lvgl/lvgl | MIT |
| ArduinoJson 7 | https://github.com/bblanchon/ArduinoJson | MIT |
| GFX Library for Arduino | https://github.com/moononournation/Arduino_GFX | see the project's repository |
| Unity (host tests) | https://github.com/ThrowTheSwitch/Unity | MIT |
| arduino-esp32 / ESP-IDF (pioarduino platform) | https://github.com/espressif/arduino-esp32 | LGPL-2.1 / Apache-2.0 |

Firmware binaries built from this project contain code from these libraries;
anyone redistributing such binaries should keep their notices too.

## Bundled content

The books, pictures, music, map outlines and sample notes the firmware creates
on first boot were written or generated for this project, or are in the
public domain. They are covered by the MIT License above.
