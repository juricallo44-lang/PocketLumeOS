# esp_new_jpeg 1.0.2 (vendored)

Espressif's JPEG encoder and decoder, from the ESP Component Registry:
https://components.espressif.com/components/espressif/esp_new_jpeg (version
1.0.2, built from espressif/esp-adf-libs commit daee964980d1). Only the
ESP32-S3 archive (`lib/esp32s3/libesp_new_jpeg.a`, SHA-256
2d08f7ed9e0e265173e2a651bf889190db8cc172fa2dff6ef63ffa8c73d24cd8), the public
headers, README, CHANGELOG and LICENSE are kept; the other chips' archives and
the test app are left out. `library.json` lets PlatformIO link the archive.

The camera node uses its encoder for every JPEG it sends: it takes the
OV7670's YUYV frames directly (`JPEG_PIXEL_FORMAT_YCbYCr`, 4:2:0). License:
the ESPRESSIF MIT License in `LICENSE` (use on Espressif products).
