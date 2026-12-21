/* egltest.c: what does bare EGL/GLES initialisation cost on this GPU, and is a second display cheaper? */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <wayland-client.h>
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static double t0, tl;
static void mark(const char *s) { double n = now_ms(); printf("%-28s %7.1f (+%.1f)\n", s, n - t0, n - tl); tl = n; }
static void one(EGLenum platform, void *native, const char *name) {
	printf("-- %s\n", name);
	EGLDisplay d = eglGetPlatformDisplay(platform, native, NULL); mark("eglGetPlatformDisplay");
	EGLint ma, mi; if (!eglInitialize(d, &ma, &mi)) { printf("init failed\n"); return; } mark("eglInitialize");
	eglBindAPI(EGL_OPENGL_ES_API);
	EGLint ca[] = { EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8, EGL_NONE }; EGLConfig cfg; EGLint n;
	eglChooseConfig(d, ca, &cfg, 1, &n); mark("eglChooseConfig");
	EGLint xa[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE };
	EGLContext c = eglCreateContext(d, cfg, EGL_NO_CONTEXT, xa); mark("eglCreateContext");
	eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, c); mark("eglMakeCurrent");
	EGLContext c2 = eglCreateContext(d, cfg, c, xa); mark("eglCreateContext shared"); (void)c2;
	eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
}
int main(int argc, char **argv) {
	t0 = tl = now_ms();
	if (argc > 1) one(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, "surfaceless");
	struct wl_display *w = wl_display_connect(NULL); mark("wl_display_connect");
	one(EGL_PLATFORM_WAYLAND_KHR, w, "wayland");
	one(EGL_PLATFORM_WAYLAND_KHR, wl_display_connect(NULL), "wayland again (new connection)");
	return 0;
}
