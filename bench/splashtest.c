/* splashtest.c: write a test snapshot (gradient) and show it; `splashtest make W H LW LH` / `splashtest show SEC` */
#include "../src/splash.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
int main(int argc, char **argv) {
	const char *e = getenv("T0_MS"); double t0 = e ? atof(e) : now_ms();
	if (argc > 5 && !strcmp(argv[1], "make")) {
		SnapHeader h = { SNAP_MAGIC, atoi(argv[2]), atoi(argv[3]), atoi(argv[2]) * 4, atoi(argv[4]), atoi(argv[5]), 210, 0 };
		FILE *f = fopen("/tmp/gppp-test.snap", "wb"); fwrite(&h, sizeof h, 1, f); fseek(f, SNAP_DATA_OFFSET, SEEK_SET);
		for (unsigned y = 0; y < h.height; y++) for (unsigned x = 0; x < h.width; x++) { unsigned p = 0xff000000 | ((x * 255 / h.width) << 16) | ((y * 255 / h.height) << 8) | 0x40; fwrite(&p, 4, 1, f); }
		fclose(f); return 0;
	}
	fprintf(stderr, "MARK main           %7.1f\n", now_ms() - t0);
	setenv("GPPP_MARK", "1", 1);
	if (splash_start("/tmp/gppp-test.snap", "ru.toxblh.GalleryPPP", "Галерея", t0)) return 1;
	usleep(atof(argc > 2 ? argv[2] : "2") * 1e6);
	splash_finish();
	return 0;
}
