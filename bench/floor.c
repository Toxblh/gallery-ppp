/* floor.c: the cheapest possible GTK4 / libadwaita window, to measure the start-up floor.
 * usage: floor [adw|gtk] ; prints ms since process start for each stage. */
#include <adwaita.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static double t_start;
/* process start from /proc/self/stat field 22 (clock ticks since boot; CLOCK_MONOTONIC ~ BOOTTIME when no suspend happened) */
static double proc_start_ms(void) {
	const char *e = getenv("T0_MS"); if (e) return atof(e);
	return now_ms();
}
static void mark(const char *s) { fprintf(stderr, "MARK %-14s %7.1f\n", s, now_ms() - t_start); }
static int frames;
static void after_paint(GdkFrameClock *c, gpointer w) {
	frames++;
	if (frames == 1) mark("paint1");
	if (frames == 2) { mark("paint2"); if (getenv("FLOOR_QUIT")) exit(0); }
	if (frames < 3) gtk_widget_queue_draw(w);
}
static void realized(GtkWidget *w) { g_signal_connect(gtk_widget_get_frame_clock(w), "after-paint", G_CALLBACK(after_paint), w); mark("realize"); }
static int use_adw;
static void activate(GApplication *app) {
	mark("activate");
	GtkWidget *win, *label = gtk_label_new("floor");
	if (use_adw) {
		win = adw_application_window_new(GTK_APPLICATION(app));
		GtkWidget *tv = adw_toolbar_view_new();
		adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(tv), adw_header_bar_new());
		adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(tv), label);
		adw_application_window_set_content(ADW_APPLICATION_WINDOW(win), tv);
	} else {
		win = gtk_application_window_new(GTK_APPLICATION(app));
		gtk_window_set_child(GTK_WINDOW(win), label);
	}
	g_signal_connect(win, "realize", G_CALLBACK(realized), NULL);
	gtk_window_present(GTK_WINDOW(win));
	mark("present");
}
int main(int argc, char **argv) {
	t_start = proc_start_ms();
	mark("main");
	use_adw = argc > 1 && !strcmp(argv[1], "adw");
	GtkApplication *app = use_adw ? GTK_APPLICATION(adw_application_new("ru.toxblh.GalleryPPP.Floor", G_APPLICATION_NON_UNIQUE))
	                              : gtk_application_new("ru.toxblh.GalleryPPP.Floor", G_APPLICATION_NON_UNIQUE);
	g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
	mark("app_new");
	return g_application_run(G_APPLICATION(app), 1, argv);
}
