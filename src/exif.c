/* exif.c: minimal TIFF/EXIF reader (no dependency, bounds-checked) */
#include "exif.h"
#include <string.h>
#include <stdio.h>
#include <time.h>

typedef struct { const uint8_t *p; size_t n; int le; } Tiff;
static uint16_t r16(const Tiff *t, size_t o) { if (o + 2 > t->n) return 0; return t->le ? t->p[o] | t->p[o + 1] << 8 : t->p[o] << 8 | t->p[o + 1]; }
static uint32_t r32(const Tiff *t, size_t o) {
	if (o + 4 > t->n) return 0;
	return t->le ? (uint32_t)t->p[o] | t->p[o + 1] << 8 | t->p[o + 2] << 16 | (uint32_t)t->p[o + 3] << 24
	             : (uint32_t)t->p[o] << 24 | t->p[o + 1] << 16 | t->p[o + 2] << 8 | t->p[o + 3];
}
static const int type_size[] = { 0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8 };
/* offset of the value bytes of entry e, or 0 */
static size_t val_off(const Tiff *t, size_t e, uint16_t *type, uint32_t *count) {
	*type = r16(t, e + 2); *count = r32(t, e + 4);
	if (*type == 0 || *type > 12) return 0;
	uint64_t sz = (uint64_t)type_size[*type] * *count;
	size_t o = sz <= 4 ? e + 8 : r32(t, e + 8);
	if (o == 0 || o + sz > t->n) return 0;
	return o;
}
static double num(const Tiff *t, size_t o, uint16_t type, int i) {
	switch (type) {
	case 1: case 7: return t->p[o + i];
	case 3: return r16(t, o + 2 * i);
	case 4: return r32(t, o + 4 * i);
	case 9: return (int32_t)r32(t, o + 4 * i);
	case 5: { double d = r32(t, o + 8 * i + 4); return d ? r32(t, o + 8 * i) / d : 0; }
	case 10: { double d = (int32_t)r32(t, o + 8 * i + 4); return d ? (int32_t)r32(t, o + 8 * i) / d : 0; }
	}
	return 0;
}
static void str(const Tiff *t, size_t o, uint32_t count, char *dst, size_t cap) {
	size_t n = count < cap - 1 ? count : cap - 1;
	memcpy(dst, t->p + o, n); dst[n] = 0;
	for (size_t i = strlen(dst); i > 0 && (dst[i - 1] == ' ' || dst[i - 1] == '\n'); i--) dst[i - 1] = 0;
}
static void ifd(const Tiff *t, size_t off, int kind /* 0 main, 1 exif, 2 gps */, GpExif *x, int depth) {
	if (depth > 3 || off == 0 || off + 2 > t->n) return;
	int n = r16(t, off);
	double lat[3] = {0}, lon[3] = {0}; char latref = 0, lonref = 0; int have_lat = 0, have_lon = 0;
	for (int i = 0; i < n; i++) {
		size_t e = off + 2 + 12 * (size_t)i;
		if (e + 12 > t->n) break;
		uint16_t tag = r16(t, e), type; uint32_t count;
		size_t o = val_off(t, e, &type, &count);
		if (!o) continue;
		if (kind == 0) switch (tag) {
			case 0x010f: if (type == 2) str(t, o, count, x->make, sizeof x->make); break;
			case 0x0110: if (type == 2) str(t, o, count, x->model, sizeof x->model); break;
			case 0x0131: if (type == 2) str(t, o, count, x->software, sizeof x->software); break;
			case 0x0112: { int v = (int)num(t, o, type, 0); if (v >= 1 && v <= 8) x->orientation = v; } break;
			case 0x0132: if (type == 2 && !x->datetime[0]) str(t, o, count, x->datetime, sizeof x->datetime); break;
			case 0x8769: ifd(t, r32(t, e + 8), 1, x, depth + 1); break;
			case 0x8825: ifd(t, r32(t, e + 8), 2, x, depth + 1); break;
		} else if (kind == 1) switch (tag) {
			case 0x9003: if (type == 2) str(t, o, count, x->datetime, sizeof x->datetime); break;
			case 0x829a: x->exposure = num(t, o, type, 0); break;
			case 0x829d: x->fnumber = num(t, o, type, 0); break;
			case 0x8827: x->iso = (int)num(t, o, type, 0); break;
			case 0x920a: x->focal = num(t, o, type, 0); break;
			case 0xa405: x->focal35 = num(t, o, type, 0); break;
			case 0x9209: x->flash = (int)num(t, o, type, 0); break;
			case 0xa002: x->width = (int)num(t, o, type, 0); break;
			case 0xa003: x->height = (int)num(t, o, type, 0); break;
			case 0xa434: if (type == 2) str(t, o, count, x->lens, sizeof x->lens); break;
		} else switch (tag) {
			case 1: latref = (char)t->p[o]; break;
			case 3: lonref = (char)t->p[o]; break;
			case 2: if (type == 5 && count == 3) { for (int k = 0; k < 3; k++) lat[k] = num(t, o, type, k); have_lat = 1; } break;
			case 4: if (type == 5 && count == 3) { for (int k = 0; k < 3; k++) lon[k] = num(t, o, type, k); have_lon = 1; } break;
			case 6: x->alt = num(t, o, type, 0); break;
		}
	}
	if (kind == 2 && have_lat && have_lon) {
		x->lat = (lat[0] + lat[1] / 60 + lat[2] / 3600) * (latref == 'S' ? -1 : 1);
		x->lon = (lon[0] + lon[1] / 60 + lon[2] / 3600) * (lonref == 'W' ? -1 : 1);
		x->has_gps = x->lat != 0 || x->lon != 0;
	}
}
int gp_exif_parse(const uint8_t *d, size_t len, GpExif *x) {
	memset(x, 0, sizeof *x); x->orientation = 1; x->flash = -1;
	if (len < 4 || d[0] != 0xff || d[1] != 0xd8) return 0;
	size_t o = 2;
	while (o + 4 <= len) {
		if (d[o] != 0xff) break;
		uint8_t m = d[o + 1];
		if (m == 0xda || m == 0xd9) break;
		size_t seg = (size_t)d[o + 2] << 8 | d[o + 3];
		if (seg < 2 || o + 2 + seg > len) break;
		if (m == 0xe1 && seg >= 16 && !memcmp(d + o + 4, "Exif\0\0", 6)) {
			Tiff t = { d + o + 10, seg - 8, 0 };
			if (t.n < 8) return 0;
			if (t.p[0] == 'I' && t.p[1] == 'I') t.le = 1; else if (t.p[0] == 'M' && t.p[1] == 'M') t.le = 0; else return 0;
			if (r16(&t, 2) != 42) return 0;
			ifd(&t, r32(&t, 4), 0, x, 0);
			x->found = 1;
			return 1;
		}
		o += 2 + seg;
	}
	return 0;
}
int64_t gp_exif_time(const char *s) {
	struct tm tm = {0}; int Y, M, D, h, m, sec;
	if (!s || sscanf(s, "%d:%d:%d %d:%d:%d", &Y, &M, &D, &h, &m, &sec) != 6 || Y < 1971 || M < 1 || M > 12 || D < 1 || D > 31) return 0;
	tm.tm_year = Y - 1900; tm.tm_mon = M - 1; tm.tm_mday = D; tm.tm_hour = h; tm.tm_min = m; tm.tm_sec = sec; tm.tm_isdst = -1;
	time_t t = mktime(&tm);
	return t == (time_t)-1 ? 0 : (int64_t)t;
}
