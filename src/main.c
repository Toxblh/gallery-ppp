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

/* Another instance is running: hand the request to it over the session bus and leave. Only GIO is
 * loaded for this (about 15 ms), not GTK. Returns 0 if that did not work; the normal path then runs. */
static int forward(int argc, char **argv) {
	void *gio = dlopen("libgio-2.0.so.0", RTLD_LAZY | RTLD_GLOBAL);
	if (!gio) return 0;
#define SYM(ret, name, ...) ret (*name)(__VA_ARGS__) = dlsym(gio, #name); if (!name) return 0
	SYM(void *, g_bus_get_sync, int, void *, void *);
	SYM(void *, g_dbus_connection_call_sync, void *, const char *, const char *, const char *, const char *, void *, void *, int, int, void *, void *);
	SYM(void *, g_variant_builder_new, const void *);
	SYM(void, g_variant_builder_add_value, void *, void *);
	SYM(void *, g_variant_builder_end, void *);
	SYM(void *, g_variant_new_string, const char *);
	SYM(void *, g_variant_new_variant, void *);
	SYM(void *, g_variant_new_dict_entry, void *, void *);
	SYM(void *, g_variant_new_tuple, void **, unsigned long);
	SYM(char *, g_filename_to_uri, const char *, const char *, void *);
	void *bus = g_bus_get_sync(2 /* session */, NULL, NULL);
	if (!bus) return 0;
	void *pd = g_variant_builder_new("a{sv}"), *uris = g_variant_builder_new("as"); int n = 0;
	const char *token = getenv("XDG_ACTIVATION_TOKEN");
	if (token) g_variant_builder_add_value(pd, g_variant_new_dict_entry(g_variant_new_string("activation-token"), g_variant_new_variant(g_variant_new_string(token))));
	for (int i = 1; i < argc; i++) {
		if (argv[i][0] == '-') continue;
		char real[PATH_MAX]; char *uri = strstr(argv[i], "://") ? strdup(argv[i]) : g_filename_to_uri(realpath(argv[i], real) ? real : argv[i], NULL, NULL);
		if (uri) { g_variant_builder_add_value(uris, g_variant_new_string(uri)); n++; }
	}
	void *args[2], *tuple;
	if (n) { args[0] = g_variant_builder_end(uris); args[1] = g_variant_builder_end(pd); tuple = g_variant_new_tuple(args, 2); }
	else { args[0] = g_variant_builder_end(pd); tuple = g_variant_new_tuple(args, 1); }
	return g_dbus_connection_call_sync(bus, APP_ID, "/ru/toxblh/GalleryPPP", "org.freedesktop.Application", n ? "Open" : "Activate", tuple, NULL, 0, 3000, NULL, NULL) != NULL;
}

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
	if (!primary && !background && forward(argc, argv)) return 0;
	/* the application proper: next to the executable (build tree) or in the installed library directory */
	char exe[PATH_MAX], path[PATH_MAX + 64]; ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
	void *core = NULL;
	if (n > 0) {
		exe[n] = 0; char *d = dirname(exe);
		snprintf(path, sizeof path, "%s/libgallery-ppp-core.so", d); core = dlopen(path, RTLD_LAZY | RTLD_GLOBAL);
		if (!core) { snprintf(path, sizeof path, "%s/libgallery-ppp-core.so", CORE_DIR); core = dlopen(path, RTLD_LAZY | RTLD_GLOBAL); }
	}
	if (!core) { fprintf(stderr, "gallery-ppp: cannot load the application library: %s\n", dlerror()); splash_finish(); return 1; }
	int (*gp_main)(int, char **, double, void (*)(void), int, int) = dlsym(core, "gp_main");
	if (!gp_main) { fprintf(stderr, "gallery-ppp: %s\n", dlerror()); splash_finish(); return 1; }
	int rc = gp_main(argc, argv, t0, splash_finish, primary, primary && !background && !files);
	splash_finish();
	return rc;
}
