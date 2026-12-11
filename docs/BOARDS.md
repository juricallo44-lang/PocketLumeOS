# PocketlumeOS Supported Boards & Ports

PocketlumeOS ships ready-to-build PlatformIO environments for **6 ESP32-S3 Phone boards** and **7 ESP32 / ESP32-S3 Camera Node boards**. Any Camera Node pairs and streams seamlessly over encrypted ESP-NOW to any PocketlumeOS Phone board.

---

## 1. PocketlumeOS Phone Boards (`platformio.ini`)

> **Hardware requirements:** ESP32-S3 with **8 MB PSRAM** and **16 MB Flash** + 320×480 portrait touchscreen. Classic ESP32-WROOM-32 CYDs (e.g., 2.8" `ESP32-2432S028R`, 4 MB Flash / 0 PSRAM) do not have enough flash or RAM for the full 49-app OS.

| PlatformIO Env | Board | Display (320×480) | Touch | Audio | SD Card | Build Command |
|---|---|---|---|---|---|---|
| `es3c35p` *(default)* | LCDWIKI / Hosyond **ES3C35P** | ST77922 (QSPI) | ST7123 (I2C) | ES8311 + SC8002B | 4-bit SD_MMC | `pio run -e es3c35p` |
| `jc3248w535` | Guition / Sunton **JC3248W535** | AXS15231B (QSPI) | AXS15231B (I2C `0x3B`) | Direct I2S DAC (NS4168) | 1-bit SD_MMC | `pio run -e jc3248w535` |
| `waveshare_s3_35` | Waveshare **ESP32-S3-Touch-LCD-3.5** | ST7796 (SPI + TCA9554) | FT6336 (I2C `0x38`) | ES8311 codec | 1-bit SD_MMC | `pio run -e waveshare_s3_35` |
| `cyd_s3_3248s035` | Sunton / Generic **3.5" ESP32-S3 CYD** | ST7796 (SPI) | GT911 (I2C `0x5D`/`0x14`) | Direct I2S DAC | 1-bit SD_MMC | `pio run -e cyd_s3_3248s035` |
| `s3_devkit_st7796` | **ESP32-S3 DevKitC-1** + 3.5" ST7796 DIY | ST7796 (SPI) | FT6336 / GT911 **or** XPT2046 resistive | Optional MAX98357A I2S | SPI SD | `pio run -e s3_devkit_st7796` |
| `s3_devkit_ili9488` | **ESP32-S3 DevKitC-1** + 3.5" ILI9488 DIY | ILI9488 (SPI) | FT6336 / GT911 **or** XPT2046 resistive | Optional MAX98357A I2S | SPI SD | `pio run -e s3_devkit_ili9488` |

### Flash any Phone board
```bash
pio run -e <env_name> -t upload
```

### DIY DevKit Default Pinout (`s3_devkit_st7796` / `s3_devkit_ili9488`)
All pins live in [`lib/es3c35p_hal/include/board_pins.h`](../lib/es3c35p_hal/include/board_pins.h) and can be overridden with `-D` build flags:
- **SPI Display:** `CS=10, DC=9, SCLK=12, MOSI=11, MISO=13, RST=14, BL=21`
- **Touch (auto-detects I2C capacitive first, then XPT2046 SPI resistive):**
  - Capacitive I2C (`FT6336` `0x38` / `GT911` `0x5D`): `SDA=8, SCL=7, INT=5`
  - Resistive SPI (`XPT2046`): `T_CS=6, T_IRQ=5` (shares `SCLK/MOSI/MISO`) — calibrate anytime in **Settings → Display → Touch calibration**
- **SPI microSD:** `CS=4, SCK=39, MOSI=40, MISO=41`
- **I2S Speaker (optional MAX98357A):** `BCLK=18, LRCK=17, DOUT=16` (software volume control built in)
- **RGB LED:** `GPIO 48` (DevKitC-1 onboard NeoPixel)

---

## 2. PocketlumeOS Camera Node Boards (`camera_node/platformio.ini`)

All camera nodes run the exact same encrypted ESP-NOW discovery, pairing, adaptive-bitrate streaming, and snapshot protocol. OV2640 / OV3660 / OV5640 boards use on-sensor **hardware JPEG** (`CAM_USE_HW_JPEG=1`) for fast, low-CPU streaming.

| PlatformIO Env | Board | MCU | Sensor | JPEG Engine | Build Command |
|---|---|---|---|---|---|
| `camera_node` *(default)* | ESP32-S3 DevKitC-1 + OV7670 | ESP32-S3 | OV7670 | Software (`esp_new_jpeg`) | `pio run -d camera_node` |
| `esp32s3_cam` | **Freenove / Goouuu / YD-ESP32-S3-WROOM CAM** | ESP32-S3 | OV2640 / OV3660 / OV5640 | Hardware JPEG | `pio run -d camera_node -e esp32s3_cam` |
| `xiao_esp32s3_sense` | **Seeed Studio XIAO ESP32S3 Sense** | ESP32-S3 | OV2640 / OV3660 | Hardware JPEG | `pio run -d camera_node -e xiao_esp32s3_sense` |
| `esp32s3_eye` | **Espressif ESP32-S3-EYE** | ESP32-S3 | OV2640 | Hardware JPEG | `pio run -d camera_node -e esp32s3_eye` |
| `m5stack_cams3` | **M5Stack Unit CamS3** | ESP32-S3 | OV2640 | Hardware JPEG | `pio run -d camera_node -e m5stack_cams3` |
| `esp32_cam_aithinker` | **AI-Thinker ESP32-CAM** | ESP32 | OV2640 | Hardware JPEG | `pio run -d camera_node -e esp32_cam_aithinker` |
| `esp32_wrover_cam` | **Freenove ESP32-WROVER-CAM / WROVER-KIT** | ESP32 | OV2640 | Hardware JPEG | `pio run -d camera_node -e esp32_wrover_cam` |

### Flash any Camera Node board
```bash
pio run -d camera_node -e <env_name> -t upload
```

> **Note on AI-Thinker ESP32-CAM:** `GPIO 0` is wired to the camera `XCLK` pin, so the physical pairing button is disabled (`CAM_PAIR_BUTTON=-1`). Power on the camera and pair from PocketlumeOS within the automatic 5-minute boot pairing window.
