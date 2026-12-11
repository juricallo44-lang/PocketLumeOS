// board_pins.h — hardware board profiles for PocketlumeOS.
// Default target is the LCDWIKI / Hosyond ES3C35P (BOARD_ES3C35P).
// Select another board via -DBOARD_<NAME> in platformio.ini; any individual
// macro can also be overridden with -D build flags.
#pragma once

// Display driver selectors
#define LCD_DRV_ST77922   0
#define LCD_DRV_AXS15231B 1
#define LCD_DRV_ST7796    2
#define LCD_DRV_ILI9488   3

// SD card interface selectors
#define SD_MODE_MMC_4BIT 0
#define SD_MODE_MMC_1BIT 1
#define SD_MODE_SPI      2

// Touch map indices (must match TouchDriver.cpp)
#define TOUCH_MAP_ST7123    0
#define TOUCH_MAP_FOCALTECH 1
#define TOUCH_MAP_SITRONIX  2
#define TOUCH_MAP_GT911     3
#define TOUCH_MAP_AXS15231B 4

// ============================================================================
// Board Profiles
// ============================================================================

#if defined(BOARD_JC3248W535)
// Guition / Sunton JC3248W535 (ESP32-S3-N16R8, 3.5" 320x480 QSPI AXS15231B)
#define BOARD_NAME "JC3248W535"
#define BOARD_LCD_DRIVER LCD_DRV_AXS15231B
#define BOARD_SD_MODE SD_MODE_MMC_1BIT
#define BOARD_HAS_ES8311 0
#define BOARD_HAS_TCA9554 0

#define LCD_CS   45
#define LCD_SCLK 47
#define LCD_D0   21
#define LCD_D1   48
#define LCD_D2   40
#define LCD_D3   39
#define LCD_RST  -1
#define LCD_BL   1
#ifndef LCD_QSPI_HZ
#define LCD_QSPI_HZ 40000000
#endif
#ifndef LCD_INVERT
#define LCD_INVERT 0
#endif
#ifndef LCD_BGR
#define LCD_BGR 0
#endif

#define I2C_SDA 4
#define I2C_SCL 8
#define I2C_HZ  400000

#define TOUCH_RST          -1
#define TOUCH_INT          3
#define TOUCH_ADDR_PRIMARY  0x3B
#define TOUCH_ADDR_FALLBACK 0x38
#ifndef TOUCH_MAP_DEFAULT
#define TOUCH_MAP_DEFAULT TOUCH_MAP_AXS15231B
#endif

#define ES8311_ADDR -1
#define I2S_MCLK    -1
#define I2S_BCLK    42
#define I2S_LRCK    2
#define I2S_DOUT    41
#define I2S_DIN     -1
#define AMP_EN      -1
#define AMP_ON_LEVEL  0
#define AMP_OFF_LEVEL 1

#define RGB_LED_PIN -1
#define BAT_ADC     5
#define BOOT_BTN    0

#define SD_CLK 12
#define SD_CMD 11
#define SD_D0  13
#define SD_D1  -1
#define SD_D2  -1
#define SD_D3  -1

#elif defined(BOARD_WAVESHARE_S3_35)
// Waveshare ESP32-S3-Touch-LCD-3.5 (ESP32-S3R8, 3.5" 320x480 SPI ST7796 + FT6336 + ES8311 + TCA9554)
#define BOARD_NAME "Waveshare S3-3.5"
#define BOARD_LCD_DRIVER LCD_DRV_ST7796
#define BOARD_SD_MODE SD_MODE_MMC_1BIT
#define BOARD_HAS_ES8311 1
#define BOARD_HAS_TCA9554 1
#define TCA9554_ADDR       0x20
#define TCA9554_LCD_RST_BIT 1
#define TCA9554_LCD_CS_BIT  2

#define LCD_CS   -1 // held active via TCA9554 EXIO2
#define LCD_DC   3
#define LCD_SCLK 5
#define LCD_MOSI 1
#define LCD_MISO 2
#define LCD_RST  -1 // pulsed via TCA9554 EXIO1
#define LCD_BL   6
#ifndef LCD_SPI_HZ
#define LCD_SPI_HZ 40000000
#endif
#ifndef LCD_INVERT
#define LCD_INVERT 1
#endif
#ifndef LCD_BGR
#define LCD_BGR 0
#endif

#define I2C_SDA 8
#define I2C_SCL 7
#define I2C_HZ  400000

#define TOUCH_RST          -1
#define TOUCH_INT          -1
#define TOUCH_ADDR_PRIMARY  0x38
#define TOUCH_ADDR_FALLBACK 0x5D
#ifndef TOUCH_MAP_DEFAULT
#define TOUCH_MAP_DEFAULT TOUCH_MAP_FOCALTECH
#endif

#define ES8311_ADDR 0x18
#define I2S_MCLK    12
#define I2S_BCLK    13
#define I2S_LRCK    15
#define I2S_DOUT    16
#define I2S_DIN     14
#define AMP_EN      -1
#define AMP_ON_LEVEL  0
#define AMP_OFF_LEVEL 1

#define RGB_LED_PIN -1
#define BAT_ADC     -1 // managed via AXP2101 PMIC
#define BOOT_BTN    0

#define SD_CLK 11
#define SD_CMD 10
#define SD_D0  9
#define SD_D1  -1
#define SD_D2  -1
#define SD_D3  -1

#elif defined(BOARD_CYD_S3_3248S035)
// Sunton / Generic 3.5" ESP32-S3 CYD (320x480 SPI ST7796 + GT911 capacitive touch)
#define BOARD_NAME "CYD S3-3248S035"
#define BOARD_LCD_DRIVER LCD_DRV_ST7796
#define BOARD_SD_MODE SD_MODE_MMC_1BIT
#define BOARD_HAS_ES8311 0
#define BOARD_HAS_TCA9554 0

#define LCD_CS   10
#define LCD_DC   9
#define LCD_SCLK 12
#define LCD_MOSI 11
#define LCD_MISO 13
#define LCD_RST  14
#define LCD_BL   46
#ifndef LCD_SPI_HZ
#define LCD_SPI_HZ 40000000
#endif
#ifndef LCD_INVERT
#define LCD_INVERT 1
#endif
#ifndef LCD_BGR
#define LCD_BGR 0
#endif

#define I2C_SDA 8
#define I2C_SCL 7
#define I2C_HZ  400000

#define TOUCH_RST          38
#define TOUCH_INT          4
#define TOUCH_ADDR_PRIMARY  0x5D
#define TOUCH_ADDR_FALLBACK 0x14
#ifndef TOUCH_MAP_DEFAULT
#define TOUCH_MAP_DEFAULT TOUCH_MAP_GT911
#endif

#define ES8311_ADDR -1
#define I2S_MCLK    -1
#define I2S_BCLK    18
#define I2S_LRCK    17
#define I2S_DOUT    16
#define I2S_DIN     -1
#define AMP_EN      -1
#define AMP_ON_LEVEL  0
#define AMP_OFF_LEVEL 1

#define RGB_LED_PIN 48
#define BAT_ADC     1
#define BOOT_BTN    0

#define SD_CLK 39
#define SD_CMD 40
#define SD_D0  41
#define SD_D1  -1
#define SD_D2  -1
#define SD_D3  -1

#elif defined(BOARD_S3_DEVKIT_ST7796) || defined(BOARD_S3_DEVKIT_ILI9488)
// Generic ESP32-S3 DevKitC-1 + 3.5" 320x480 SPI TFT (ST7796 or ILI9488)
// Supports both I2C capacitive (FT6336/GT911) and SPI resistive (XPT2046) touch,
// SPI microSD slot, and optional MAX98357A I2S speaker.
#if defined(BOARD_S3_DEVKIT_ILI9488)
#define BOARD_NAME "S3 DevKit ILI9488"
#define BOARD_LCD_DRIVER LCD_DRV_ILI9488
#else
#define BOARD_NAME "S3 DevKit ST7796"
#define BOARD_LCD_DRIVER LCD_DRV_ST7796
#endif
#define BOARD_SD_MODE SD_MODE_SPI
#define BOARD_HAS_ES8311 0
#define BOARD_HAS_TCA9554 0

#ifndef LCD_CS
#define LCD_CS   10
#endif
#ifndef LCD_DC
#define LCD_DC   9
#endif
#ifndef LCD_SCLK
#define LCD_SCLK 12
#endif
#ifndef LCD_MOSI
#define LCD_MOSI 11
#endif
#ifndef LCD_MISO
#define LCD_MISO 13
#endif
#ifndef LCD_RST
#define LCD_RST  14
#endif
#ifndef LCD_BL
#define LCD_BL   21
#endif
#ifndef LCD_SPI_HZ
#define LCD_SPI_HZ 40000000
#endif
#ifndef LCD_INVERT
#define LCD_INVERT 0
#endif
#ifndef LCD_BGR
#define LCD_BGR 0
#endif

#ifndef I2C_SDA
#define I2C_SDA 8
#endif
#ifndef I2C_SCL
#define I2C_SCL 7
#endif
#define I2C_HZ  400000

#define TOUCH_RST          -1
#define TOUCH_INT          5
#define TOUCH_ADDR_PRIMARY  0x38
#define TOUCH_ADDR_FALLBACK 0x5D
#ifndef TOUCH_MAP_DEFAULT
#define TOUCH_MAP_DEFAULT TOUCH_MAP_FOCALTECH
#endif
// Resistive XPT2046 fallback (auto-enabled if no I2C capacitive touch responds)
#ifndef TOUCH_XPT2046_CS
#define TOUCH_XPT2046_CS   6
#endif
#ifndef TOUCH_XPT2046_CLK
#define TOUCH_XPT2046_CLK  LCD_SCLK
#endif
#ifndef TOUCH_XPT2046_MOSI
#define TOUCH_XPT2046_MOSI LCD_MOSI
#endif
#ifndef TOUCH_XPT2046_MISO
#define TOUCH_XPT2046_MISO LCD_MISO
#endif

#define ES8311_ADDR -1
#define I2S_MCLK    -1
#define I2S_BCLK    18
#define I2S_LRCK    17
#define I2S_DOUT    16
#define I2S_DIN     -1
#define AMP_EN      -1
#define AMP_ON_LEVEL  0
#define AMP_OFF_LEVEL 1

#define RGB_LED_PIN 48
#define BAT_ADC     -1
#define BOOT_BTN    0

#ifndef SD_SPI_CS
#define SD_SPI_CS   4
#endif
#ifndef SD_SPI_SCK
#define SD_SPI_SCK  39
#endif
#ifndef SD_SPI_MOSI
#define SD_SPI_MOSI 40
#endif
#ifndef SD_SPI_MISO
#define SD_SPI_MISO 41
#endif
#define SD_CLK -1
#define SD_CMD -1
#define SD_D0  -1
#define SD_D1  -1
#define SD_D2  -1
#define SD_D3  -1

#else
// Default: LCDWIKI / Hosyond ES3C35P (ESP32-S3-N16R8, ST77922 QSPI, ST7123, ES8311)
#define BOARD_ES3C35P 1
#define BOARD_NAME "ES3C35P"
#define BOARD_LCD_DRIVER LCD_DRV_ST77922
#define BOARD_SD_MODE SD_MODE_MMC_4BIT
#define BOARD_HAS_ES8311 1
#define BOARD_HAS_TCA9554 0

#define LCD_CS   10
#define LCD_SCLK 12
#define LCD_D0   11
#define LCD_D1   13
#define LCD_D2   14
#define LCD_D3   9
#define LCD_RST  -1 // tied to EN / CHIP_PU: software reset 0x01 only
#define LCD_BL   41 // high = on, LEDC PWM
#ifndef LCD_QSPI_HZ
#define LCD_QSPI_HZ 40000000
#endif
#ifndef LCD_INVERT // IPS glass normally needs INVON
#define LCD_INVERT 1
#endif
#ifndef LCD_BGR
#define LCD_BGR 0
#endif

#define I2C_SDA 38
#define I2C_SCL 39
#define I2C_HZ  400000

#define TOUCH_RST          48
#define TOUCH_INT          47
#define TOUCH_ADDR_PRIMARY  0x55
#define TOUCH_ADDR_FALLBACK 0x38
#ifndef TOUCH_MAP_DEFAULT
#define TOUCH_MAP_DEFAULT TOUCH_MAP_ST7123
#endif

#define ES8311_ADDR 0x18
#define I2S_MCLK    17
#define I2S_BCLK    18
#define I2S_LRCK    21
#define I2S_DOUT    15 // to codec DAC
#define I2S_DIN     16 // from codec ADC (mic)
#define AMP_EN      1  // SC8002B shutdown: LOW = amp ON, HIGH = muted
#define AMP_ON_LEVEL  0
#define AMP_OFF_LEVEL 1

#define RGB_LED_PIN 40
#define BAT_ADC     8 // 100K/100K divider: Vbat = 2 x Vpin
#define BOOT_BTN    0

#define SD_CLK 5
#define SD_CMD 4
#define SD_D0  6
#define SD_D1  7
#define SD_D2  2
#define SD_D3  3
#endif

// ============================================================================
// Common Defaults
// ============================================================================
#ifndef LCD_WIDTH
#define LCD_WIDTH 320
#endif
#ifndef LCD_HEIGHT
#define LCD_HEIGHT 480
#endif
#ifndef LCD_COL_OFFSET
#define LCD_COL_OFFSET 0
#endif
#ifndef LCD_ROW_OFFSET
#define LCD_ROW_OFFSET 0
#endif
#ifndef LCD_INIT_VARIANT
#define LCD_INIT_VARIANT 0
#endif
#define LCD_INIT_VARIANT_COUNT 3
#define LCD_BL_FREQ_HZ 20000
#define LCD_BL_RES_BITS 10
#define LCD_BL_MIN_PCT 5

#ifndef TOUCH_SWAP_XY
#define TOUCH_SWAP_XY 0
#endif
#ifndef TOUCH_INVERT_X
#define TOUCH_INVERT_X 0
#endif
#ifndef TOUCH_INVERT_Y
#define TOUCH_INVERT_Y 0
#endif
#ifndef TOUCH_XPT2046_CS
#define TOUCH_XPT2046_CS -1
#endif
#define TOUCH_INVALID_LIMIT 20

#define AUDIO_DEFAULT_RATE 16000
#ifndef LED_ORDER
#define LED_ORDER LED_COLOR_ORDER_GRB
#endif

// UI geometry
#define UI_STATUS_H  28
#define UI_HOMEBAR_H 20
#define UI_CONTENT_Y UI_STATUS_H
#define UI_CONTENT_H (LCD_HEIGHT - UI_STATUS_H - UI_HOMEBAR_H) // 432
