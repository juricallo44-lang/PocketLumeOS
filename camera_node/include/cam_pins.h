// cam_pins.h — camera node board pinout profiles.
// Default target is the ESP32-S3 DevKitC-1 + parallel OV7670 (CAM_BOARD_OV7670_S3).
// Select another board via -DCAM_BOARD_<NAME> in camera_node/platformio.ini;
// any macro can also be overridden individually with -D build flags.
#pragma once

#if defined(CAM_BOARD_ESP32S3_CAM)
// Freenove / Goouuu / YD-ESP32-S3-WROOM N16R8 CAM (OV2640 / OV3660 / OV5640)
#define CAM_BOARD_NAME "ESP32-S3-CAM"
#define CAM_USE_HW_JPEG 1
#define CAM_PIN_PWDN  -1
#define CAM_PIN_RESET -1
#define CAM_PIN_XCLK  15
#define CAM_PIN_SIOD  4
#define CAM_PIN_SIOC  5
#define CAM_PIN_D0    11
#define CAM_PIN_D1    9
#define CAM_PIN_D2    8
#define CAM_PIN_D3    10
#define CAM_PIN_D4    12
#define CAM_PIN_D5    18
#define CAM_PIN_D6    17
#define CAM_PIN_D7    16
#define CAM_PIN_VSYNC 6
#define CAM_PIN_HREF  7
#define CAM_PIN_PCLK  13
#ifndef CAM_XCLK_HZ
#define CAM_XCLK_HZ 20000000
#endif
#ifndef CAM_LED_PIN
#define CAM_LED_PIN 48
#endif
#ifndef CAM_LED_RGB
#define CAM_LED_RGB 1
#endif
#ifndef CAM_PAIR_BUTTON
#define CAM_PAIR_BUTTON 0
#endif

#elif defined(CAM_BOARD_XIAO_ESP32S3)
// Seeed Studio XIAO ESP32S3 Sense (OV2640 / OV3660)
#define CAM_BOARD_NAME "XIAO-ESP32S3-Sense"
#define CAM_USE_HW_JPEG 1
#define CAM_PIN_PWDN  -1
#define CAM_PIN_RESET -1
#define CAM_PIN_XCLK  10
#define CAM_PIN_SIOD  40
#define CAM_PIN_SIOC  39
#define CAM_PIN_D0    15
#define CAM_PIN_D1    17
#define CAM_PIN_D2    18
#define CAM_PIN_D3    16
#define CAM_PIN_D4    14
#define CAM_PIN_D5    12
#define CAM_PIN_D6    11
#define CAM_PIN_D7    48
#define CAM_PIN_VSYNC 38
#define CAM_PIN_HREF  47
#define CAM_PIN_PCLK  13
#ifndef CAM_XCLK_HZ
#define CAM_XCLK_HZ 20000000
#endif
#ifndef CAM_LED_PIN
#define CAM_LED_PIN 21
#endif
#ifndef CAM_LED_RGB
#define CAM_LED_RGB 0
#endif
#ifndef CAM_LED_ACTIVE_LOW
#define CAM_LED_ACTIVE_LOW 1
#endif
#ifndef CAM_PAIR_BUTTON
#define CAM_PAIR_BUTTON 0
#endif

#elif defined(CAM_BOARD_ESP32S3_EYE)
// Espressif ESP32-S3-EYE (OV2640)
#define CAM_BOARD_NAME "ESP32-S3-EYE"
#define CAM_USE_HW_JPEG 1
#define CAM_PIN_PWDN  -1
#define CAM_PIN_RESET -1
#define CAM_PIN_XCLK  15
#define CAM_PIN_SIOD  4
#define CAM_PIN_SIOC  5
#define CAM_PIN_D0    11
#define CAM_PIN_D1    9
#define CAM_PIN_D2    8
#define CAM_PIN_D3    10
#define CAM_PIN_D4    12
#define CAM_PIN_D5    18
#define CAM_PIN_D6    17
#define CAM_PIN_D7    16
#define CAM_PIN_VSYNC 6
#define CAM_PIN_HREF  7
#define CAM_PIN_PCLK  13
#ifndef CAM_XCLK_HZ
#define CAM_XCLK_HZ 20000000
#endif
#ifndef CAM_LED_PIN
#define CAM_LED_PIN -1
#endif
#ifndef CAM_LED_RGB
#define CAM_LED_RGB 0
#endif
#ifndef CAM_PAIR_BUTTON
#define CAM_PAIR_BUTTON 0
#endif

#elif defined(CAM_BOARD_M5STACK_CAMS3)
// M5Stack Unit CamS3 (OV2640)
#define CAM_BOARD_NAME "M5Stack-CamS3"
#define CAM_USE_HW_JPEG 1
#define CAM_PIN_PWDN  -1
#define CAM_PIN_RESET 21
#define CAM_PIN_XCLK  11
#define CAM_PIN_SIOD  17
#define CAM_PIN_SIOC  41
#define CAM_PIN_D0    6
#define CAM_PIN_D1    15
#define CAM_PIN_D2    16
#define CAM_PIN_D3    7
#define CAM_PIN_D4    5
#define CAM_PIN_D5    10
#define CAM_PIN_D6    4
#define CAM_PIN_D7    13
#define CAM_PIN_VSYNC 42
#define CAM_PIN_HREF  18
#define CAM_PIN_PCLK  12
#ifndef CAM_XCLK_HZ
#define CAM_XCLK_HZ 20000000
#endif
#ifndef CAM_LED_PIN
#define CAM_LED_PIN 14
#endif
#ifndef CAM_LED_RGB
#define CAM_LED_RGB 0
#endif
#ifndef CAM_LED_ACTIVE_LOW
#define CAM_LED_ACTIVE_LOW 1
#endif
#ifndef CAM_PAIR_BUTTON
#define CAM_PAIR_BUTTON 0
#endif

#elif defined(CAM_BOARD_AI_THINKER)
// Classic AI-Thinker ESP32-CAM (ESP32 + PSRAM + OV2640)
#define CAM_BOARD_NAME "AI-Thinker-CAM"
#define CAM_USE_HW_JPEG 1
#define CAM_PIN_PWDN  32
#define CAM_PIN_RESET -1
#define CAM_PIN_XCLK  0
#define CAM_PIN_SIOD  26
#define CAM_PIN_SIOC  27
#define CAM_PIN_D0    5
#define CAM_PIN_D1    18
#define CAM_PIN_D2    19
#define CAM_PIN_D3    21
#define CAM_PIN_D4    36
#define CAM_PIN_D5    39
#define CAM_PIN_D6    34
#define CAM_PIN_D7    35
#define CAM_PIN_VSYNC 25
#define CAM_PIN_HREF  23
#define CAM_PIN_PCLK  22
#ifndef CAM_XCLK_HZ
#define CAM_XCLK_HZ 20000000
#endif
#ifndef CAM_LED_PIN
#define CAM_LED_PIN 33 // red status LED (active LOW; GPIO 4 is bright flash)
#endif
#ifndef CAM_LED_RGB
#define CAM_LED_RGB 0
#endif
#ifndef CAM_LED_ACTIVE_LOW
#define CAM_LED_ACTIVE_LOW 1
#endif
#ifndef CAM_PAIR_BUTTON
#define CAM_PAIR_BUTTON -1 // GPIO 0 is XCLK on AI-Thinker; uses 5-min boot pairing window
#endif

#elif defined(CAM_BOARD_WROVER_CAM)
// Freenove ESP32-WROVER-CAM / ESP-WROVER-KIT (ESP32 + PSRAM + OV2640)
#define CAM_BOARD_NAME "ESP32-WROVER-CAM"
#define CAM_USE_HW_JPEG 1
#define CAM_PIN_PWDN  -1
#define CAM_PIN_RESET -1
#define CAM_PIN_XCLK  21
#define CAM_PIN_SIOD  26
#define CAM_PIN_SIOC  27
#define CAM_PIN_D0    4
#define CAM_PIN_D1    5
#define CAM_PIN_D2    18
#define CAM_PIN_D3    19
#define CAM_PIN_D4    36
#define CAM_PIN_D5    39
#define CAM_PIN_D6    34
#define CAM_PIN_D7    35
#define CAM_PIN_VSYNC 25
#define CAM_PIN_HREF  23
#define CAM_PIN_PCLK  22
#ifndef CAM_XCLK_HZ
#define CAM_XCLK_HZ 20000000
#endif
#ifndef CAM_LED_PIN
#define CAM_LED_PIN 2
#endif
#ifndef CAM_LED_RGB
#define CAM_LED_RGB 0
#endif
#ifndef CAM_PAIR_BUTTON
#define CAM_PAIR_BUTTON 0
#endif

#else
// Default: ESP32-S3 DevKitC-1 + parallel OV7670 (software JPEG via esp_new_jpeg)
#define CAM_BOARD_NAME "S3-OV7670"
#ifndef CAM_USE_HW_JPEG
#define CAM_USE_HW_JPEG 0
#endif

#ifndef CAM_PIN_PWDN
#define CAM_PIN_PWDN -1
#endif
#ifndef CAM_PIN_RESET
#define CAM_PIN_RESET -1
#endif
#ifndef CAM_PIN_SIOD
#define CAM_PIN_SIOD 4
#endif
#ifndef CAM_PIN_SIOC
#define CAM_PIN_SIOC 5
#endif
#ifndef CAM_PIN_VSYNC
#define CAM_PIN_VSYNC 6
#endif
#ifndef CAM_PIN_HREF
#define CAM_PIN_HREF 7
#endif
#ifndef CAM_PIN_PCLK
#define CAM_PIN_PCLK 9
#endif
#ifndef CAM_PIN_XCLK
#define CAM_PIN_XCLK 15
#endif
#ifndef CAM_PIN_D0
#define CAM_PIN_D0 16
#endif
#ifndef CAM_PIN_D1
#define CAM_PIN_D1 17
#endif
#ifndef CAM_PIN_D2
#define CAM_PIN_D2 18
#endif
#ifndef CAM_PIN_D3
#define CAM_PIN_D3 47
#endif
#ifndef CAM_PIN_D4
#define CAM_PIN_D4 39
#endif
#ifndef CAM_PIN_D5
#define CAM_PIN_D5 40
#endif
#ifndef CAM_PIN_D6
#define CAM_PIN_D6 41
#endif
#ifndef CAM_PIN_D7
#define CAM_PIN_D7 42
#endif
#ifndef CAM_XCLK_HZ
#define CAM_XCLK_HZ 12000000
#endif
#ifndef CAM_LED_PIN
#define CAM_LED_PIN 48
#endif
#ifndef CAM_LED_RGB
#define CAM_LED_RGB 1
#endif
#ifndef CAM_PAIR_BUTTON
#define CAM_PAIR_BUTTON 0
#endif
#endif

#ifndef CAM_LED_ACTIVE_LOW
#define CAM_LED_ACTIVE_LOW 0
#endif
