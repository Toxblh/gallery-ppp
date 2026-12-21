/* img.h: JPEG decoding at reduced size (libjpeg-turbo DCT scaling) and small pixel helpers. Thread-safe. */
#pragma once
#include <stddef.h>
#include <stdint.h>

/* Decode at the smallest of the SIMD scales 1/8, 1/4, 1/2, 1 whose result is at least need_w x need_h
 * (pass 0,0 for full size). Returns malloc'ed RGBX (4 bytes per pixel, stride w*4) or NULL. */
uint8_t *gp_jpeg_decode(const uint8_t *buf, size_t len, int need_w, int need_h, int *w, int *h);
int gp_jpeg_size(const uint8_t *buf, size_t len, int *w, int *h);
/* RGBX -> JPEG; returns malloc'ed buffer (free with gp_jpeg_free) */
uint8_t *gp_jpeg_encode(const uint8_t *rgbx, int w, int h, int quality, size_t *len);
void gp_jpeg_free(uint8_t *buf);
/* Resample the crop (sx,sy,sw,sh) of src to dw x dh: box filter when shrinking, bilinear when enlarging */
void gp_resize_rgbx(const uint8_t *src, int sstride, int sx, int sy, int sw, int sh, uint8_t *dst, int dstride, int dw, int dh);
/* Apply an EXIF orientation (1..8); returns a new malloc'ed buffer (or src itself when orientation is 1) */
uint8_t *gp_orient_rgbx(uint8_t *src, int w, int h, int orient, int *ow, int *oh);
/* oriented size */
static inline void gp_orient_size(int orient, int w, int h, int *ow, int *oh) { if (orient >= 5 && orient <= 8) { *ow = h; *oh = w; } else { *ow = w; *oh = h; } }
