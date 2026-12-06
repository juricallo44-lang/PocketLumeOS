// Pixel conversions for raw camera frames (camproto kChunkRaw): the sensor's
// own pixels become RGB888 for a lossless picture file and a small RGB565
// thumbnail for the screen. Pure logic, tested on the host.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace oslogic {

// YUV 4:2:2 in Y0 U Y1 V order (two pixels share U and V) to RGB888, using
// the full-range BT.601 matrix that JPEG (JFIF) uses, so a raw picture has the
// same colours as a JPEG of the same frame. w must be even.
void yuyvToRgb888(const uint8_t *src, int w, int h, uint8_t *dst);

// RGB565 stored high byte first (the camera's and the display's order) to
// RGB888; each channel's top bits are repeated into the low bits, so pure
// white stays 255 and black stays 0.
void rgb565beToRgb888(const uint8_t *src, int w, int h, uint8_t *dst);

// Thumbnail: the average of each f x f block of an RGB888 picture as RGB565,
// high byte first. dst holds (w / f) x (h / f) pixels; a remainder is cut off.
void rgb888Thumb(const uint8_t *src, int w, int h, int f, uint8_t *dst);

// Half size, each output pixel the rounded average of a 2 x 2 block, in the
// same format as the input. dst holds (w / 2) x (h / 2) pixels. The camera node
// uses these for 160 x 120, because the OV7670 driver's own 160 x 120 mode
// gives frames of the wrong length. YUYV: w must be a multiple of 4.
void halveYuyv(const uint8_t *src, int w, int h, uint8_t *dst);
void halveRgb565be(const uint8_t *src, int w, int h, uint8_t *dst);

} // namespace oslogic
