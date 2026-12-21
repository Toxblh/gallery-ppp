/* floor2.c: where do the milliseconds of a GTK4 GL start go? No GApplication unless APP=1.
 * env: THEME=name (gtk-theme-name before the first window), PREGL=1 (gdk_display_prepare_gl timed apart),
 * WARM=1 (a thread dlopens the Mesa driver and initialises EGL on its own while GTK starts) */
#define _GNU_SOURCE
#include <gtk/gtk.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>
#include <dlfcn.h>
#include <epoxy/egl.h>

static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static double t_start;
static void mark(const char *s) { fprintf(stderr, "MARK %-14s %7.1f\n", s, now_ms() - t_start); }
static int frames;
static void after_paint(GdkFrameClock *c, gpointer w) {
	frames++;
	if (frames == 1) mark("paint1");
	if (frames == 2) { mark("paint2"); exit(0); }
	gtk_widget_queue_draw(w);
}
static void *warm(void *x) {
	double a = now_ms();
	EGLDisplay d = eglGetPlatformDisplay(0x31DD /* EGL_PLATFORM_SURFACELESS_MESA */, EGL_DEFAULT_DISPLAY, NULL);
	EGLint ma, mi; eglInitialize(d, &ma, &mi);
	fprintf(stderr, "MARK warm_done      %7.1f (took %.1f)\n", now_ms() - t_start, now_ms() - a);
	return 0;
}
int main(int argc, char **argv) {
	const char *e = getenv("T0_MS"); t_start = e ? atof(e) : now_ms();
	mark("main");
	if (getenv("WARM")) { pthread_t t; pthread_create(&t, 0, warm, 0); }
	gtk_init(); mark("gtk_init");
	if (getenv("THEME")) g_object_set(gtk_settings_get_default(), "gtk-theme-name", getenv("THEME"), NULL);
	mark("settings");
	GdkDisplay *d = gdk_display_get_default();
	if (getenv("PREGL")) { GError *err = 0; gdk_display_prepare_gl(d, &err); mark("prepare_gl"); }
	GtkWidget *win = gtk_window_new(), *label = gtk_label_new("floor");
	gtk_window_set_child(GTK_WINDOW(win), label); mark("window_new");
	gtk_widget_realize(win); mark("realize");
	g_signal_connect(gtk_widget_get_frame_clock(win), "after-paint", G_CALLBACK(after_paint), win);
	gtk_window_present(GTK_WINDOW(win)); mark("present");
	for (;;) g_main_context_iteration(NULL, TRUE);
}
