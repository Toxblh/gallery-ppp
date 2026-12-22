/* app.c: application, window, chrome and actions. Loaded by the stub (main.c) with dlopen, after the
 * launch snapshot is already on screen. libadwaita is initialised only once the grid is drawn: its
 * start-up cost is measured at about 320 ms on this phone and nothing in the first frame needs it. */
#define _GNU_SOURCE
#include <adwaita.h>
#include <glib/gstdio.h>
#include <gio/gunixfdlist.h>
#include <fcntl.h>
#include <unistd.h>
#include <math.h>
#include <malloc.h>
#include "lib.h"
#include "grid.h"
#include "viewer.h"
#include "exif.h"
#include "splash.h"
#include "util.h"

#define APP_ID "ru.toxblh.GalleryPPP"
double gp_t0_ms; int gp_marks;

typedef struct { GpItem item; char *path; } Trashed;
typedef struct {
	GApplication *app; GSimpleActionGroup *wact; gboolean frame_painted, background; GtkWindow *win; GpLib *lib; GpGrid *grid; GpViewer *viewer;
	GtkWidget *root, *topbar, *title, *btn_menu, *btn_select, *btn_cancel, *btn_all, *scrolled;
	GtkWidget *vtop, *vbottom, *vtitle, *vsub, *btn_fav, *videobar, *btn_play, *scale, *lbl_pos, *lbl_dur, *btn_mute;
	GtkWidget *selbar, *toast_rev, *toast_label, *toast_btn, *empty;
	GtkWidget *sheet, *sheet_box; /* AdwBottomSheet, built lazily */
	gboolean adw_ready, dark, chrome, scale_dragging, first_full, hidden_once, updating_scale;
	guint adw_idle, toast_id, snap_id, hidden_poll;
	GArray *trash; /* last deleted batch, for undo */
	void (*splash_done)(void);
	guint64 snap_sig; int st_w, st_h, st_grid_h, st_density; double st_scale;
	char *token; gboolean presented_once, primed; gulong after_paint_id; gboolean want_mark_frame; const char *mark_frame_name;
} App;
static App A;

/* ---------- style: only what the chrome needs; the same before and after libadwaita loads ---------- */
static const char CSS[] =
"window.gp { background-color: #fafafb; color: rgba(0,0,6,0.8); }"
"window.gp.gp-dark { background-color: #222226; color: #ffffff; }"
".gp-topbar { min-height: 47px; padding: 0 6px; }"
".gp-title { font-weight: 800; }"
".gp-empty { font-size: 120%; opacity: 0.55; }"
"button.gp-flat { background: none; background-color: transparent; border: none; box-shadow: none; outline: none; min-height: 34px; min-width: 34px; padding: 0 9px; margin: 6px 0; border-radius: 9px; font-weight: 700; color: inherit; }"
"button.gp-flat:hover { background-color: alpha(currentColor, 0.07); }"
"button.gp-flat:active { background-color: alpha(currentColor, 0.16); }"
"button.gp-flat.gp-accent { color: #1c71d8; }"
"window.gp-dark button.gp-flat.gp-accent { color: #78aeed; }"
".gp-osd-top { background-image: linear-gradient(rgba(0,0,0,0.6), rgba(0,0,0,0)); color: #ffffff; padding: 4px 6px 22px 6px; }"
".gp-osd-bottom { background-image: linear-gradient(rgba(0,0,0,0), rgba(0,0,0,0.65)); color: #ffffff; padding: 22px 6px 8px 6px; }"
"button.gp-osd { color: #ffffff; background: none; background-color: rgba(0,0,0,0.38); border: none; box-shadow: none; outline: none; border-radius: 999px; min-width: 44px; min-height: 44px; padding: 0; margin: 3px 5px; }"
"button.gp-osd:active { background-color: rgba(90,90,90,0.6); }"
"button.gp-osd.gp-on { color: #ff7b63; }"
".gp-vtitle { font-weight: 800; } .gp-vsub { font-size: 85%; opacity: 0.85; }"
".gp-time { font-feature-settings: 'tnum'; font-size: 90%; margin: 0 4px; }"
".gp-toast { background-color: rgba(36,36,40,0.96); color: #ffffff; border-radius: 999px; padding: 4px 6px 4px 18px; margin: 0 12px 84px 12px; }"
".gp-toast button { color: #78aeed; background: none; background-color: transparent; border: none; box-shadow: none; font-weight: 700; padding: 4px 12px; min-height: 30px; border-radius: 999px; }"
".gp-selbar { background-color: #fafafb; border-top: 1px solid alpha(currentColor, 0.12); padding: 2px 6px; }"
"window.gp-dark .gp-selbar { background-color: #222226; }"
".gp-info-title { font-weight: 800; font-size: 115%; }";

static GtkWidget *icon_button(const char *icon, const char *cls, const char *tip, GCallback cb) {
	GtkWidget *b = gtk_button_new_from_icon_name(icon);
	gtk_widget_add_css_class(b, cls); gtk_widget_set_tooltip_text(b, tip); gtk_widget_set_focus_on_click(b, FALSE);
	gtk_accessible_update_property(GTK_ACCESSIBLE(b), GTK_ACCESSIBLE_PROPERTY_LABEL, tip, -1);
	if (cb) g_signal_connect(b, "clicked", cb, NULL);
	return b;
}
static GtkWidget *text_button(const char *label, const char *cls, GCallback cb) {
	GtkWidget *b = gtk_button_new_with_label(label);
	gtk_widget_add_css_class(b, "gp-flat"); if (cls) gtk_widget_add_css_class(b, cls); gtk_widget_set_focus_on_click(b, FALSE);
	if (cb) g_signal_connect(b, "clicked", cb, NULL);
	return b;
}

/* ---------- state ---------- */
static char *state_path(void) { return g_build_filename(gp_lib_cache_dir(A.lib), "state", NULL); }
static void state_load(void) {
	g_autofree char *p = state_path(); g_autoptr(GKeyFile) k = g_key_file_new();
	A.st_density = 1;
	if (!g_key_file_load_from_file(k, p, 0, NULL)) return;
	A.st_w = g_key_file_get_integer(k, "w", "width", NULL); A.st_h = g_key_file_get_integer(k, "w", "height", NULL);
	A.st_grid_h = g_key_file_get_integer(k, "w", "grid-height", NULL); A.st_scale = g_key_file_get_double(k, "w", "scale", NULL);
	A.st_density = CLAMP(g_key_file_get_integer(k, "w", "density", NULL), 0, 2); A.dark = g_key_file_get_boolean(k, "w", "dark", NULL);
}
static void state_save(void) {
	if (!A.win || !gtk_widget_get_realized(GTK_WIDGET(A.win))) return;
	GdkSurface *s = gtk_native_get_surface(GTK_NATIVE(A.win));
	int w = gtk_widget_get_width(GTK_WIDGET(A.win)), h = gtk_widget_get_height(GTK_WIDGET(A.win)), gh = gtk_widget_get_height(GTK_WIDGET(A.grid));
	double scale = gdk_surface_get_scale(s); int d = gp_grid_get_density(A.grid);
	if (w <= 0 || (w == A.st_w && h == A.st_h && gh == A.st_grid_h && scale == A.st_scale && d == A.st_density)) return;
	A.st_w = w; A.st_h = h; A.st_grid_h = gh; A.st_scale = scale; A.st_density = d;
	g_autoptr(GKeyFile) k = g_key_file_new();
	g_key_file_set_integer(k, "w", "width", w); g_key_file_set_integer(k, "w", "height", h); g_key_file_set_integer(k, "w", "grid-height", gh);
	g_key_file_set_double(k, "w", "scale", scale); g_key_file_set_integer(k, "w", "density", d); g_key_file_set_boolean(k, "w", "dark", A.dark);
	g_autofree char *p = state_path(); g_key_file_save_to_file(k, p, NULL);
}

/* ---------- launch snapshot ---------- */
static guint64 snapshot_signature(void) {
	guint64 h = 1469598103934665603ULL; guint n = MIN(gp_grid_n_shown(A.grid), 120);
#define MIX(v) do { h ^= (guint64)(v); h *= 1099511628211ULL; } while (0)
	for (guint i = 0; i < n; i++) { const GpItem *it = gp_lib_item(A.lib, gp_grid_shown_item(A.grid, i)); MIX(it->id); MIX(it->thumb_off); MIX(it->flags & GP_FAV); }
	MIX(gp_grid_n_shown(A.grid) ? 1 : 0); MIX(gp_grid_get_density(A.grid)); MIX(A.dark); MIX(gtk_widget_get_width(GTK_WIDGET(A.win))); MIX(gtk_widget_get_height(GTK_WIDGET(A.win)));
	MIX(time(NULL) / 86400 + 7); MIX(A.adw_ready);
	return h;
}
static gboolean snapshot_allowed(void) {
	GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(A.scrolled));
	return A.win && gtk_widget_get_realized(GTK_WIDGET(A.win)) && !gtk_widget_get_visible(A.vtop) && !gp_viewer_is_open(A.viewer) && !gp_grid_get_selecting(A.grid) && !gp_grid_get_favs_only(A.grid) &&
	       gtk_adjustment_get_value(a) < 0.5 && gp_grid_pages_ready(A.grid) && !gtk_revealer_get_reveal_child(GTK_REVEALER(A.toast_rev)) && gtk_widget_get_width(GTK_WIDGET(A.win)) > 0;
}
static void write_snapshot(void) {
	if (!snapshot_allowed()) return;
	guint64 sg = snapshot_signature();
	if (sg == A.snap_sig) return;
	double t0 = gp_now_ms();
	GtkWidget *w = GTK_WIDGET(A.win); GskRenderer *r = gtk_native_get_renderer(GTK_NATIVE(w));
	double scale = gdk_surface_get_scale(gtk_native_get_surface(GTK_NATIVE(w)));
	int lw = gtk_widget_get_width(w), lh = gtk_widget_get_height(w), W = (int)ceil(lw * scale), H = (int)ceil(lh * scale);
	GtkSnapshot *snap = gtk_snapshot_new();
	gtk_snapshot_scale(snap, scale, scale);
	GdkPaintable *p = gtk_widget_paintable_new(w);
	gdk_paintable_snapshot(p, snap, lw, lh);
	g_object_unref(p);
	GskRenderNode *node = gtk_snapshot_free_to_node(snap);
	if (!node || !r) { if (node) gsk_render_node_unref(node); return; }
	GdkTexture *t = gsk_renderer_render_texture(r, node, &GRAPHENE_RECT_INIT(0, 0, W, H));
	gsk_render_node_unref(node);
	gsize stride = (gsize)W * 4, len = SNAP_DATA_OFFSET + stride * H;
	guint8 *buf = g_malloc0(len);
	SnapHeader hd = { SNAP_MAGIC, W, H, stride, lw, lh, (guint32)(scale * 120 + 0.5), 0 };
	memcpy(buf, &hd, sizeof hd);
	gdk_texture_download(t, buf + SNAP_DATA_OFFSET, stride); /* cairo ARGB32 = XRGB8888 for wl_shm */
	g_object_unref(t);
	g_autofree char *name = g_strdup_printf("snap-%dx%d", lw, lh), *path = g_build_filename(gp_lib_cache_dir(A.lib), name, NULL), *tmp = g_strconcat(path, ".tmp", NULL);
	if (g_file_set_contents_full(tmp, (char *)buf, len, G_FILE_SET_CONTENTS_NONE, 0600, NULL) && !g_rename(tmp, path)) A.snap_sig = sg;
	g_free(buf);
	if (gp_marks) fprintf(stderr, "SNAPSHOT %dx%d written in %.0f ms\n", W, H, gp_now_ms() - t0);
}
static gboolean snapshot_cb(gpointer d) { A.snap_id = 0; write_snapshot(); state_save(); return G_SOURCE_REMOVE; }
static void schedule_snapshot(guint ms) { if (A.snap_id) g_source_remove(A.snap_id); A.snap_id = g_timeout_add(ms, snapshot_cb, NULL); }

/* ---------- libadwaita, late ---------- */
static void dark_changed(void) {
	gboolean dark = adw_style_manager_get_dark(adw_style_manager_get_default());
	if (dark == A.dark) return;
	A.dark = dark; A.st_w = 0;
	if (dark) gtk_widget_add_css_class(GTK_WIDGET(A.win), "gp-dark"); else gtk_widget_remove_css_class(GTK_WIDGET(A.win), "gp-dark");
	gp_grid_set_dark(A.grid, dark);
	schedule_snapshot(800);
}
static gboolean prime_done(gpointer d) {
	if (!gp_viewer_is_open(A.viewer)) { gtk_widget_set_visible(A.vtop, FALSE); gtk_widget_set_visible(A.vbottom, FALSE); gtk_widget_set_visible(A.videobar, FALSE); }
	gtk_widget_set_opacity(A.vtop, 1); gtk_widget_set_opacity(A.vbottom, 1);
	A.primed = TRUE;
	return G_SOURCE_REMOVE;
}
/* draw the viewer's buttons once, all but invisibly: their icons get rasterised and the shaders they need
 * compiled now instead of in the frame that answers the first tap */
static void prime_chrome(void) {
	if (A.primed || gp_viewer_is_open(A.viewer)) return;
	gtk_widget_set_opacity(A.vtop, 0.004); gtk_widget_set_opacity(A.vbottom, 0.004);
	gtk_widget_set_can_target(A.vtop, FALSE); gtk_widget_set_can_target(A.vbottom, FALSE);
	gtk_widget_set_visible(A.videobar, TRUE); gtk_widget_set_visible(A.vtop, TRUE); gtk_widget_set_visible(A.vbottom, TRUE);
	g_timeout_add(120, prime_done, NULL);
}
static void ensure_adw(void) {
	if (A.adw_ready) return;
	double t0 = gp_now_ms();
	adw_init();
	A.adw_ready = TRUE;
	g_signal_connect(adw_style_manager_get_default(), "notify::dark", G_CALLBACK(dark_changed), NULL);
	dark_changed();
	if (gp_marks) fprintf(stderr, "ADW init %.0f ms (at %.0f)\n", gp_now_ms() - t0, gp_now_ms() - gp_t0_ms);
	prime_chrome();
	schedule_snapshot(700);
}
static gboolean adw_idle(gpointer d) {
	/* not while a finger is down or the grid is moving: this blocks the main loop for a while */
	static double last_value = -1; GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(A.scrolled));
	double v = gtk_adjustment_get_value(a);
	if (v != last_value) { last_value = v; return G_SOURCE_CONTINUE; }
	A.adw_idle = 0; ensure_adw();
	return G_SOURCE_REMOVE;
}

/* ---------- toast ---------- */
static gboolean toast_hide(gpointer d) { A.toast_id = 0; gtk_revealer_set_reveal_child(GTK_REVEALER(A.toast_rev), FALSE); return G_SOURCE_REMOVE; }
static void toast(const char *text, gboolean undo) {
	gtk_label_set_text(GTK_LABEL(A.toast_label), text);
	gtk_widget_set_visible(A.toast_btn, undo);
	gtk_widget_set_visible(A.toast_rev, TRUE);
	gtk_revealer_set_reveal_child(GTK_REVEALER(A.toast_rev), TRUE);
	if (A.toast_id) g_source_remove(A.toast_id);
	A.toast_id = g_timeout_add(undo ? 7000 : 2500, toast_hide, NULL);
}

/* ---------- trash and undo ---------- */
static void trash_clear(void) { for (guint i = 0; i < A.trash->len; i++) g_free(g_array_index(A.trash, Trashed, i).path); g_array_set_size(A.trash, 0); }
/* put a file back from the home trash: find its .trashinfo, move the payload, drop the info file */
static gboolean untrash(const char *path) {
	g_autofree char *info_dir = g_build_filename(g_get_user_data_dir(), "Trash", "info", NULL), *files_dir = g_build_filename(g_get_user_data_dir(), "Trash", "files", NULL);
	g_autofree char *base = g_path_get_basename(path), *escaped = g_uri_escape_string(path, "/", FALSE);
	GDir *d = g_dir_open(info_dir, 0, NULL); if (!d) return FALSE;
	const char *n; char *best = NULL; char best_date[64] = "";
	while ((n = g_dir_read_name(d))) {
		if (!g_str_has_prefix(n, base) || !g_str_has_suffix(n, ".trashinfo")) continue; /* trash names start with the original base name */
		g_autofree char *f = g_build_filename(info_dir, n, NULL); g_autoptr(GKeyFile) k = g_key_file_new();
		if (!g_key_file_load_from_file(k, f, 0, NULL)) continue;
		g_autofree char *p = g_key_file_get_string(k, "Trash Info", "Path", NULL), *date = g_key_file_get_string(k, "Trash Info", "DeletionDate", NULL);
		if (!p || (strcmp(p, escaped) && strcmp(p, path))) continue;
		if (!best || (date && strcmp(date, best_date) > 0)) { g_free(best); best = g_strdup(n); g_strlcpy(best_date, date ? date : "", sizeof best_date); }
	}
	g_dir_close(d);
	if (!best) return FALSE;
	g_autofree char *stem = g_strndup(best, strlen(best) - strlen(".trashinfo")), *src = g_build_filename(files_dir, stem, NULL), *info = g_build_filename(info_dir, best, NULL);
	g_free(best);
	if (g_file_test(path, G_FILE_TEST_EXISTS) || g_rename(src, path)) return FALSE;
	g_unlink(info);
	return TRUE;
}
static void delete_ids(GArray *ids) {
	trash_clear();
	guint failed = 0;
	for (guint i = 0; i < ids->len; i++) {
		int li = gp_lib_find_id(A.lib, g_array_index(ids, guint32, i)); if (li < 0) continue;
		g_autoptr(GFile) f = g_file_new_for_path(gp_lib_path(A.lib, li)); g_autoptr(GError) e = NULL;
		if (!g_file_trash(f, NULL, &e)) { failed++; g_warning("trash: %s", e->message); continue; }
		Trashed t; gp_lib_take(A.lib, li, &t.item, &t.path); g_array_append_val(A.trash, t);
	}
	g_autofree char *msg = failed ? g_strdup_printf("В корзину: %u, не удалось: %u", A.trash->len, failed) : A.trash->len == 1 ? g_strdup("Перемещено в корзину") : g_strdup_printf("В корзину: %u", A.trash->len);
	toast(msg, A.trash->len > 0);
}
static void undo_clicked(void) {
	guint ok = 0;
	for (guint i = 0; i < A.trash->len; i++) { Trashed *t = &g_array_index(A.trash, Trashed, i); if (untrash(t->path)) { gp_lib_reinsert(A.lib, &t->item, t->path); ok++; } }
	g_autofree char *msg = ok == A.trash->len ? g_strdup("Восстановлено") : g_strdup_printf("Восстановлено %u из %u", ok, A.trash->len);
	trash_clear();
	toast(msg, FALSE);
}

/* ---------- share ---------- */
static void launched(GObject *o, GAsyncResult *r, gpointer d) { g_autoptr(GError) e = NULL; if (!gtk_file_launcher_launch_finish(GTK_FILE_LAUNCHER(o), r, &e) && !g_error_matches(e, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED)) toast("Не удалось открыть", FALSE); }
static void portal_done(GObject *o, GAsyncResult *r, gpointer d) {
	g_autoptr(GError) e = NULL; g_autoptr(GFile) f = d;
	g_autoptr(GVariant) v = o ? g_dbus_connection_call_with_unix_fd_list_finish(G_DBUS_CONNECTION(o), NULL, r, &e) : NULL;
	if (v) return;
	/* no portal: GTK's own "open with" */
	g_autoptr(GtkFileLauncher) l = gtk_file_launcher_new(f);
	gtk_file_launcher_set_always_ask(l, TRUE);
	gtk_file_launcher_launch(l, A.win, NULL, launched, NULL);
}
static void share_ids(GArray *ids) {
	if (!ids->len) return;
	if (ids->len == 1) { /* org.freedesktop.portal.OpenURI.OpenFile with ask=true: the system's "open with / send to" chooser */
		int li = gp_lib_find_id(A.lib, g_array_index(ids, guint32, 0)); if (li < 0) return;
		const char *path = gp_lib_path(A.lib, li);
		GFile *f = g_file_new_for_path(path);
		GDBusConnection *bus = g_application_get_dbus_connection(A.app);
		int fd = open(path, O_RDONLY | O_CLOEXEC);
		if (bus && fd >= 0) {
			g_autoptr(GUnixFDList) fds = g_unix_fd_list_new(); int h = g_unix_fd_list_append(fds, fd, NULL); close(fd);
			GVariantBuilder opt; g_variant_builder_init(&opt, G_VARIANT_TYPE_VARDICT);
			g_variant_builder_add(&opt, "{sv}", "ask", g_variant_new_boolean(TRUE));
			g_dbus_connection_call_with_unix_fd_list(bus, "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", "org.freedesktop.portal.OpenURI", "OpenFile",
				g_variant_new("(sha{sv})", "", h, &opt), NULL, G_DBUS_CALL_FLAGS_NONE, 5000, fds, NULL, portal_done, f);
		} else { if (fd >= 0) close(fd); portal_done(NULL, NULL, f); }
		return;
	}
	GSList *files = NULL;
	for (guint i = 0; i < ids->len; i++) { int li = gp_lib_find_id(A.lib, g_array_index(ids, guint32, i)); if (li >= 0) files = g_slist_prepend(files, g_file_new_for_path(gp_lib_path(A.lib, li))); }
	GdkFileList *fl = gdk_file_list_new_from_list(files);
	GValue v = G_VALUE_INIT; g_value_init(&v, GDK_TYPE_FILE_LIST); g_value_take_boxed(&v, fl);
	gdk_clipboard_set_value(gtk_widget_get_clipboard(GTK_WIDGET(A.win)), &v); g_value_unset(&v);
	g_slist_free_full(files, g_object_unref);
	g_autofree char *msg = g_strdup_printf("Скопировано файлов: %u", ids->len);
	toast(msg, FALSE);
}

/* ---------- info sheet ---------- */
static void info_row(GtkWidget *group, const char *title, const char *value) {
	if (!value || !*value) return;
	GtkWidget *row = adw_action_row_new();
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title); adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
	adw_action_row_set_subtitle(ADW_ACTION_ROW(row), value); adw_action_row_set_subtitle_selectable(ADW_ACTION_ROW(row), TRUE);
	gtk_widget_add_css_class(row, "property");
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
}
static void sheet_open_changed(void) { gtk_widget_set_can_target(A.sheet, adw_bottom_sheet_get_open(ADW_BOTTOM_SHEET(A.sheet))); }
static void show_info(void) {
	int li = gp_viewer_get_item(A.viewer); if (li < 0) return;
	ensure_adw();
	if (!A.sheet) {
		A.sheet = adw_bottom_sheet_new();
		adw_bottom_sheet_set_show_drag_handle(ADW_BOTTOM_SHEET(A.sheet), TRUE);
		gtk_widget_set_can_target(A.sheet, FALSE);
		g_signal_connect(A.sheet, "notify::open", G_CALLBACK(sheet_open_changed), NULL);
		gtk_overlay_add_overlay(GTK_OVERLAY(A.root), A.sheet);
	}
	const GpItem *it = gp_lib_item(A.lib, li); const char *path = gp_lib_path(A.lib, li);
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	gtk_widget_set_margin_start(box, 14); gtk_widget_set_margin_end(box, 14); gtk_widget_set_margin_top(box, 28); gtk_widget_set_margin_bottom(box, 18);
	g_autofree char *base = g_path_get_basename(path), *dir = g_path_get_dirname(path);
	GtkWidget *t = gtk_label_new(base); gtk_widget_add_css_class(t, "gp-info-title"); gtk_label_set_xalign(GTK_LABEL(t), 0); gtk_label_set_ellipsize(GTK_LABEL(t), PANGO_ELLIPSIZE_MIDDLE);
	gtk_box_append(GTK_BOX(box), t);
	GtkWidget *g1 = adw_preferences_group_new(); gtk_box_append(GTK_BOX(box), g1);
	g_autoptr(GDateTime) dt = g_date_time_new_from_unix_local(it->time);
	g_autofree char *date = dt ? g_date_time_format(dt, "%-d %B %Y, %A, %H:%M:%S") : NULL;
	info_row(g1, "Дата съёмки", date);
	g_autofree char *fsize = g_format_size(it->size), *dims = NULL;
	if (it->width) dims = it->kind == GP_PHOTO ? g_strdup_printf("%u × %u (%.1f Мп), %s", it->width, it->height, it->width * (double)it->height / 1e6, fsize) : g_strdup_printf("%u × %u, %s", it->width, it->height, fsize);
	info_row(g1, it->kind == GP_VIDEO ? "Видео" : "Изображение", dims ? dims : fsize);
	if (it->kind == GP_VIDEO && it->duration_ms) { g_autofree char *d = g_strdup_printf("%u:%02u", it->duration_ms / 60000, it->duration_ms / 1000 % 60); info_row(g1, "Длительность", d); }
	if (it->kind == GP_VIDEO && gp_viewer_video_decoder(A.viewer)) info_row(g1, "Декодер", gp_viewer_video_decoder(A.viewer));
	if (it->kind == GP_PHOTO) {
		guint8 *head = g_malloc(262144); FILE *f = fopen(path, "rb"); size_t n = f ? fread(head, 1, 262144, f) : 0; if (f) fclose(f);
		GpExif x;
		if (n && gp_exif_parse(head, n, &x)) {
			g_autofree char *cam = x.make[0] || x.model[0] ? g_strstrip(g_strdup_printf("%s %s", x.make, x.model)) : NULL;
			info_row(g1, "Камера", cam); info_row(g1, "Объектив", x.lens);
			GString *s = g_string_new(NULL);
			if (x.fnumber > 0) g_string_append_printf(s, "ƒ/%.1f   ", x.fnumber);
			if (x.exposure > 0) { if (x.exposure < 1) g_string_append_printf(s, "1/%.0f с   ", 1 / x.exposure); else g_string_append_printf(s, "%.1f с   ", x.exposure); }
			if (x.iso > 0) g_string_append_printf(s, "ISO %d   ", x.iso);
			if (x.focal > 0) g_string_append_printf(s, "%.1f мм", x.focal);
			if (x.focal35 > 0) g_string_append_printf(s, " (экв. %.0f мм)", x.focal35);
			info_row(g1, "Параметры", s->str); g_string_free(s, TRUE);
			if (x.flash >= 0) info_row(g1, "Вспышка", x.flash & 1 ? "сработала" : "не использовалась");
			if (x.has_gps) { g_autofree char *gps = g_strdup_printf("%.5f, %.5f", x.lat, x.lon); info_row(g1, "Координаты", gps); }
			info_row(g1, "Программа", x.software);
		}
		g_free(head);
	}
	info_row(g1, "Папка", dir);
	GtkWidget *sw = gtk_scrolled_window_new();
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC); gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw), TRUE);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), box);
	adw_bottom_sheet_set_sheet(ADW_BOTTOM_SHEET(A.sheet), sw);
	gtk_widget_set_can_target(A.sheet, TRUE);
	adw_bottom_sheet_set_open(ADW_BOTTOM_SHEET(A.sheet), TRUE);
}

/* ---------- viewer chrome ---------- */
static void fmt_time(char *b, gsize n, double s) { int t = (int)(s + 0.5); if (t >= 3600) g_snprintf(b, n, "%d:%02d:%02d", t / 3600, t / 60 % 60, t % 60); else g_snprintf(b, n, "%d:%02d", t / 60, t % 60); }
static void set_chrome(gboolean on) {
	A.chrome = on; gboolean open = gp_viewer_is_open(A.viewer);
	gtk_widget_set_opacity(A.vtop, 1); gtk_widget_set_opacity(A.vbottom, 1); gtk_widget_set_can_target(A.vtop, TRUE); gtk_widget_set_can_target(A.vbottom, TRUE);
	gtk_widget_set_visible(A.vtop, open && on); gtk_widget_set_visible(A.vbottom, open && on);
}
static void video_changed(void) {
	gboolean video = gp_viewer_is_video(A.viewer);
	gtk_widget_set_visible(A.videobar, video);
	if (!video) return;
	if (!A.adw_ready) ensure_adw(); /* the slider needs a real theme */
	double pos = gp_viewer_video_position(A.viewer), dur = gp_viewer_video_duration(A.viewer); char b[32];
	gtk_button_set_icon_name(GTK_BUTTON(A.btn_play), gp_viewer_video_playing(A.viewer) ? "media-playback-pause-symbolic" : "media-playback-start-symbolic");
	gtk_button_set_icon_name(GTK_BUTTON(A.btn_mute), gp_viewer_video_get_muted(A.viewer) ? "audio-volume-muted-symbolic" : "audio-volume-high-symbolic");
	fmt_time(b, sizeof b, dur); gtk_label_set_text(GTK_LABEL(A.lbl_dur), b);
	if (!A.scale_dragging) {
		fmt_time(b, sizeof b, pos); gtk_label_set_text(GTK_LABEL(A.lbl_pos), b);
		A.updating_scale = TRUE; gtk_range_set_range(GTK_RANGE(A.scale), 0, MAX(dur, 0.1)); gtk_range_set_value(GTK_RANGE(A.scale), pos); A.updating_scale = FALSE;
	}
}
static void viewer_changed(void) {
	int li = gp_viewer_get_item(A.viewer);
	if (li < 0) return;
	const GpItem *it = gp_lib_item(A.lib, li);
	g_autoptr(GDateTime) dt = g_date_time_new_from_unix_local(it->time), now = g_date_time_new_now_local();
	if (dt) {
		g_autofree char *d = g_date_time_format(dt, g_date_time_get_year(dt) == g_date_time_get_year(now) ? "%-d %B" : "%-d %B %Y"), *t = g_date_time_format(dt, "%H:%M");
		gtk_label_set_text(GTK_LABEL(A.vtitle), d); gtk_label_set_text(GTK_LABEL(A.vsub), t);
	}
	if (it->flags & GP_FAV) gtk_widget_add_css_class(A.btn_fav, "gp-on"); else gtk_widget_remove_css_class(A.btn_fav, "gp-on");
	gtk_button_set_icon_name(GTK_BUTTON(A.btn_fav), it->flags & GP_FAV ? "starred-symbolic" : "non-starred-symbolic");
	video_changed();
	if (it->kind == GP_VIDEO) gp_viewer_prewarm_video();
}
static void viewer_closed(void) { set_chrome(A.chrome); if (A.sheet) adw_bottom_sheet_set_open(ADW_BOTTOM_SHEET(A.sheet), FALSE); schedule_snapshot(1500); }
static void viewer_tap(void) { set_chrome(!A.chrome); }
static void open_viewer(guint pos, gboolean animate) {
	if (pos >= gp_grid_n_shown(A.grid)) return;
	gp_viewer_prewarm_video();
	gp_viewer_open(A.viewer, pos, animate);
	set_chrome(TRUE);
}
static void grid_activate(GpGrid *g, guint pos) { open_viewer(pos, TRUE); }
static void back_clicked(void) { gp_viewer_close(A.viewer, TRUE); }
static void fav_clicked(void) { int li = gp_viewer_get_item(A.viewer); if (li >= 0) { gp_lib_set_fav(A.lib, li, !(gp_lib_item(A.lib, li)->flags & GP_FAV)); viewer_changed(); } }
static void current_ids(GArray *ids) { int li = gp_viewer_get_item(A.viewer); if (li >= 0) { guint32 id = gp_lib_item(A.lib, li)->id; g_array_append_val(ids, id); } }
static void vshare_clicked(void) { g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(guint32)); current_ids(ids); share_ids(ids); }
static void vdelete_clicked(void) { g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(guint32)); current_ids(ids); delete_ids(ids); }
static void play_clicked(void) { gp_viewer_video_toggle(A.viewer); }
static void mute_clicked(void) { gp_viewer_video_set_muted(A.viewer, !gp_viewer_video_get_muted(A.viewer)); }
static void scale_changed(GtkRange *r) {
	if (A.updating_scale) return;
	char b[32]; fmt_time(b, sizeof b, gtk_range_get_value(r)); gtk_label_set_text(GTK_LABEL(A.lbl_pos), b);
	gp_viewer_video_seek(A.viewer, gtk_range_get_value(r), !A.scale_dragging);
}
static void scale_pressed(void) { A.scale_dragging = TRUE; }
static void scale_released(void) { if (!A.scale_dragging) return; A.scale_dragging = FALSE; gp_viewer_video_seek(A.viewer, gtk_range_get_value(GTK_RANGE(A.scale)), TRUE); }

/* ---------- grid chrome ---------- */
static void update_topbar(void) {
	gboolean sel = gp_grid_get_selecting(A.grid); guint n = gp_grid_n_selected(A.grid);
	gtk_widget_set_visible(A.btn_menu, !sel); gtk_widget_set_visible(A.btn_select, !sel);
	gtk_widget_set_visible(A.btn_cancel, sel); gtk_widget_set_visible(A.btn_all, sel);
	gtk_widget_set_visible(A.selbar, sel);
	g_autofree char *t = sel ? (n ? g_strdup_printf("Выбрано: %u", n) : g_strdup("Выберите объекты")) : g_strdup(gp_grid_get_favs_only(A.grid) ? "Избранное" : "Галерея");
	gtk_label_set_text(GTK_LABEL(A.title), t);
	gtk_widget_set_visible(A.empty, gp_grid_n_shown(A.grid) == 0 && !gp_lib_busy(A.lib));
}
static void select_clicked(void) { gp_grid_set_selecting(A.grid, TRUE); }
static void cancel_clicked(void) { gp_grid_set_selecting(A.grid, FALSE); }
static void all_clicked(void) { gp_grid_select_all(A.grid); }
static void sel_share(void) { g_autoptr(GArray) ids = gp_grid_get_selection(A.grid); share_ids(ids); }
static void sel_delete(void) { g_autoptr(GArray) ids = gp_grid_get_selection(A.grid); if (!ids->len) return; gp_grid_set_selecting(A.grid, FALSE); delete_ids(ids); }
static void sel_fav(void) {
	g_autoptr(GArray) ids = gp_grid_get_selection(A.grid); gboolean all = TRUE;
	for (guint i = 0; i < ids->len; i++) { int li = gp_lib_find_id(A.lib, g_array_index(ids, guint32, i)); if (li >= 0 && !(gp_lib_item(A.lib, li)->flags & GP_FAV)) all = FALSE; }
	for (guint i = 0; i < ids->len; i++) { int li = gp_lib_find_id(A.lib, g_array_index(ids, guint32, i)); if (li >= 0) gp_lib_set_fav(A.lib, li, !all); }
	if (ids->len) toast(all ? "Убрано из избранного" : "Добавлено в избранное", FALSE);
	gp_grid_set_selecting(A.grid, FALSE);
}
static void content_changed(void) { gp_viewer_refresh(A.viewer); update_topbar(); if (gp_viewer_is_open(A.viewer)) viewer_changed(); schedule_snapshot(900); }
static GtkWidget *create_menu(void) {
	ensure_adw();
	GMenu *m = g_menu_new(), *s1 = g_menu_new(), *s2 = g_menu_new(), *s3 = g_menu_new();
	g_menu_append(s1, "Крупная сетка", "win.density(0)"); g_menu_append(s1, "Средняя сетка", "win.density(1)"); g_menu_append(s1, "Мелкая сетка (месяцы)", "win.density(2)");
	g_menu_append(s2, "Только избранное", "win.favs");
	g_menu_append(s3, "О приложении", "win.about"); g_menu_append(s3, "Выйти", "app.quit");
	g_menu_append_section(m, NULL, G_MENU_MODEL(s1)); g_menu_append_section(m, NULL, G_MENU_MODEL(s2)); g_menu_append_section(m, NULL, G_MENU_MODEL(s3));
	GtkWidget *p = gtk_popover_menu_new_from_model(G_MENU_MODEL(m));
	g_object_unref(m); g_object_unref(s1); g_object_unref(s2); g_object_unref(s3);
	return p;
}
static void menu_create_popup(GtkMenuButton *b, gpointer d) { if (!gtk_menu_button_get_popover(b)) gtk_menu_button_set_popover(b, create_menu()); }

/* ---------- actions ---------- */
static void act_density(GSimpleAction *a, GVariant *p, gpointer d) { gp_grid_set_density(A.grid, g_variant_get_int32(p), TRUE); g_simple_action_set_state(a, p); A.st_w = 0; schedule_snapshot(900); }
static void act_favs(GSimpleAction *a, GVariant *p, gpointer d) { gboolean on = !gp_grid_get_favs_only(A.grid); gp_grid_set_favs_only(A.grid, on); g_simple_action_set_state(a, g_variant_new_boolean(on)); update_topbar(); }
static void act_about(GSimpleAction *a, GVariant *p, gpointer d) {
	ensure_adw();
	AdwDialog *dlg = adw_about_dialog_new();
	g_object_set(dlg, "application-name", "Галерея", "application-icon", APP_ID, "version", "0.1", "developer-name", "toxblh",
	             "comments", "Быстрая галерея фото и видео для Linux-телефона", "license-type", GTK_LICENSE_GPL_3_0, NULL);
	adw_dialog_present(dlg, GTK_WIDGET(A.win));
}
static void do_hide(void);
static void act_quit(GSimpleAction *a, GVariant *p, gpointer d) { write_snapshot(); state_save(); gp_lib_save_now(A.lib); g_application_quit(A.app); }
/* test hooks, reachable over D-Bus (org.gtk.Actions) */
static void act_test(GSimpleAction *a, GVariant *p, gpointer d) {
	const char *cmd = g_variant_get_string(p, NULL); char **v = g_strsplit(cmd, " ", -1); int n = g_strv_length(v);
	double x = n > 1 ? g_ascii_strtod(v[1], NULL) : 0, y = n > 2 ? g_ascii_strtod(v[2], NULL) : 0;
	if (!n) {}
	else if (!strcmp(v[0], "scroll")) gp_grid_test_scroll(A.grid, x, y > 0 ? y : 10);
	else if (!strcmp(v[0], "top")) gp_grid_scroll_top(A.grid);
	else if (!strcmp(v[0], "density")) g_action_group_activate_action(G_ACTION_GROUP(A.wact), "density", g_variant_new_int32((int)x));
	else if (!strcmp(v[0], "open")) open_viewer((guint)x, y != 0);
	else if (!strcmp(v[0], "video")) { for (guint i = 0, k = 0; i < gp_grid_n_shown(A.grid); i++) if (gp_lib_item(A.lib, gp_grid_shown_item(A.grid, i))->kind == GP_VIDEO && k++ == (guint)x) { gp_grid_scroll_to(A.grid, i); open_viewer(i, FALSE); break; } }
	else if (!strcmp(v[0], "close")) gp_viewer_close(A.viewer, x != 0);
	else if (!strcmp(v[0], "step")) gp_viewer_step(A.viewer, x < 0 ? -1 : 1);
	else if (!strcmp(v[0], "info")) show_info();
	else if (!strcmp(v[0], "fav")) fav_clicked();
	else if (!strcmp(v[0], "delete")) vdelete_clicked();
	else if (!strcmp(v[0], "undo")) undo_clicked();
	else if (!strcmp(v[0], "play")) gp_viewer_video_toggle(A.viewer);
	else if (!strcmp(v[0], "seek")) gp_viewer_video_seek(A.viewer, x, y != 0);
	else if (!strcmp(v[0], "mute")) gp_viewer_video_set_muted(A.viewer, x != 0);
	else if (!strcmp(v[0], "select")) gp_grid_set_selecting(A.grid, x != 0);
	else if (!strcmp(v[0], "hide")) do_hide();
	else if (!strcmp(v[0], "adw")) ensure_adw();
	else if (!strcmp(v[0], "snapshot")) { A.snap_sig = 0; write_snapshot(); }
	else if (!strcmp(v[0], "dump")) {
		struct mallinfo2 mi = mallinfo2();
		GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(A.scrolled));
		fprintf(stderr, "ADJ value=%.1f upper=%.1f page=%.1f\n", gtk_adjustment_get_value(adj), gtk_adjustment_get_upper(adj), gtk_adjustment_get_page_size(adj));
		fprintf(stderr, "DUMP items=%u shown=%u busy=%d viewer=%d pos=%d video=%d playing=%d vpos=%.2f vdur=%.2f decoder=%s selecting=%d selected=%u density=%d adw=%d heap=%zuK visible=%d\n",
		        gp_lib_count(A.lib), gp_grid_n_shown(A.grid), gp_lib_busy(A.lib), gp_viewer_is_open(A.viewer), gp_viewer_get_pos(A.viewer), gp_viewer_is_video(A.viewer), gp_viewer_video_playing(A.viewer),
		        gp_viewer_video_position(A.viewer), gp_viewer_video_duration(A.viewer), gp_viewer_video_decoder(A.viewer) ? gp_viewer_video_decoder(A.viewer) : "-", gp_grid_get_selecting(A.grid), gp_grid_n_selected(A.grid),
		        gp_grid_get_density(A.grid), A.adw_ready, mi.uordblks / 1024, gtk_widget_get_visible(GTK_WIDGET(A.win)));
	}
	g_strfreev(v);
}

/* ---------- window ---------- */
static void after_paint(GdkFrameClock *c, gpointer d) {
	A.frame_painted = TRUE;
	if (A.want_mark_frame) { A.want_mark_frame = FALSE; if (gp_marks) fprintf(stderr, "MARKABS %-14s %.1f (%.1f after start)\n", A.mark_frame_name, gp_now_ms(), gp_now_ms() - gp_t0_ms); }
}
static gboolean splash_off(gpointer d) { if (A.splash_done) { A.splash_done(); A.splash_done = NULL; GP_MARK("splash-gone"); } return G_SOURCE_REMOVE; }
static void grid_full(void) {
	if (!A.first_full) {
		A.first_full = TRUE;
		GP_MARK("grid-full");
		g_timeout_add(250, splash_off, NULL); /* any map animation of the real window is over by then */
		if (!A.adw_idle && !A.adw_ready) A.adw_idle = g_timeout_add(350, adw_idle, NULL);
		gp_lib_start(A.lib); /* only now look at the picture folders */
	} else if (gp_marks && !gp_viewer_is_open(A.viewer)) { A.mark_frame_name = "grid-full"; fprintf(stderr, "MARKABS grid-full-draw %.1f\n", gp_now_ms()); }
	schedule_snapshot(600);
}
static void do_hide(void) {
	/* stay resident: next opening is a map of a live window, not a process start */
	gp_viewer_close(A.viewer, FALSE);
	gp_grid_set_selecting(A.grid, FALSE);
	if (gp_grid_get_favs_only(A.grid)) g_action_group_activate_action(G_ACTION_GROUP(A.wact), "favs", NULL);
	gp_grid_scroll_top(A.grid);
	if (A.sheet) adw_bottom_sheet_set_open(ADW_BOTTOM_SHEET(A.sheet), FALSE);
	gtk_revealer_set_reveal_child(GTK_REVEALER(A.toast_rev), FALSE);
	state_save();
	gtk_widget_set_visible(GTK_WIDGET(A.win), FALSE);
	gp_grid_trim(A.grid); gp_viewer_trim(A.viewer);
	gp_lib_save_now(A.lib);
	A.snap_sig = 0; schedule_snapshot(400);
	malloc_trim(0);
	GP_MARK_ABS("hidden");
}
static gboolean close_request(GtkWindow *w, gpointer d) {
	if (g_getenv("GPPP_NO_RESIDENT")) { act_quit(NULL, NULL, NULL); return TRUE; }
	do_hide();
	return TRUE;
}
static gboolean key_pressed(GtkEventControllerKey *c, guint key, guint code, GdkModifierType st, gpointer d) {
	if (key == GDK_KEY_Escape) { if (gp_viewer_is_open(A.viewer)) gp_viewer_close(A.viewer, TRUE); else if (gp_grid_get_selecting(A.grid)) gp_grid_set_selecting(A.grid, FALSE); else return FALSE; return TRUE; }
	if (gp_viewer_is_open(A.viewer)) {
		if (key == GDK_KEY_Left) { gp_viewer_step(A.viewer, -1); return TRUE; }
		if (key == GDK_KEY_Right) { gp_viewer_step(A.viewer, 1); return TRUE; }
		if (key == GDK_KEY_space) { gp_viewer_video_toggle(A.viewer); return TRUE; }
		if (key == GDK_KEY_Delete) { vdelete_clicked(); return TRUE; }
	}
	return FALSE;
}
static void build_window(void) {
	GtkCssProvider *css = gtk_css_provider_new();
	gtk_css_provider_load_from_string(css, CSS);
	gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
	A.win = GTK_WINDOW(gtk_window_new());
	gtk_window_set_title(A.win, "Галерея"); gtk_window_set_default_size(A.win, 411, 800);
	gtk_window_set_icon_name(A.win, APP_ID);
	gtk_widget_add_css_class(GTK_WIDGET(A.win), "gp"); if (A.dark) gtk_widget_add_css_class(GTK_WIDGET(A.win), "gp-dark");
	GtkWidget *nothing = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0); gtk_widget_set_visible(nothing, FALSE);
	gtk_window_set_titlebar(A.win, nothing); /* the phone shell draws no title bar; ours is the bar below */
	A.root = gtk_overlay_new(); gtk_window_set_child(A.win, A.root);
	GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0); gtk_overlay_set_child(GTK_OVERLAY(A.root), vbox);

	/* top bar in the shape of a flat libadwaita header bar */
	A.topbar = gtk_center_box_new(); gtk_widget_add_css_class(A.topbar, "gp-topbar");
	GtkWidget *left = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0), *right = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	A.btn_menu = gtk_menu_button_new(); gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(A.btn_menu), "open-menu-symbolic");
	gtk_widget_add_css_class(A.btn_menu, "gp-menu"); gtk_widget_set_tooltip_text(A.btn_menu, "Меню");
	gtk_menu_button_set_create_popup_func(GTK_MENU_BUTTON(A.btn_menu), menu_create_popup, NULL, NULL);
	A.btn_cancel = text_button("Отмена", NULL, G_CALLBACK(cancel_clicked));
	A.btn_select = text_button("Выбрать", "gp-accent", G_CALLBACK(select_clicked));
	A.btn_all = text_button("Все", "gp-accent", G_CALLBACK(all_clicked));
	gtk_box_append(GTK_BOX(left), A.btn_menu); gtk_box_append(GTK_BOX(left), A.btn_cancel);
	gtk_box_append(GTK_BOX(right), A.btn_select); gtk_box_append(GTK_BOX(right), A.btn_all);
	A.title = gtk_label_new("Галерея"); gtk_widget_add_css_class(A.title, "gp-title");
	gtk_center_box_set_start_widget(GTK_CENTER_BOX(A.topbar), left); gtk_center_box_set_center_widget(GTK_CENTER_BOX(A.topbar), A.title); gtk_center_box_set_end_widget(GTK_CENTER_BOX(A.topbar), right);
	gtk_box_append(GTK_BOX(vbox), A.topbar);

	GtkWidget *gov = gtk_overlay_new(); gtk_widget_set_vexpand(gov, TRUE); gtk_box_append(GTK_BOX(vbox), gov);
	A.grid = GP_GRID(gp_grid_new(A.lib));
	gp_grid_set_dark(A.grid, A.dark); gp_grid_set_density(A.grid, A.st_density, FALSE);
	if (A.st_w > 0 && A.st_grid_h > 0) gp_grid_prewarm(A.grid, A.st_w, A.st_grid_h, A.st_scale);
	A.scrolled = gtk_scrolled_window_new();
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(A.scrolled), GTK_POLICY_NEVER, GTK_POLICY_EXTERNAL);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(A.scrolled), GTK_WIDGET(A.grid));
	gtk_overlay_set_child(GTK_OVERLAY(gov), A.scrolled);
	gtk_overlay_add_overlay(GTK_OVERLAY(gov), gp_grid_scrubber_new(A.grid));
	A.empty = gtk_label_new("Здесь появятся фото и видео"); gtk_widget_add_css_class(A.empty, "gp-empty"); gtk_widget_set_can_target(A.empty, FALSE); gtk_widget_set_visible(A.empty, FALSE);
	gtk_overlay_add_overlay(GTK_OVERLAY(gov), A.empty);
	g_signal_connect(A.grid, "activate", G_CALLBACK(grid_activate), NULL);
	g_signal_connect(A.grid, "full", G_CALLBACK(grid_full), NULL);
	g_signal_connect(A.grid, "selection-changed", G_CALLBACK(update_topbar), NULL);
	g_signal_connect(A.grid, "content-changed", G_CALLBACK(content_changed), NULL);

	/* selection bar */
	A.selbar = gtk_center_box_new(); gtk_widget_add_css_class(A.selbar, "gp-selbar"); gtk_widget_set_valign(A.selbar, GTK_ALIGN_END);
	GtkWidget *b1 = icon_button("send-to-symbolic", "gp-flat", "Поделиться", G_CALLBACK(sel_share)), *b2 = icon_button("starred-symbolic", "gp-flat", "В избранное", G_CALLBACK(sel_fav)), *b3 = icon_button("user-trash-symbolic", "gp-flat", "В корзину", G_CALLBACK(sel_delete));
	gtk_widget_set_margin_start(b1, 18); gtk_widget_set_margin_end(b3, 18);
	gtk_center_box_set_start_widget(GTK_CENTER_BOX(A.selbar), b1); gtk_center_box_set_center_widget(GTK_CENTER_BOX(A.selbar), b2); gtk_center_box_set_end_widget(GTK_CENTER_BOX(A.selbar), b3);
	gtk_widget_set_visible(A.selbar, FALSE);
	gtk_overlay_add_overlay(GTK_OVERLAY(A.root), A.selbar);

	/* viewer and its chrome */
	A.viewer = GP_VIEWER(gp_viewer_new(A.lib, A.grid));
	gtk_overlay_add_overlay(GTK_OVERLAY(A.root), GTK_WIDGET(A.viewer));
	g_signal_connect(A.viewer, "changed", G_CALLBACK(viewer_changed), NULL);
	g_signal_connect(A.viewer, "closed", G_CALLBACK(viewer_closed), NULL);
	g_signal_connect(A.viewer, "tap", G_CALLBACK(viewer_tap), NULL);
	g_signal_connect(A.viewer, "video-changed", G_CALLBACK(video_changed), NULL);
	g_signal_connect(A.viewer, "swipe-up", G_CALLBACK(show_info), NULL);
	A.vtop = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2); gtk_widget_add_css_class(A.vtop, "gp-osd-top"); gtk_widget_set_valign(A.vtop, GTK_ALIGN_START);
	GtkWidget *tb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0); gtk_widget_set_hexpand(tb, TRUE); gtk_widget_set_valign(tb, GTK_ALIGN_CENTER); gtk_widget_set_margin_start(tb, 6);
	A.vtitle = gtk_label_new(""); gtk_widget_add_css_class(A.vtitle, "gp-vtitle"); gtk_label_set_xalign(GTK_LABEL(A.vtitle), 0);
	A.vsub = gtk_label_new(""); gtk_widget_add_css_class(A.vsub, "gp-vsub"); gtk_label_set_xalign(GTK_LABEL(A.vsub), 0);
	gtk_box_append(GTK_BOX(tb), A.vtitle); gtk_box_append(GTK_BOX(tb), A.vsub);
	A.btn_fav = icon_button("non-starred-symbolic", "gp-osd", "Избранное", G_CALLBACK(fav_clicked));
	gtk_box_append(GTK_BOX(A.vtop), icon_button("go-previous-symbolic", "gp-osd", "Назад", G_CALLBACK(back_clicked))); gtk_box_append(GTK_BOX(A.vtop), tb); gtk_box_append(GTK_BOX(A.vtop), A.btn_fav);
	gtk_widget_set_visible(A.vtop, FALSE); gtk_overlay_add_overlay(GTK_OVERLAY(A.root), A.vtop);

	A.vbottom = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2); gtk_widget_add_css_class(A.vbottom, "gp-osd-bottom"); gtk_widget_set_valign(A.vbottom, GTK_ALIGN_END);
	A.videobar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	A.btn_play = icon_button("media-playback-start-symbolic", "gp-osd", "Воспроизведение", G_CALLBACK(play_clicked));
	A.btn_mute = icon_button("audio-volume-high-symbolic", "gp-osd", "Звук", G_CALLBACK(mute_clicked));
	A.lbl_pos = gtk_label_new("0:00"); A.lbl_dur = gtk_label_new("0:00"); gtk_widget_add_css_class(A.lbl_pos, "gp-time"); gtk_widget_add_css_class(A.lbl_dur, "gp-time");
	A.scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 1, 0.01); gtk_widget_set_hexpand(A.scale, TRUE); gtk_scale_set_draw_value(GTK_SCALE(A.scale), FALSE);
	g_signal_connect(A.scale, "value-changed", G_CALLBACK(scale_changed), NULL);
	GtkGesture *sg = gtk_gesture_click_new(); gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(sg), GTK_PHASE_CAPTURE);
	g_signal_connect(sg, "pressed", G_CALLBACK(scale_pressed), NULL); g_signal_connect(sg, "released", G_CALLBACK(scale_released), NULL); g_signal_connect(sg, "cancel", G_CALLBACK(scale_released), NULL); g_signal_connect(sg, "unpaired-release", G_CALLBACK(scale_released), NULL);
	gtk_widget_add_controller(A.scale, GTK_EVENT_CONTROLLER(sg));
	gtk_box_append(GTK_BOX(A.videobar), A.btn_play); gtk_box_append(GTK_BOX(A.videobar), A.lbl_pos); gtk_box_append(GTK_BOX(A.videobar), A.scale); gtk_box_append(GTK_BOX(A.videobar), A.lbl_dur); gtk_box_append(GTK_BOX(A.videobar), A.btn_mute);
	gtk_widget_set_visible(A.videobar, FALSE);
	GtkWidget *acts = gtk_center_box_new();
	GtkWidget *a1 = icon_button("send-to-symbolic", "gp-osd", "Поделиться", G_CALLBACK(vshare_clicked)), *a2 = icon_button("help-about-symbolic", "gp-osd", "Сведения", G_CALLBACK(show_info)), *a3 = icon_button("user-trash-symbolic", "gp-osd", "В корзину", G_CALLBACK(vdelete_clicked));
	gtk_widget_set_margin_start(a1, 22); gtk_widget_set_margin_end(a3, 22);
	gtk_center_box_set_start_widget(GTK_CENTER_BOX(acts), a1); gtk_center_box_set_center_widget(GTK_CENTER_BOX(acts), a2); gtk_center_box_set_end_widget(GTK_CENTER_BOX(acts), a3);
	gtk_box_append(GTK_BOX(A.vbottom), A.videobar); gtk_box_append(GTK_BOX(A.vbottom), acts);
	gtk_widget_set_visible(A.vbottom, FALSE); gtk_overlay_add_overlay(GTK_OVERLAY(A.root), A.vbottom);

	/* toast with undo */
	A.toast_rev = gtk_revealer_new(); gtk_revealer_set_transition_type(GTK_REVEALER(A.toast_rev), GTK_REVEALER_TRANSITION_TYPE_CROSSFADE);
	gtk_widget_set_halign(A.toast_rev, GTK_ALIGN_CENTER); gtk_widget_set_valign(A.toast_rev, GTK_ALIGN_END); gtk_widget_set_visible(A.toast_rev, FALSE);
	GtkWidget *tbx = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6); gtk_widget_add_css_class(tbx, "gp-toast");
	A.toast_label = gtk_label_new(""); A.toast_btn = gtk_button_new_with_label("Отменить"); g_signal_connect(A.toast_btn, "clicked", G_CALLBACK(undo_clicked), NULL);
	gtk_box_append(GTK_BOX(tbx), A.toast_label); gtk_box_append(GTK_BOX(tbx), A.toast_btn);
	gtk_revealer_set_child(GTK_REVEALER(A.toast_rev), tbx); gtk_overlay_add_overlay(GTK_OVERLAY(A.root), A.toast_rev);

	GtkEventController *keys = gtk_event_controller_key_new(); g_signal_connect(keys, "key-pressed", G_CALLBACK(key_pressed), NULL);
	gtk_widget_add_controller(GTK_WIDGET(A.win), keys);
	g_signal_connect(A.win, "close-request", G_CALLBACK(close_request), NULL);
	const GActionEntry win_actions[] = {
		{ "density", NULL, "i", "1", act_density }, { "favs", act_favs, NULL, "false", NULL }, { "about", act_about },
	};
	A.wact = g_simple_action_group_new();
	g_action_map_add_action_entries(G_ACTION_MAP(A.wact), win_actions, G_N_ELEMENTS(win_actions), NULL);
	g_simple_action_set_state(G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(A.wact), "density")), g_variant_new_int32(A.st_density));
	gtk_widget_insert_action_group(GTK_WIDGET(A.win), "win", G_ACTION_GROUP(A.wact));
	if (g_application_get_is_registered(A.app)) gtk_widget_insert_action_group(GTK_WIDGET(A.win), "app", G_ACTION_GROUP(A.app));
	update_topbar();
	gtk_widget_realize(GTK_WIDGET(A.win));
	A.after_paint_id = g_signal_connect(gtk_widget_get_frame_clock(GTK_WIDGET(A.win)), "after-paint", G_CALLBACK(after_paint), NULL);
	GP_MARK("window-built");
}
static void present(void) {
	gboolean first = !A.presented_once; A.presented_once = TRUE;
	gboolean was_hidden = !gtk_widget_get_visible(GTK_WIDGET(A.win));
	if (was_hidden && !first) { GP_MARK_ABS("activate"); A.want_mark_frame = TRUE; A.mark_frame_name = "shown-frame"; }
	if (first) { A.want_mark_frame = TRUE; A.mark_frame_name = "first-frame"; }
	if (A.token) { gtk_window_set_startup_id(A.win, A.token); g_clear_pointer(&A.token, g_free); }
	gtk_window_present(A.win);
	if (first) GP_MARK("presented");
}
static void on_activate(GApplication *app) { if (A.background) { A.background = FALSE; return; } if (gtk_widget_get_visible(GTK_WIDGET(A.win)) && !A.frame_painted) return; present(); if (!gp_lib_count(A.lib) && !A.first_full) { A.first_full = TRUE; g_timeout_add(250, splash_off, NULL); gp_lib_start(A.lib); A.adw_idle = g_timeout_add(350, adw_idle, NULL); } }
static void on_open(GApplication *app, GFile **files, int n, const char *hint) {
	present();
	if (!A.first_full) { A.first_full = TRUE; g_timeout_add(250, splash_off, NULL); gp_lib_start(A.lib); A.adw_idle = g_timeout_add(600, adw_idle, NULL); }
	for (int i = 0; i < n; i++) {
		g_autofree char *path = g_file_get_path(files[i]);
		if (!path) continue;
		int li = gp_lib_ensure(A.lib, path);
		if (li < 0) { toast("Не удалось открыть файл", FALSE); continue; }
		if (gp_grid_get_favs_only(A.grid)) g_action_group_activate_action(G_ACTION_GROUP(A.wact), "favs", NULL);
		int pos = gp_grid_pos_of_item(A.grid, li);
		if (pos >= 0) { GP_MARK_ABS("open-file"); gp_grid_scroll_to(A.grid, pos); open_viewer(pos, FALSE); }
		break;
	}
}
static void on_startup(GApplication *app) {
	const GActionEntry app_actions[] = { { "quit", act_quit }, { "test", act_test, "s" } };
	g_action_map_add_action_entries(G_ACTION_MAP(app), app_actions, G_N_ELEMENTS(app_actions), NULL);
	g_application_hold(app); /* resident: the window is hidden, not destroyed, when closed */
	if (A.win) gtk_widget_insert_action_group(GTK_WIDGET(A.win), "app", G_ACTION_GROUP(app));
	GP_MARK("registered");
}
/* A plain GApplication, not GtkApplication: the latter talks to the session manager synchronously at
 * start-up (about 120 ms here). The one thing of it we need is the activation token of a launch. */
#define GP_TYPE_APP (gp_app_get_type())
G_DECLARE_FINAL_TYPE(GpApp, gp_app, GP, APP, GApplication)
struct _GpApp { GApplication parent; };
G_DEFINE_FINAL_TYPE(GpApp, gp_app, G_TYPE_APPLICATION)
static void gp_app_before_emit(GApplication *app, GVariant *platform_data) {
	const char *token = NULL;
	if (!g_variant_lookup(platform_data, "activation-token", "&s", &token)) g_variant_lookup(platform_data, "desktop-startup-id", "&s", &token);
	g_free(A.token); A.token = g_strdup(token);
}
static void gp_app_class_init(GpAppClass *k) { G_APPLICATION_CLASS(k)->before_emit = gp_app_before_emit; }
static void gp_app_init(GpApp *a) {}
int gp_main(int argc, char **argv, double t0_ms, void (*splash_done)(void), int primary, int show_now) {
	gp_t0_ms = t0_ms; gp_marks = g_getenv("GPPP_MARK") != NULL;
	GP_MARK("core-loaded");
	A.splash_done = splash_done;
	A.trash = g_array_new(FALSE, FALSE, sizeof(Trashed));
	A.lib = gp_lib_new();
	state_load();
	GP_MARK("index-loaded");
	A.app = g_object_new(GP_TYPE_APP, "application-id", APP_ID, "flags", G_APPLICATION_HANDLES_OPEN, NULL);
	g_signal_connect(A.app, "startup", G_CALLBACK(on_startup), NULL);
	g_signal_connect(A.app, "activate", G_CALLBACK(on_activate), NULL);
	g_signal_connect(A.app, "open", G_CALLBACK(on_open), NULL);
	A.background = !show_now;
	if (primary) {
		/* Start-up knobs, each one measured on the phone (docs/measurements.md). They are set for our own
		 * initialisation only and removed again below, so that programs we launch do not inherit them. */
		static const char *knob[][2] = {
			{ "GSK_RENDERER", "gl" },        /* the GL renderer; Vulkan does not exist on this GPU */
			{ "GDK_DISABLE", "vulkan" },     /* ...so do not probe for it either */
			{ "GDK_DEBUG", "no-portals" },   /* settings straight from GSettings: no portal round trip (45 ms) */
			{ "GTK_THEME", "Empty" },        /* do not parse the default theme (65 ms); the chrome has its own rules */
		};
		gboolean set[G_N_ELEMENTS(knob)];
		for (guint i = 0; i < G_N_ELEMENTS(knob); i++) if ((set[i] = !g_getenv(knob[i][0]))) g_setenv(knob[i][0], knob[i][1], TRUE);
		gtk_init();
		GP_MARK("gtk-init");
		gtk_settings_get_default();
		GP_MARK("settings");
		build_window(); /* realised: renderer chosen, GL context made */
		for (guint i = 0; i < G_N_ELEMENTS(knob); i++) if (set[i]) g_unsetenv(knob[i][0]);
		if (show_now) { /* window first, session bus after the first frame */
			on_activate(A.app);
			while (!A.frame_painted) g_main_context_iteration(NULL, TRUE);
		}
	}
	int rc = g_application_run(A.app, argc, argv);
	if (A.splash_done) A.splash_done();
	return rc;
}
