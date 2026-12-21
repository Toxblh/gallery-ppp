/* exif.h: the few EXIF fields a gallery needs, parsed straight from the JPEG header */
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct {
	int found;
	int orientation;          /* 1..8, 1 when absent */
	char datetime[20];        /* "YYYY:MM:DD HH:MM:SS" (DateTimeOriginal, else DateTime) */
	char make[48], model[48], lens[64], software[48];
	double exposure;          /* seconds, 0 = unknown */
	double fnumber, focal, focal35;
	int iso, flash;           /* flash: -1 unknown, else bit 0 = fired */
	int width, height;        /* PixelXDimension/YDimension, 0 = unknown */
	int has_gps; double lat, lon, alt;
} GpExif;

/* data: beginning of a JPEG file (64 KiB is plenty); returns 1 if an Exif block was found */
int gp_exif_parse(const uint8_t *data, size_t len, GpExif *out);
/* "YYYY:MM:DD HH:MM:SS" -> local epoch seconds, 0 on failure */
int64_t gp_exif_time(const char *s);
