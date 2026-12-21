/* img.c */
#include "img.h"
#include <turbojpeg.h>
#include <stdlib.h>
#include <string.h>

static __thread tjhandle tj_dec, tj_enc;

int gp_jpeg_size(const uint8_t *buf, size_t len, int *w, int *h) {
	if (!tj_dec) tj_dec = tjInitDecompress();
	int ss, cs;
	return tjDecompressHeader3(tj_dec, buf, len, w, h, &ss, &cs) == 0;
}
uint8_t *gp_jpeg_decode(const uint8_t *buf, size_t len, int need_w, int need_h, int *w, int *h) {
	if (!tj_dec) tj_dec = tjInitDecompress();
	int fw, fh, ss, cs;
	if (tjDecompressHeader3(tj_dec, buf, len, &fw, &fh, &ss, &cs)) return NULL;
	int denom = 1;
	if (need_w > 0 && need_h > 0)
		for (int d = 8; d > 1; d /= 2) { if ((fw + d - 1) / d >= need_w && (fh + d - 1) / d >= need_h) { denom = d; break; } }
	int sw = (fw + denom - 1) / denom, sh = (fh + denom - 1) / denom;
	uint8_t *out = malloc((size_t)sw * sh * 4);
	if (!out) return NULL;
	if (tjDecompress2(tj_dec, buf, len, out, sw, sw * 4, sh, TJPF_RGBX, denom > 1 ? TJFLAG_FASTDCT : 0) && tjGetErrorCode(tj_dec) == TJERR_FATAL) { free(out); return NULL; }
	*w = sw; *h = sh;
	return out;
}
uint8_t *gp_jpeg_encode(const uint8_t *rgbx, int w, int h, int quality, size_t *len) {
	if (!tj_enc) tj_enc = tjInitCompress();
	unsigned char *out = NULL; unsigned long n = 0;
	if (tjCompress2(tj_enc, rgbx, w, w * 4, h, TJPF_RGBX, &out, &n, TJSAMP_420, quality, TJFLAG_FASTDCT)) { if (out) tjFree(out); return NULL; }
	*len = n; return out;
}
void gp_jpeg_free(uint8_t *buf) { tjFree(buf); }

/* one axis of the resampler: for every destination index the first source index and up to `taps` 8.8 weights */
typedef struct { int first, n; uint16_t w[10]; } Tap;
static void make_taps(Tap *t, int sn, int dn) {
	if (dn <= sn) { /* box filter over [i*s, (i+1)*s) */
		double s = (double)sn / dn;
		for (int i = 0; i < dn; i++) {
			double a = i * s, b = (i + 1) * s; int f = (int)a, l = (int)b; if (l >= sn) l = sn - 1; if (l - f > 9) l = f + 9;
			int sum = 0; t[i].first = f; t[i].n = l - f + 1;
			for (int k = f; k <= l; k++) { double lo = k < a ? a : k, hi = (k + 1) > b ? b : (k + 1); int w = (int)((hi - lo) / s * 256 + 0.5); if (w < 0) w = 0; t[i].w[k - f] = w; sum += w; }
			t[i].w[0] += 256 - sum; /* keep exact unity gain */
		}
	} else { /* bilinear */
		double s = (double)sn / dn;
		for (int i = 0; i < dn; i++) {
			double c = (i + 0.5) * s - 0.5; if (c < 0) c = 0; int f = (int)c; if (f > sn - 2) f = sn - 2; if (f < 0) f = 0;
			int w1 = (int)((c - f) * 256 + 0.5); if (w1 > 256) w1 = 256; if (sn < 2) { t[i].first = 0; t[i].n = 1; t[i].w[0] = 256; continue; }
			t[i].first = f; t[i].n = 2; t[i].w[0] = 256 - w1; t[i].w[1] = w1;
		}
	}
}
void gp_resize_rgbx(const uint8_t *src, int sstride, int sx, int sy, int sw, int sh, uint8_t *dst, int dstride, int dw, int dh) {
	if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;
	if (sw == dw && sh == dh) { for (int y = 0; y < dh; y++) memcpy(dst + (size_t)y * dstride, src + (size_t)(sy + y) * sstride + sx * 4, (size_t)dw * 4); return; }
	Tap *tx = malloc(sizeof(Tap) * dw), *ty = malloc(sizeof(Tap) * dh);
	uint8_t *tmp = malloc((size_t)sh * dw * 4);
	make_taps(tx, sw, dw); make_taps(ty, sh, dh);
	for (int y = 0; y < sh; y++) { /* horizontal */
		const uint8_t *s = src + (size_t)(sy + y) * sstride + sx * 4; uint8_t *d = tmp + (size_t)y * dw * 4;
		for (int x = 0; x < dw; x++) {
			const Tap *t = &tx[x]; const uint8_t *p = s + t->first * 4; unsigned r = 128, g = 128, b = 128;
			for (int k = 0; k < t->n; k++, p += 4) { unsigned w = t->w[k]; r += p[0] * w; g += p[1] * w; b += p[2] * w; }
			d[0] = r >> 8; d[1] = g >> 8; d[2] = b >> 8; d[3] = 255; d += 4;
		}
	}
	for (int y = 0; y < dh; y++) { /* vertical */
		const Tap *t = &ty[y]; uint8_t *d = dst + (size_t)y * dstride;
		for (int x = 0; x < dw; x++) {
			const uint8_t *p = tmp + ((size_t)t->first * dw + x) * 4; unsigned r = 128, g = 128, b = 128;
			for (int k = 0; k < t->n; k++, p += (size_t)dw * 4) { unsigned w = t->w[k]; r += p[0] * w; g += p[1] * w; b += p[2] * w; }
			d[0] = r >> 8; d[1] = g >> 8; d[2] = b >> 8; d[3] = 255; d += 4;
		}
	}
	free(tmp); free(tx); free(ty);
}
uint8_t *gp_orient_rgbx(uint8_t *src, int w, int h, int o, int *ow, int *oh) {
	gp_orient_size(o, w, h, ow, oh);
	if (o <= 1 || o > 8) return src;
	int W = *ow, H = *oh; uint32_t *d = malloc((size_t)W * H * 4); const uint32_t *s = (const uint32_t *)src;
	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
		int sx, sy;
		switch (o) {
		case 2: sx = w - 1 - x; sy = y; break;
		case 3: sx = w - 1 - x; sy = h - 1 - y; break;
		case 4: sx = x; sy = h - 1 - y; break;
		case 5: sx = y; sy = x; break;
		case 6: sx = y; sy = h - 1 - x; break;          /* stored rotated 90 CCW: turn clockwise */
		case 7: sx = w - 1 - y; sy = h - 1 - x; break;
		default: sx = w - 1 - y; sy = x; break;          /* 8 */
		}
		d[(size_t)y * W + x] = s[(size_t)sy * w + sx];
	}
	return (uint8_t *)d;
}
