/* gen.c: N test pictures for the scrolling benchmark: 1024x768 JPEGs, each a different colour with its
 * number drawn large, modification times spread over about three years (several per day).
 *   gen DIR N */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <time.h>
#include <turbojpeg.h>

#define W 1024
#define H 768
static unsigned char img[W * H * 3];
static const unsigned char seg[10] = { 0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f };
static void rect(int x, int y, int w, int h, int r, int g, int b) {
	for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) if (i >= 0 && i < W && j >= 0 && j < H) { unsigned char *p = img + (j * W + i) * 3; p[0] = r; p[1] = g; p[2] = b; }
}
static void digit(int d, int x, int y, int s) {
	int t = s / 5, m = seg[d];
	if (m & 1) rect(x + t, y, s - 2 * t, t, 255, 255, 255);
	if (m & 2) rect(x + s - t, y + t, t, s - t, 255, 255, 255);
	if (m & 4) rect(x + s - t, y + s + t, t, s - t, 255, 255, 255);
	if (m & 8) rect(x + t, y + 2 * s, s - 2 * t, t, 255, 255, 255);
	if (m & 16) rect(x, y + s + t, t, s - t, 255, 255, 255);
	if (m & 32) rect(x, y + t, t, s - t, 255, 255, 255);
	if (m & 64) rect(x + t, y + s, s - 2 * t, t, 255, 255, 255);
}
int main(int argc, char **argv) {
	if (argc < 3) return 2;
	int n = atoi(argv[2]); mkdir(argv[1], 0755);
	tjhandle tj = tjInitCompress(); time_t now = time(NULL); unsigned seed = 12345;
	for (int k = 0; k < n; k++) {
		seed = seed * 1103515245u + 12345u; int r0 = seed >> 8 & 255, g0 = seed >> 16 & 255, b0 = seed >> 24 & 255;
		for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) { unsigned char *p = img + (y * W + x) * 3; int n8 = ((x * 7 + y * 13 + k) ^ (x * y >> 6)) & 31; p[0] = (r0 * (H - y) + 40 * y) / H + n8 / 2; p[1] = (g0 * (W - x) + 60 * x) / W + n8 / 2; p[2] = (b0 * y + 80 * (H - y)) / H + n8 / 2; }
		rect(40 + (k * 37) % 600, 60 + (k * 91) % 300, 180, 180, 255 - r0, 255 - g0, 255 - b0);
		char num[16]; int len = snprintf(num, sizeof num, "%d", k);
		for (int i = 0; i < len; i++) digit(num[i] - '0', 180 + i * 150, 230, 120);
		unsigned char *out = NULL; unsigned long size = 0;
		tjCompress2(tj, img, W, 0, H, TJPF_RGB, &out, &size, TJSAMP_420, 85, 0);
		char path[4096]; snprintf(path, sizeof path, "%s/TEST_%05d.jpg", argv[1], k);
		FILE *f = fopen(path, "wb"); if (!f) { perror(path); return 1; }
		fwrite(out, 1, size, f); fclose(f); tjFree(out);
		struct timespec ts[2] = { { now - (time_t)k * 19000 - 60, 0 }, { now - (time_t)k * 19000 - 60, 0 } }; /* 4-5 a day, about 3 years for 5000 */
		utimensat(AT_FDCWD, path, ts, 0);
	}
	return 0;
}
