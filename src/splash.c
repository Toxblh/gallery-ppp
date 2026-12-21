/* splash.c: launch snapshot. Needs only libc and libwayland-client, so it is on screen a few
 * milliseconds after exec, while the dynamic linker is still busy with GTK on another core.
 * The snapshot file itself is handed to the compositor as the wl_shm pool: no copy, no decode. */
#define _GNU_SOURCE
#include "splash.h"
#include <wayland-client.h>
#include "xdg-shell-client.h"
#include "viewporter-client.h"
#include "fractional-scale-v1-client.h"
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static struct {
	pthread_t thread; int started, stop_fd; volatile int shown, done;
	int fd; SnapHeader h; off_t size; const char *app_id, *title; double t0; char dir[4096];
	struct wl_display *dpy; struct wl_compositor *comp; struct wl_shm *shm; struct xdg_wm_base *wm;
	struct wp_viewporter *vp; struct wl_surface *surf; struct xdg_surface *xs; struct xdg_toplevel *top;
	int cfg_w, cfg_h, configured, closed;
} S;

static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	if (!strcmp(iface, "wl_compositor")) S.comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, "wl_shm")) S.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, "xdg_wm_base")) S.wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
	else if (!strcmp(iface, "wp_viewporter")) S.vp = wl_registry_bind(r, name, &wp_viewporter_interface, 1);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t name) {}
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };
static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { xdg_surface_ack_configure(xs, serial); S.configured = 1; }
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *states) { S.cfg_w = w; S.cfg_h = h; }
static void top_close(void *d, struct xdg_toplevel *t) { S.closed = 1; }
static const struct xdg_toplevel_listener top_listener = { top_configure, top_close };

static void *run(void *arg) {
	S.dpy = wl_display_connect(NULL);
	if (!S.dpy) goto out;
	struct wl_registry *reg = wl_display_get_registry(S.dpy);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(S.dpy);
	if (!S.comp || !S.shm || !S.wm || !S.vp) goto out;
	xdg_wm_base_add_listener(S.wm, &wm_listener, NULL);
	S.surf = wl_compositor_create_surface(S.comp);
	S.xs = xdg_wm_base_get_xdg_surface(S.wm, S.surf);
	xdg_surface_add_listener(S.xs, &xs_listener, NULL);
	S.top = xdg_surface_get_toplevel(S.xs);
	xdg_toplevel_add_listener(S.top, &top_listener, NULL);
	xdg_toplevel_set_app_id(S.top, S.app_id);
	xdg_toplevel_set_title(S.top, S.title);
	wl_surface_commit(S.surf);
	while (!S.configured) if (wl_display_dispatch(S.dpy) < 0) goto out;
	/* one snapshot per window size (portrait, landscape): only the one made for this size is worth showing */
	char path[4200]; snprintf(path, sizeof path, "%s/snap-%dx%d", S.dir, S.cfg_w, S.cfg_h);
	struct stat st; S.fd = open(path, O_RDWR | O_CLOEXEC); /* wlroots maps the pool writable */
	int ok = S.fd >= 0 && !fstat(S.fd, &st) && read(S.fd, &S.h, sizeof S.h) == sizeof S.h && S.h.magic == SNAP_MAGIC && S.h.width && S.h.height &&
	         S.h.stride >= S.h.width * 4 && st.st_size >= (off_t)SNAP_DATA_OFFSET + (off_t)S.h.stride * S.h.height;
	if (ok) S.size = st.st_size;
	if (ok && S.cfg_w == (int)S.h.logical_w && S.cfg_h == (int)S.h.logical_h) {
		struct wl_shm_pool *pool = wl_shm_create_pool(S.shm, S.fd, S.size);
		struct wl_buffer *buf = wl_shm_pool_create_buffer(pool, SNAP_DATA_OFFSET, S.h.width, S.h.height, S.h.stride, WL_SHM_FORMAT_XRGB8888);
		struct wp_viewport *v = wp_viewporter_get_viewport(S.vp, S.surf);
		wp_viewport_set_destination(v, S.cfg_w, S.cfg_h);
		struct wl_region *opaque = wl_compositor_create_region(S.comp);
		wl_region_add(opaque, 0, 0, S.cfg_w, S.cfg_h);
		wl_surface_set_opaque_region(S.surf, opaque);
		wl_surface_attach(S.surf, buf, 0, 0);
		wl_surface_damage(S.surf, 0, 0, S.cfg_w, S.cfg_h);
		wl_surface_commit(S.surf);
		wl_display_flush(S.dpy);
		S.shown = 1;
		if (getenv("GPPP_MARK")) fprintf(stderr, "MARK splash         %7.1f\n", now_ms() - S.t0);
	} else if (getenv("GPPP_MARK")) fprintf(stderr, "MARK splash-none (no snapshot for %dx%d)\n", S.cfg_w, S.cfg_h);
	/* serve pings until told to stop */
	struct pollfd p[2] = { { wl_display_get_fd(S.dpy), POLLIN, 0 }, { S.stop_fd, POLLIN, 0 } };
	while (!S.closed) {
		wl_display_flush(S.dpy);
		if (poll(p, 2, -1) < 0) break;
		if (p[1].revents) break;
		if (p[0].revents && wl_display_dispatch(S.dpy) < 0) break;
	}
out:
	if (S.dpy) {
		if (S.top) xdg_toplevel_destroy(S.top);
		if (S.xs) xdg_surface_destroy(S.xs);
		if (S.surf) wl_surface_destroy(S.surf);
		wl_display_flush(S.dpy); wl_display_roundtrip(S.dpy);
		wl_display_disconnect(S.dpy);
	}
	if (S.fd >= 0) close(S.fd);
	S.done = 1;
	return NULL;
}

int splash_start(const char *dir, const char *app_id, const char *title, double t0_ms) {
	snprintf(S.dir, sizeof S.dir, "%s", dir);
	S.fd = -1; S.app_id = app_id; S.title = title; S.t0 = t0_ms;
	S.stop_fd = eventfd(0, EFD_CLOEXEC);
	if (pthread_create(&S.thread, NULL, run, NULL)) return -1;
	S.started = 1;
	return 0;
}
int splash_shown(void) { return S.shown; }
void splash_finish(void) {
	if (!S.started) return;
	S.started = 0;
	uint64_t one = 1; if (write(S.stop_fd, &one, 8) < 0) {}
	pthread_join(S.thread, NULL);
	close(S.stop_fd);
}
