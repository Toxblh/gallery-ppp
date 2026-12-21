/* main.c: the executable. It links nothing but libc and libwayland-client, so main() runs a few
 * milliseconds after exec. It puts the launch snapshot on screen (splash.c) and only then loads the
 * real application (GTK and everything behind it) with dlopen.
 *   gallery-ppp [FILE...]            open the grid, or the given picture / video
 *   gallery-ppp --background         start resident without a window (for autostart)
 *   gallery-ppp --gapplication-service   the same, as started by D-Bus activation */
#define _GNU_SOURCE
#include "splash.h"
#include <dlfcn.h>
#include <fcntl.h>
#include <libgen.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define APP_ID "ru.toxblh.GalleryPPP"
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

int main(int argc, char **argv) {
	const char *e = getenv("T0_MS"); double t0 = e ? atof(e) : now_ms();
	int marks = getenv("GPPP_MARK") != NULL;
	if (marks) fprintf(stderr, "MARK main           %7.1f\n", now_ms() - t0);
	int background = 0, files = 0;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--background")) { background = 1; for (int k = i; k < argc; k++) argv[k] = argv[k + 1]; argc--; i--; argv[argc] = NULL; }
		else if (!strcmp(argv[i], "--gapplication-service")) background = 1;
		else if (argv[i][0] != '-') files++;
	}
	/* one instance holds this lock; a second start only forwards its request and must not flash a snapshot */
	const char *rt = getenv("XDG_RUNTIME_DIR"); int primary = 1;
	if (rt) {
		char lock[PATH_MAX]; snprintf(lock, sizeof lock, "%s/gallery-ppp.lock", rt);
		int fd = open(lock, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
		if (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB)) { primary = 0; close(fd); }
	}
	if (primary && !background && !files && !getenv("GPPP_NO_SPLASH")) {
		char dir[PATH_MAX]; const char *c = getenv("GPPP_CACHE"), *x = getenv("XDG_CACHE_HOME"), *h = getenv("HOME");
		if (c) snprintf(dir, sizeof dir, "%s", c); else if (x && *x) snprintf(dir, sizeof dir, "%s/gallery-ppp", x); else snprintf(dir, sizeof dir, "%s/.cache/gallery-ppp", h ? h : "");
		splash_start(dir, APP_ID, "Галерея", t0);
	}
	/* the application proper: next to the executable (build tree) or in ../lib/gallery-ppp (installed) */
	char exe[PATH_MAX], path[PATH_MAX + 64]; ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
	void *core = NULL;
	if (n > 0) {
		exe[n] = 0; char *d = dirname(exe);
		snprintf(path, sizeof path, "%s/libgallery-ppp-core.so", d); core = dlopen(path, RTLD_LAZY | RTLD_GLOBAL);
		if (!core) { snprintf(path, sizeof path, "%s/../lib/gallery-ppp/libgallery-ppp-core.so", d); core = dlopen(path, RTLD_LAZY | RTLD_GLOBAL); }
	}
	if (!core) { fprintf(stderr, "gallery-ppp: cannot load the application library: %s\n", dlerror()); splash_finish(); return 1; }
	int (*gp_main)(int, char **, double, void (*)(void), int, int) = dlsym(core, "gp_main");
	if (!gp_main) { fprintf(stderr, "gallery-ppp: %s\n", dlerror()); splash_finish(); return 1; }
	int rc = gp_main(argc, argv, t0, splash_finish, primary, primary && !background && !files);
	splash_finish();
	return rc;
}
