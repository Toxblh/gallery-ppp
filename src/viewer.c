/* viewer.c: see viewer.h */
#define _GNU_SOURCE
#include <glib/gstdio.h>
#include "viewer.h"
#include "mp4fix.h"
#include "img.h"
#include "util.h"
#include <gst/gst.h>
#include <fcntl.h>
#include <math.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define TILE 1024
#define GAP 20
enum { CLOSED, OPENING, OPEN, CLOSING };
enum { D_NONE, D_SWIPE, D_PULL, D_PAN, D_ZOOM, D_UP };
enum { DONE_NONE, DONE_NEXT, DONE_PREV, DONE_CLOSE, DONE_OPEN };

typedef struct {
	int pos; guint32 id; int kind;
	int iw, ih;                 /* upright size of the original (or of the thumbnail if unknown) */
	GdkTexture *thumb, *fit;
	gboolean fit_requested;
} Slot;
typedef struct { guint32 id; int w, h; GBytes *bytes; GPtrArray *tiles; gboolean requested; } Full;
typedef struct { GpViewer *v; guint32 id; char *path; int level, need_w, need_h, orient, prio; guint serial; GBytes *bytes; GdkTexture *tex; int w, h; double ms; } Job;

struct _GpViewer {
	GtkWidget parent;
	GpLib *lib; GpGrid *grid;
	int state; Slot s[3]; Full full;
	double z, px, py, swipe_x, pull_y; int drag; gboolean chrome_tap_pending; guint tap_id;
	/* animation */
	guint tick; double a_t0, a_dur; int a_done; double a_from[5], a_to[5];
	graphene_rect_t tr_img0, tr_clip0, tr_img1, tr_clip1; double tr_t; /* open/close interpolation */
	/* gestures */
	double g_z0, g_px0, g_py0, g_fx, g_fy; double vel_t[6], vel_x[6], vel_y[6]; int vel_n;
	GThreadPool *pool; guint serial; GMutex want_lock; guint32 want[3], want_full;
	/* marks */
	gboolean mark_thumb, mark_sharp; int painted_level; gulong after_paint_id;
	/* video */
	GstElement *play; GdkPaintable *vpaint; gboolean playing, seeking, muted, video_ready, want_play; double pending_seek; gboolean pending_final, has_pending_seek;
	guint pos_timer, bus_watch; int vrot; char *decoder; guint32 video_id; char *verror; GpMp4 *vfix;
};
G_DEFINE_FINAL_TYPE(GpViewer, gp_viewer, GTK_TYPE_WIDGET)
enum { SIG_CHANGED, SIG_CLOSED, SIG_TAP, SIG_VIDEO, SIG_UP, N_SIG };
static guint sig[N_SIG];
static void video_stop(GpViewer *v);
static void video_start(GpViewer *v);
static void video_size(GpViewer *v);

/* ---------- decoding (worker threads) ---------- */
static gboolean job_done(gpointer data) {
	Job *j = data; GpViewer *v = j->v;
	if (j->level == 0) {
		for (int i = 0; i < 3; i++) if (v->s[i].pos >= 0 && v->s[i].id == j->id && !v->s[i].fit) {
			if (j->tex) v->s[i].fit = g_object_ref(j->tex);
			else if (j->bytes) v->s[i].fit = gdk_memory_texture_new(j->w, j->h, GDK_MEMORY_R8G8B8A8_PREMULTIPLIED, j->bytes, (gsize)j->w * 4);
			if (v->s[i].fit && v->s[i].iw <= 0) { v->s[i].iw = j->w; v->s[i].ih = j->h; }
			if (gp_marks && i == 1) fprintf(stderr, "MARKABS fit-decoded    %.1f (%dx%d, %.0f ms in worker)\n", gp_now_ms(), j->w, j->h, j->ms);
			gtk_widget_queue_draw(GTK_WIDGET(v));
		}
	} else if (j->bytes && v->full.id == j->id && v->s[1].pos >= 0 && v->s[1].id == j->id && !v->full.tiles) {
		v->full.w = j->w; v->full.h = j->h; v->full.bytes = g_bytes_ref(j->bytes);
		v->full.tiles = g_ptr_array_new_with_free_func(g_object_unref);
		gsize stride = (gsize)j->w * 4;
		for (int ty = 0; ty < j->h; ty += TILE) for (int tx = 0; tx < j->w; tx += TILE) {
			int tw = MIN(TILE, j->w - tx), th = MIN(TILE, j->h - ty);
			GBytes *sub = g_bytes_new_from_bytes(j->bytes, ty * stride + (gsize)tx * 4, (gsize)(th - 1) * stride + (gsize)tw * 4);
			g_ptr_array_add(v->full.tiles, gdk_memory_texture_new(tw, th, GDK_MEMORY_R8G8B8A8_PREMULTIPLIED, sub, stride));
			g_bytes_unref(sub);
		}
		if (gp_marks) fprintf(stderr, "MARKABS full-decoded   %.1f (%dx%d, %.0f ms in worker)\n", gp_now_ms(), j->w, j->h, j->ms);
		gtk_widget_queue_draw(GTK_WIDGET(v));
	}
	if (j->bytes) g_bytes_unref(j->bytes);
	g_clear_object(&j->tex);
	g_free(j->path); g_free(j); g_object_unref(v);
	return G_SOURCE_REMOVE;
}
static void job_run(gpointer data, gpointer user) {
	Job *j = data; GpViewer *v = j->v;
	g_mutex_lock(&v->want_lock);
	gboolean wanted = j->level == 0 ? (v->want[0] == j->id || v->want[1] == j->id || v->want[2] == j->id) : v->want_full == j->id;
	g_mutex_unlock(&v->want_lock);
	double t0 = gp_now_ms();
	if (wanted) {
		const char *dot = strrchr(j->path, '.');
		if (dot && (!g_ascii_strcasecmp(dot, ".jpg") || !g_ascii_strcasecmp(dot, ".jpeg"))) {
			int fd = open(j->path, O_RDONLY | O_CLOEXEC); struct stat st;
			if (fd >= 0 && !fstat(fd, &st) && st.st_size > 0) {
				guint8 *m = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
				if (m != MAP_FAILED) {
					madvise(m, st.st_size, MADV_WILLNEED);
					int w, h; guint8 *px = gp_jpeg_decode(m, st.st_size, j->need_w, j->need_h, &w, &h);
					munmap(m, st.st_size);
					if (px) {
						int ow, oh; guint8 *up = gp_orient_rgbx(px, w, h, j->orient, &ow, &oh);
						if (up != px) free(px);
						j->bytes = g_bytes_new_with_free_func(up, (gsize)ow * oh * 4, free, up); j->w = ow; j->h = oh;
					}
				}
			}
			if (fd >= 0) close(fd);
		} else if (j->level == 0) {
			j->tex = gdk_texture_new_from_filename(j->path, NULL);
			if (j->tex) { j->w = gdk_texture_get_width(j->tex); j->h = gdk_texture_get_height(j->tex); }
		}
	}
	j->ms = gp_now_ms() - t0;
	g_main_context_invoke_full(NULL, G_PRIORITY_HIGH, job_done, j, NULL);
}
static int job_order(gconstpointer a, gconstpointer b, gpointer u) { const Job *x = a, *y = b; return x->prio != y->prio ? y->prio - x->prio : (int)y->serial - (int)x->serial; }
static void fit_size(GpViewer *v, Slot *s, graphene_rect_t *r) {
	double W = gtk_widget_get_width(GTK_WIDGET(v)), H = gtk_widget_get_height(GTK_WIDGET(v));
	double iw = MAX(1, s->iw), ih = MAX(1, s->ih), k = MIN(W / iw, H / ih);
	*r = GRAPHENE_RECT_INIT((W - iw * k) / 2, (H - ih * k) / 2, iw * k, ih * k);
}
static void request(GpViewer *v, Slot *s, int level, int prio) {
	if (s->pos < 0 || s->kind != GP_PHOTO) return;
	int li = gp_grid_shown_item(v->grid, s->pos); if (li < 0) return;
	const GpItem *it = gp_lib_item(v->lib, li);
	Job *j = g_new0(Job, 1);
	j->v = g_object_ref(v); j->id = s->id; j->path = g_strdup(gp_lib_path(v->lib, li)); j->level = level; j->orient = it->orient; j->prio = prio; j->serial = ++v->serial;
	if (level == 0) {
		GdkSurface *surf = gtk_native_get_surface(gtk_widget_get_native(GTK_WIDGET(v)));
		double scale = surf ? gdk_surface_get_scale(surf) : 1.75;
		graphene_rect_t r; fit_size(v, s, &r);
		int nw = (int)(r.size.width * scale), nh = (int)(r.size.height * scale);
		if (nw < 64 || nh < 64) { nw = 720; nh = 540; }
		if (it->orient >= 5) { int t = nw; nw = nh; nh = t; }
		j->need_w = nw * 0.95; j->need_h = nh * 0.95; /* a hair below the screen size still counts as sharp */
	}
	g_thread_pool_push(v->pool, j, NULL);
}

/* ---------- slots ---------- */
static void slot_clear(Slot *s) { g_clear_object(&s->thumb); g_clear_object(&s->fit); memset(s, 0, sizeof *s); s->pos = -1; }
static void full_clear(GpViewer *v) {
	if (v->full.tiles) g_ptr_array_unref(v->full.tiles);
	if (v->full.bytes) g_bytes_unref(v->full.bytes);
	memset(&v->full, 0, sizeof v->full);
	g_mutex_lock(&v->want_lock); v->want_full = 0; g_mutex_unlock(&v->want_lock);
}
static void slot_load(GpViewer *v, Slot *s, int pos) {
	slot_clear(s);
	int li = pos >= 0 ? gp_grid_shown_item(v->grid, pos) : -1;
	if (li < 0) return;
	const GpItem *it = gp_lib_item(v->lib, li);
	s->pos = pos; s->id = it->id; s->kind = it->kind; s->iw = it->width; s->ih = it->height;
	if (it->thumb_len) { /* 0.5 ms: decoded right here so the very next frame has a picture */
		guint8 *jpg = gp_atlas_read(gp_lib_atlas_fd(v->lib), it->thumb_off, it->thumb_len); int w, h;
		guint8 *px = jpg ? gp_jpeg_decode(jpg, it->thumb_len, 0, 0, &w, &h) : NULL;
		if (px) {
			GBytes *b = g_bytes_new_with_free_func(px, (gsize)w * h * 4, free, px);
			s->thumb = gdk_memory_texture_new(w, h, GDK_MEMORY_R8G8B8A8_PREMULTIPLIED, b, (gsize)w * 4); g_bytes_unref(b);
			if (s->iw <= 0 || s->ih <= 0) { s->iw = w; s->ih = h; }
		}
		g_free(jpg);
	}
	if (s->iw <= 0 || s->ih <= 0) { s->iw = 4; s->ih = 3; }
}
static void update_wants(GpViewer *v) {
	g_mutex_lock(&v->want_lock);
	for (int i = 0; i < 3; i++) v->want[i] = v->s[i].pos >= 0 ? v->s[i].id : 0;
	g_mutex_unlock(&v->want_lock);
	if (v->s[1].pos >= 0 && !v->s[1].fit && !v->s[1].fit_requested) { v->s[1].fit_requested = TRUE; request(v, &v->s[1], 0, 2); }
	for (int i = 0; i < 3; i += 2) if (v->s[i].pos >= 0 && !v->s[i].fit && !v->s[i].fit_requested) { v->s[i].fit_requested = TRUE; request(v, &v->s[i], 0, 1); }
}
static void set_current(GpViewer *v, int pos) {
	video_stop(v);
	full_clear(v);
	int n = gp_grid_n_shown(v->grid);
	for (int i = 0; i < 3; i++) { int p = pos - 1 + i; slot_load(v, &v->s[i], p >= 0 && p < n ? p : -1); }
	v->z = 1; v->px = v->py = v->swipe_x = v->pull_y = 0;
	update_wants(v);
	if (v->s[1].kind == GP_VIDEO && v->state != CLOSED) video_start(v);
	g_signal_emit(v, sig[SIG_CHANGED], 0);
	gtk_widget_queue_draw(GTK_WIDGET(v));
}
static void shift(GpViewer *v, int dir) { /* dir +1: the next picture becomes current; decoded neighbours are kept */
	video_stop(v);
	full_clear(v);
	int n = gp_grid_n_shown(v->grid), pos = v->s[1].pos + dir;
	if (dir > 0) { slot_clear(&v->s[0]); v->s[0] = v->s[1]; v->s[1] = v->s[2]; memset(&v->s[2], 0, sizeof(Slot)); slot_load(v, &v->s[2], pos + 1 < n ? pos + 1 : -1); }
	else { slot_clear(&v->s[2]); v->s[2] = v->s[1]; v->s[1] = v->s[0]; memset(&v->s[0], 0, sizeof(Slot)); slot_load(v, &v->s[0], pos - 1 >= 0 ? pos - 1 : -1); }
	v->z = 1; v->px = v->py = v->swipe_x = v->pull_y = 0;
	update_wants(v);
	gp_grid_scroll_to(v->grid, v->s[1].pos);
	if (v->s[1].kind == GP_VIDEO) video_start(v);
	g_signal_emit(v, sig[SIG_CHANGED], 0);
}

/* ---------- drawing ---------- */
static void cur_rect(GpViewer *v, Slot *s, graphene_rect_t *r) {
	graphene_rect_t f; fit_size(v, s, &f);
	double cx = f.origin.x + f.size.width / 2 + v->px, cy = f.origin.y + f.size.height / 2 + v->py;
	*r = GRAPHENE_RECT_INIT(cx - f.size.width * v->z / 2, cy - f.size.height * v->z / 2, f.size.width * v->z, f.size.height * v->z);
}
static double max_zoom(GpViewer *v) {
	graphene_rect_t f; fit_size(v, &v->s[1], &f);
	GdkSurface *surf = gtk_native_get_surface(gtk_widget_get_native(GTK_WIDGET(v))); double scale = surf ? gdk_surface_get_scale(surf) : 1.75;
	return MAX(3.0, v->s[1].iw / (f.size.width * scale) * 2.0);
}
static void draw_slot(GpViewer *v, GtkSnapshot *snap, Slot *s, const graphene_rect_t *r, gboolean is_cur) {
	int W = gtk_widget_get_width(GTK_WIDGET(v)), H = gtk_widget_get_height(GTK_WIDGET(v));
	if (is_cur && v->vpaint && v->video_ready && s->kind == GP_VIDEO && gdk_paintable_get_intrinsic_width(v->vpaint) > 0) {
		gtk_snapshot_save(snap);
		if (v->vrot) {
			gtk_snapshot_translate(snap, &GRAPHENE_POINT_INIT(r->origin.x + r->size.width / 2, r->origin.y + r->size.height / 2));
			gtk_snapshot_rotate(snap, v->vrot);
			gboolean sw = v->vrot == 90 || v->vrot == 270; double w = sw ? r->size.height : r->size.width, h = sw ? r->size.width : r->size.height;
			gtk_snapshot_translate(snap, &GRAPHENE_POINT_INIT(-w / 2, -h / 2));
			gdk_paintable_snapshot(v->vpaint, snap, w, h);
		} else {
			gtk_snapshot_translate(snap, &r->origin);
			gdk_paintable_snapshot(v->vpaint, snap, r->size.width, r->size.height);
		}
		gtk_snapshot_restore(snap);
		return;
	}
	if (is_cur && v->full.tiles && v->full.id == s->id && v->z > 1.01) {
		if (s->fit) gtk_snapshot_append_texture(snap, s->fit, r); /* under tiles that are not uploaded yet */
		double k = r->size.width / v->full.w; int i = 0;
		for (int ty = 0; ty < v->full.h; ty += TILE) for (int tx = 0; tx < v->full.w; tx += TILE, i++) {
			int tw = MIN(TILE, v->full.w - tx), th = MIN(TILE, v->full.h - ty);
			graphene_rect_t tr = GRAPHENE_RECT_INIT(r->origin.x + tx * k, r->origin.y + ty * k, tw * k, th * k);
			if (tr.origin.x > W || tr.origin.y > H || tr.origin.x + tr.size.width < 0 || tr.origin.y + tr.size.height < 0) continue;
			gtk_snapshot_append_scaled_texture(snap, v->full.tiles->pdata[i], GSK_SCALING_FILTER_TRILINEAR, &tr);
		}
		if (is_cur) v->painted_level = 2;
		return;
	}
	GdkTexture *t = s->fit ? s->fit : s->thumb;
	if (t) gtk_snapshot_append_texture(snap, t, r);
	else gtk_snapshot_append_color(snap, &(GdkRGBA){ 0.16f, 0.16f, 0.18f, 1 }, r);
	if (is_cur) v->painted_level = s->fit ? 1 : 0;
}
static void lerp_rect(const graphene_rect_t *a, const graphene_rect_t *b, double t, graphene_rect_t *o) {
	*o = GRAPHENE_RECT_INIT(a->origin.x + (b->origin.x - a->origin.x) * t, a->origin.y + (b->origin.y - a->origin.y) * t,
	                        a->size.width + (b->size.width - a->size.width) * t, a->size.height + (b->size.height - a->size.height) * t);
}
static void gp_viewer_snapshot(GtkWidget *w, GtkSnapshot *snap) {
	GpViewer *v = GP_VIEWER(w);
	if (v->state == CLOSED || v->s[1].pos < 0) return;
	int W = gtk_widget_get_width(w), H = gtk_widget_get_height(w);
	graphene_rect_t all = GRAPHENE_RECT_INIT(0, 0, W, H);
	if (v->state == OPENING || v->state == CLOSING) {
		double t = v->tr_t; graphene_rect_t img, clip;
		lerp_rect(&v->tr_img0, &v->tr_img1, t, &img); lerp_rect(&v->tr_clip0, &v->tr_clip1, t, &clip);
		double alpha = v->state == OPENING ? t : (1 - t) * (1 - MIN(1, v->pull_y / (H * 0.5)));
		gtk_snapshot_append_color(snap, &(GdkRGBA){ 0, 0, 0, alpha }, &all);
		gtk_snapshot_push_clip(snap, &clip);
		draw_slot(v, snap, &v->s[1], &img, TRUE);
		gtk_snapshot_pop(snap);
		return;
	}
	double pull = MAX(0, v->pull_y), pk = 1 - MIN(pull / H, 1) * 0.45;
	gtk_snapshot_append_color(snap, &(GdkRGBA){ 0, 0, 0, 1 - MIN(1, pull / (H * 0.5)) }, &all);
	gtk_snapshot_push_clip(snap, &all);
	graphene_rect_t r; cur_rect(v, &v->s[1], &r);
	if (pull > 0 || v->pull_y < 0) { /* follow the finger and shrink */
		double cx = r.origin.x + r.size.width / 2, cy = r.origin.y + r.size.height / 2 + v->pull_y;
		r = GRAPHENE_RECT_INIT(cx - r.size.width * pk / 2 + v->swipe_x, cy - r.size.height * pk / 2, r.size.width * pk, r.size.height * pk);
	} else r.origin.x += v->swipe_x;
	if (v->swipe_x != 0) for (int i = 0; i < 3; i += 2) if (v->s[i].pos >= 0) {
		graphene_rect_t f; fit_size(v, &v->s[i], &f); f.origin.x += v->swipe_x + (i ? 1 : -1) * (W + GAP);
		if (f.origin.x < W && f.origin.x + f.size.width > 0) draw_slot(v, snap, &v->s[i], &f, FALSE);
	}
	draw_slot(v, snap, &v->s[1], &r, TRUE);
	if (v->verror && v->s[1].kind == GP_VIDEO && v->video_id == v->s[1].id && v->swipe_x == 0 && pull == 0) { /* say why nothing plays */
		PangoLayout *pl = gtk_widget_create_pango_layout(w, NULL);
		g_autofree char *esc = g_markup_escape_text(v->verror, -1), *mk = g_strdup_printf("<b>Не удалось открыть видео</b>\n<span size=\"smaller\">%s</span>", esc);
		pango_layout_set_markup(pl, mk, -1); pango_layout_set_alignment(pl, PANGO_ALIGN_CENTER); pango_layout_set_width(pl, MAX(W - 48, 100) * PANGO_SCALE); pango_layout_set_wrap(pl, PANGO_WRAP_WORD_CHAR);
		int tw, th; pango_layout_get_pixel_size(pl, &tw, &th);
		gtk_snapshot_append_color(snap, &(GdkRGBA){ 0, 0, 0, 0.55 }, &GRAPHENE_RECT_INIT(0, (H - th) / 2 - 16, W, th + 32));
		gtk_snapshot_save(snap); gtk_snapshot_translate(snap, &GRAPHENE_POINT_INIT(24, (H - th) / 2));
		gtk_snapshot_append_layout(snap, pl, &(GdkRGBA){ 1, 1, 1, 1 }); gtk_snapshot_restore(snap);
		g_object_unref(pl);
	}
	gtk_snapshot_pop(snap);
}
static void after_paint(GdkFrameClock *c, GpViewer *v) {
	if (v->state == CLOSED || !gp_marks) return;
	if (v->mark_thumb) { v->mark_thumb = FALSE; fprintf(stderr, "MARKABS viewer-painted %.1f (level %d)\n", gp_now_ms(), v->painted_level); }
	if (v->mark_sharp && v->painted_level >= 1) { v->mark_sharp = FALSE; fprintf(stderr, "MARKABS viewer-sharp   %.1f\n", gp_now_ms()); }
}
static void gp_viewer_realize(GtkWidget *w) {
	GTK_WIDGET_CLASS(gp_viewer_parent_class)->realize(w);
	GpViewer *v = GP_VIEWER(w);
	v->after_paint_id = g_signal_connect(gtk_widget_get_frame_clock(w), "after-paint", G_CALLBACK(after_paint), v);
}
static void gp_viewer_unrealize(GtkWidget *w) {
	GpViewer *v = GP_VIEWER(w);
	if (v->after_paint_id) { g_signal_handler_disconnect(gtk_widget_get_frame_clock(w), v->after_paint_id); v->after_paint_id = 0; }
	GTK_WIDGET_CLASS(gp_viewer_parent_class)->unrealize(w);
}

/* ---------- animation ---------- */
static double *avar(GpViewer *v, int i) { double *p[5] = { &v->z, &v->px, &v->py, &v->swipe_x, &v->pull_y }; return p[i]; }
static void finish_close(GpViewer *v) {
	video_stop(v); full_clear(v);
	for (int i = 0; i < 3; i++) slot_clear(&v->s[i]);
	g_mutex_lock(&v->want_lock); v->want[0] = v->want[1] = v->want[2] = 0; g_mutex_unlock(&v->want_lock);
	v->state = CLOSED; v->pull_y = 0;
	gtk_widget_set_can_target(GTK_WIDGET(v), FALSE);
	gtk_widget_queue_draw(GTK_WIDGET(v));
	g_signal_emit(v, sig[SIG_CLOSED], 0);
}
static gboolean anim_tick(GtkWidget *w, GdkFrameClock *c, gpointer d) {
	GpViewer *v = GP_VIEWER(w);
	double t = CLAMP((gp_now_ms() - v->a_t0) / v->a_dur, 0, 1), e = 1 - (1 - t) * (1 - t) * (1 - t);
	if (v->state == OPENING || v->state == CLOSING) v->tr_t = e;
	else for (int i = 0; i < 5; i++) *avar(v, i) = v->a_from[i] + (v->a_to[i] - v->a_from[i]) * e;
	gtk_widget_queue_draw(w);
	if (t < 1) return G_SOURCE_CONTINUE;
	v->tick = 0;
	int done = v->a_done; v->a_done = DONE_NONE;
	if (done == DONE_NEXT) shift(v, 1); else if (done == DONE_PREV) shift(v, -1);
	else if (done == DONE_CLOSE) finish_close(v);
	else if (done == DONE_OPEN) { v->state = OPEN; if (v->s[1].kind == GP_VIDEO) video_start(v); }
	return G_SOURCE_REMOVE;
}
static void animate(GpViewer *v, double z, double px, double py, double sx, double pull, double dur, int done) {
	for (int i = 0; i < 5; i++) v->a_from[i] = *avar(v, i);
	v->a_to[0] = z; v->a_to[1] = px; v->a_to[2] = py; v->a_to[3] = sx; v->a_to[4] = pull;
	v->a_t0 = gp_now_ms(); v->a_dur = dur; v->a_done = done;
	if (!v->tick) v->tick = gtk_widget_add_tick_callback(GTK_WIDGET(v), anim_tick, NULL, NULL);
}
static void clamp_pan(GpViewer *v, double z, double *px, double *py) {
	double W = gtk_widget_get_width(GTK_WIDGET(v)), H = gtk_widget_get_height(GTK_WIDGET(v));
	graphene_rect_t f; fit_size(v, &v->s[1], &f);
	double mx = MAX(0, (f.size.width * z - W) / 2), my = MAX(0, (f.size.height * z - H) / 2);
	*px = CLAMP(*px, -mx, mx); *py = CLAMP(*py, -my, my);
}
static gboolean tile_rect_in_viewer(GpViewer *v, int pos, graphene_rect_t *r) {
	graphene_rect_t t;
	if (pos < 0 || !gp_grid_tile_rect(v->grid, pos, &t)) return FALSE;
	graphene_point_t p;
	if (!gtk_widget_compute_point(GTK_WIDGET(v->grid), GTK_WIDGET(v), &t.origin, &p)) return FALSE;
	*r = GRAPHENE_RECT_INIT(p.x, p.y, t.size.width, t.size.height);
	return TRUE;
}
/* the picture rectangle that covers a square tile the way the grid crops it */
static void cover_rect(Slot *s, const graphene_rect_t *tile, graphene_rect_t *img) {
	double iw = MAX(1, s->iw), ih = MAX(1, s->ih), k = MAX(tile->size.width / iw, tile->size.height / ih);
	*img = GRAPHENE_RECT_INIT(tile->origin.x + (tile->size.width - iw * k) / 2, tile->origin.y + (tile->size.height - ih * k) / 2, iw * k, ih * k);
}
static void maybe_full(GpViewer *v) {
	Slot *s = &v->s[1];
	if (s->pos < 0 || s->kind != GP_PHOTO || v->z <= 1.15 || !s->fit || v->full.requested) return;
	graphene_rect_t f; fit_size(v, s, &f);
	GdkSurface *surf = gtk_native_get_surface(gtk_widget_get_native(GTK_WIDGET(v))); double scale = surf ? gdk_surface_get_scale(surf) : 1.75;
	if (gdk_texture_get_width(s->fit) >= s->iw || gdk_texture_get_width(s->fit) >= f.size.width * v->z * scale) return; /* already as sharp as needed */
	v->full.requested = TRUE; v->full.id = s->id;
	g_mutex_lock(&v->want_lock); v->want_full = s->id; g_mutex_unlock(&v->want_lock);
	request(v, s, 1, 3);
}

/* ---------- public ---------- */
void gp_viewer_open(GpViewer *v, guint pos, gboolean anim) {
	if (v->tick) { gtk_widget_remove_tick_callback(GTK_WIDGET(v), v->tick); v->tick = 0; }
	v->state = OPEN;
	gtk_widget_set_can_target(GTK_WIDGET(v), TRUE);
	v->mark_thumb = v->mark_sharp = TRUE; v->painted_level = -1;
	set_current(v, pos);
	graphene_rect_t tile;
	if (anim && gtk_widget_get_mapped(GTK_WIDGET(v)) && tile_rect_in_viewer(v, pos, &tile)) {
		v->state = OPENING; v->tr_t = 0;
		cover_rect(&v->s[1], &tile, &v->tr_img0); v->tr_clip0 = tile;
		fit_size(v, &v->s[1], &v->tr_img1); v->tr_clip1 = v->tr_img1;
		v->a_t0 = gp_now_ms(); v->a_dur = 220; v->a_done = DONE_OPEN;
		v->tick = gtk_widget_add_tick_callback(GTK_WIDGET(v), anim_tick, NULL, NULL);
	}
	gtk_widget_queue_draw(GTK_WIDGET(v));
}
void gp_viewer_close(GpViewer *v, gboolean anim) {
	if (v->state == CLOSED || v->state == CLOSING) return;
	if (v->tick) { gtk_widget_remove_tick_callback(GTK_WIDGET(v), v->tick); v->tick = 0; }
	video_stop(v);
	graphene_rect_t tile, r;
	if (!anim || !gtk_widget_get_mapped(GTK_WIDGET(v))) { finish_close(v); return; }
	int H = gtk_widget_get_height(GTK_WIDGET(v));
	cur_rect(v, &v->s[1], &r);
	if (v->pull_y != 0) { double pk = 1 - MIN(MAX(0, v->pull_y) / H, 1) * 0.45, cx = r.origin.x + r.size.width / 2, cy = r.origin.y + r.size.height / 2 + v->pull_y; r = GRAPHENE_RECT_INIT(cx - r.size.width * pk / 2, cy - r.size.height * pk / 2, r.size.width * pk, r.size.height * pk); }
	v->tr_img0 = r; v->tr_clip0 = r;
	if (tile_rect_in_viewer(v, v->s[1].pos, &tile)) { cover_rect(&v->s[1], &tile, &v->tr_img1); v->tr_clip1 = tile; }
	else { v->tr_img1 = GRAPHENE_RECT_INIT(r.origin.x + r.size.width * 0.25, r.origin.y + r.size.height * 0.25 + H * 0.3, r.size.width * 0.5, r.size.height * 0.5); v->tr_clip1 = v->tr_img1; }
	v->state = CLOSING; v->tr_t = 0;
	v->a_t0 = gp_now_ms(); v->a_dur = 200; v->a_done = DONE_CLOSE;
	v->tick = gtk_widget_add_tick_callback(GTK_WIDGET(v), anim_tick, NULL, NULL);
}
gboolean gp_viewer_is_open(GpViewer *v) { return v->state != CLOSED; }
int gp_viewer_get_pos(GpViewer *v) { return v->state == CLOSED ? -1 : v->s[1].pos; }
int gp_viewer_get_item(GpViewer *v) { return v->state == CLOSED || v->s[1].pos < 0 ? -1 : gp_lib_find_id(v->lib, v->s[1].id); }
void gp_viewer_refresh(GpViewer *v) {
	if (v->state == CLOSED) return;
	int li = gp_lib_find_id(v->lib, v->s[1].id), pos = li >= 0 ? gp_grid_pos_of_item(v->grid, li) : -1, n = gp_grid_n_shown(v->grid);
	if (pos < 0) { /* the current picture is gone: show what took its place */
		if (!n) { gp_viewer_close(v, FALSE); return; }
		set_current(v, MIN(v->s[1].pos, n - 1));
		return;
	}
	/* same picture; neighbours and positions may have changed */
	gboolean same = v->s[1].pos == pos;
	for (int i = 0; i < 3 && same; i += 2) { int p = pos - 1 + i, l = p >= 0 && p < n ? gp_grid_shown_item(v->grid, p) : -1; guint32 id = l >= 0 ? gp_lib_item(v->lib, l)->id : 0; if ((v->s[i].pos >= 0 ? v->s[i].id : 0) != id) same = FALSE; }
	if (same) { /* a thumbnail may have arrived */
		if (!v->s[1].thumb) { Slot keep = v->s[1]; memset(&v->s[1], 0, sizeof(Slot)); slot_load(v, &v->s[1], pos); v->s[1].fit = keep.fit; v->s[1].fit_requested = keep.fit_requested; g_clear_object(&keep.thumb); if (keep.fit && keep.iw > 0) { v->s[1].iw = keep.iw; v->s[1].ih = keep.ih; } gtk_widget_queue_draw(GTK_WIDGET(v)); g_signal_emit(v, sig[SIG_CHANGED], 0); }
		return;
	}
	Slot keep = v->s[1]; memset(&v->s[1], 0, sizeof(Slot)); v->s[1].pos = -1;
	slot_clear(&v->s[0]); slot_clear(&v->s[2]);
	slot_load(v, &v->s[1], pos);
	if (keep.fit) { v->s[1].fit = keep.fit; v->s[1].fit_requested = TRUE; keep.fit = NULL; }
	g_clear_object(&keep.thumb);
	slot_load(v, &v->s[0], pos > 0 ? pos - 1 : -1); slot_load(v, &v->s[2], pos + 1 < n ? pos + 1 : -1);
	update_wants(v);
	g_signal_emit(v, sig[SIG_CHANGED], 0);
	gtk_widget_queue_draw(GTK_WIDGET(v));
}
void gp_viewer_step(GpViewer *v, int dir) {
	if (v->state != OPEN || v->tick) return;
	int W = gtk_widget_get_width(GTK_WIDGET(v));
	if (v->s[1 + dir].pos < 0) return;
	animate(v, 1, 0, 0, -dir * (W + GAP), 0, 220, dir > 0 ? DONE_NEXT : DONE_PREV);
}
void gp_viewer_trim(GpViewer *v) { if (v->state == CLOSED) { full_clear(v); for (int i = 0; i < 3; i++) slot_clear(&v->s[i]); } }

/* ---------- gestures ---------- */
static void vel_add(GpViewer *v, double x, double y) {
	if (v->vel_n == 6) { memmove(v->vel_t, v->vel_t + 1, 5 * sizeof(double)); memmove(v->vel_x, v->vel_x + 1, 5 * sizeof(double)); memmove(v->vel_y, v->vel_y + 1, 5 * sizeof(double)); v->vel_n = 5; }
	v->vel_t[v->vel_n] = gp_now_ms(); v->vel_x[v->vel_n] = x; v->vel_y[v->vel_n] = y; v->vel_n++;
}
static void vel_get(GpViewer *v, double *vx, double *vy) {
	*vx = *vy = 0;
	if (v->vel_n < 2) return;
	int a = 0, b = v->vel_n - 1;
	while (a < b - 1 && v->vel_t[b] - v->vel_t[a] > 90) a++;
	double dt = (v->vel_t[b] - v->vel_t[a]) / 1000.0;
	if (dt < 0.004 || gp_now_ms() - v->vel_t[b] > 90) return;
	*vx = (v->vel_x[b] - v->vel_x[a]) / dt; *vy = (v->vel_y[b] - v->vel_y[a]) / dt;
}
static void drag_begin(GtkGestureDrag *d, double x, double y, GpViewer *v) {
	if (v->state != OPEN) { gtk_gesture_set_state(GTK_GESTURE(d), GTK_EVENT_SEQUENCE_DENIED); return; }
	if (v->tick && v->a_done == DONE_NONE) { gtk_widget_remove_tick_callback(GTK_WIDGET(v), v->tick); v->tick = 0; }
	v->drag = D_NONE; v->g_px0 = v->px; v->g_py0 = v->py; v->vel_n = 0;
}
static void drag_update(GtkGestureDrag *d, double ox, double oy, GpViewer *v) {
	if (v->state != OPEN || v->drag == D_ZOOM || (v->tick && v->a_done != DONE_NONE)) return;
	vel_add(v, ox, oy);
	if (v->drag == D_NONE) {
		if (fabs(ox) < 8 && fabs(oy) < 8) return;
		if (v->z > 1.02) v->drag = D_PAN;
		else if (fabs(ox) > fabs(oy)) v->drag = D_SWIPE;
		else v->drag = oy > 0 ? D_PULL : D_UP;
		gtk_gesture_set_state(GTK_GESTURE(d), GTK_EVENT_SEQUENCE_CLAIMED);
	}
	if (v->drag == D_PAN) { v->px = v->g_px0 + ox; v->py = v->g_py0 + oy; double cx = v->px, cy = v->py; clamp_pan(v, v->z, &cx, &cy); v->px = cx + (v->px - cx) * 0.35; v->py = cy + (v->py - cy) * 0.35; }
	else if (v->drag == D_SWIPE) { gboolean edge = (ox > 0 && v->s[0].pos < 0) || (ox < 0 && v->s[2].pos < 0); v->swipe_x = edge ? ox * 0.3 : ox; }
	else if (v->drag == D_PULL) { v->pull_y = MAX(0, oy); v->swipe_x = ox * 0.6; }
	gtk_widget_queue_draw(GTK_WIDGET(v));
}
static void drag_end(GtkGestureDrag *d, double ox, double oy, GpViewer *v) {
	if (v->state != OPEN) return;
	double vx, vy; vel_get(v, &vx, &vy);
	int W = gtk_widget_get_width(GTK_WIDGET(v)), H = gtk_widget_get_height(GTK_WIDGET(v));
	int mode = v->drag; v->drag = D_NONE;
	if (mode == D_SWIPE) {
		int dir = 0;
		if ((v->swipe_x < -W * 0.22 || vx < -450) && v->s[2].pos >= 0 && v->swipe_x < 0) dir = 1;
		else if ((v->swipe_x > W * 0.22 || vx > 450) && v->s[0].pos >= 0 && v->swipe_x > 0) dir = -1;
		double dist = dir ? fabs(-dir * (W + GAP) - v->swipe_x) : fabs(v->swipe_x), speed = MAX(fabs(vx), 900);
		animate(v, 1, 0, 0, dir ? -dir * (W + GAP) : 0, 0, CLAMP(dist / speed * 1000 * 1.6, 110, 260), dir > 0 ? DONE_NEXT : dir < 0 ? DONE_PREV : DONE_NONE);
	} else if (mode == D_PULL) {
		if (v->pull_y > H * 0.14 || vy > 650) { double sx = v->swipe_x; v->px += sx; v->swipe_x = 0; gp_viewer_close(v, TRUE); }
		else animate(v, v->z, v->px, v->py, 0, 0, 180, DONE_NONE);
	} else if (mode == D_PAN) {
		double px = v->px + vx * 0.12, py = v->py + vy * 0.12; clamp_pan(v, v->z, &px, &py);
		animate(v, v->z, px, py, 0, 0, 260, DONE_NONE);
	} else if (mode == D_UP) { if (oy < -40) g_signal_emit(v, sig[SIG_UP], 0); }
}
static void zoom_begin(GtkGesture *z, GdkEventSequence *seq, GpViewer *v) {
	if (v->state != OPEN || v->s[1].kind == GP_VIDEO) { gtk_gesture_set_state(z, GTK_EVENT_SEQUENCE_DENIED); return; }
	gtk_gesture_set_state(z, GTK_EVENT_SEQUENCE_CLAIMED);
	if (v->tick) { gtk_widget_remove_tick_callback(GTK_WIDGET(v), v->tick); v->tick = 0; v->a_done = DONE_NONE; }
	v->drag = D_ZOOM; v->swipe_x = 0; v->pull_y = 0;
	v->g_z0 = v->z; v->g_px0 = v->px; v->g_py0 = v->py;
	gtk_gesture_get_bounding_box_center(z, &v->g_fx, &v->g_fy);
}
static void zoom_changed(GtkGestureZoom *zg, double scale, GpViewer *v) {
	if (v->drag != D_ZOOM) return;
	double fx, fy; gtk_gesture_get_bounding_box_center(GTK_GESTURE(zg), &fx, &fy);
	double W = gtk_widget_get_width(GTK_WIDGET(v)), H = gtk_widget_get_height(GTK_WIDGET(v));
	double z = CLAMP(v->g_z0 * scale, 0.6, max_zoom(v) * 1.3);
	/* the picture point that was under the fingers stays under them */
	double ux = (v->g_fx - W / 2 - v->g_px0) / v->g_z0, uy = (v->g_fy - H / 2 - v->g_py0) / v->g_z0;
	v->z = z; v->px = fx - W / 2 - ux * z; v->py = fy - H / 2 - uy * z;
	maybe_full(v);
	gtk_widget_queue_draw(GTK_WIDGET(v));
}
static void zoom_end(GtkGesture *zg, GdkEventSequence *seq, GpViewer *v) {
	if (v->drag != D_ZOOM) return;
	v->drag = D_NONE;
	double z = CLAMP(v->z, 1, max_zoom(v)), px = v->px, py = v->py;
	if (z != v->z) { double W = gtk_widget_get_width(GTK_WIDGET(v)), H = gtk_widget_get_height(GTK_WIDGET(v)), fx, fy; fx = v->g_fx; fy = v->g_fy; double ux = (fx - W / 2 - v->px) / v->z, uy = (fy - H / 2 - v->py) / v->z; px = fx - W / 2 - ux * z; py = fy - H / 2 - uy * z; }
	if (z <= 1.001) { z = 1; px = py = 0; }
	clamp_pan(v, z, &px, &py);
	animate(v, z, px, py, 0, 0, 200, DONE_NONE);
}
static gboolean tap_timeout(gpointer d) { GpViewer *v = d; v->tap_id = 0; g_signal_emit(v, sig[SIG_TAP], 0); return G_SOURCE_REMOVE; }
static void click_released(GtkGestureClick *c, int n, double x, double y, GpViewer *v) {
	if (v->state != OPEN || v->drag != D_NONE) return;
	if (n == 1) { if (!v->tap_id) v->tap_id = g_timeout_add(230, tap_timeout, v); return; }
	if (v->tap_id) { g_source_remove(v->tap_id); v->tap_id = 0; }
	if (n != 2 || v->s[1].kind == GP_VIDEO) return;
	double W = gtk_widget_get_width(GTK_WIDGET(v)), H = gtk_widget_get_height(GTK_WIDGET(v));
	if (v->z > 1.05) { animate(v, 1, 0, 0, 0, 0, 240, DONE_NONE); return; }
	graphene_rect_t f; fit_size(v, &v->s[1], &f);
	double z = CLAMP(MAX(2.5, MAX(W / f.size.width, H / f.size.height)), 1, max_zoom(v));
	double ux = (x - W / 2 - v->px) / v->z, uy = (y - H / 2 - v->py) / v->z, px = x - W / 2 - ux * z, py = y - H / 2 - uy * z;
	clamp_pan(v, z, &px, &py);
	double keep = v->z; v->z = z; maybe_full(v); v->z = keep;
	animate(v, z, px, py, 0, 0, 240, DONE_NONE);
}

/* ---------- video ---------- */
static gpointer gst_warm(gpointer d) { if (!gst_is_initialized()) gst_init(NULL, NULL); GstElementFactory *f = gst_element_factory_find("playbin3"); if (f) gst_object_unref(f); return NULL; }
void gp_viewer_prewarm_video(void) { static gsize once; if (g_once_init_enter(&once)) { g_thread_unref(g_thread_new("gp-gst", gst_warm, NULL)); g_once_init_leave(&once, 1); } }
gboolean gp_viewer_is_video(GpViewer *v) { return v->state != CLOSED && v->s[1].pos >= 0 && v->s[1].kind == GP_VIDEO; }
gboolean gp_viewer_video_playing(GpViewer *v) { return v->playing; }
double gp_viewer_video_position(GpViewer *v) { gint64 p = 0; if (v->has_pending_seek) return v->pending_seek; return v->play && gst_element_query_position(v->play, GST_FORMAT_TIME, &p) ? p / (double)GST_SECOND : 0; }
double gp_viewer_video_duration(GpViewer *v) {
	gint64 d = 0; if (v->play && gst_element_query_duration(v->play, GST_FORMAT_TIME, &d) && d > 0) return d / (double)GST_SECOND;
	int li = gp_viewer_get_item(v); return li >= 0 ? gp_lib_item(v->lib, li)->duration_ms / 1000.0 : 0;
}
gboolean gp_viewer_video_get_muted(GpViewer *v) { return v->muted; }
const char *gp_viewer_video_decoder(GpViewer *v) { return v->decoder; }
void gp_viewer_video_set_muted(GpViewer *v, gboolean m) { v->muted = m; if (v->play) g_object_set(v->play, "mute", m, NULL); g_signal_emit(v, sig[SIG_VIDEO], 0); }
static gboolean pos_tick(gpointer d) { g_signal_emit(d, sig[SIG_VIDEO], 0); return G_SOURCE_CONTINUE; }
static void do_seek(GpViewer *v, double sec, gboolean final) {
	if (!v->play) return;
	v->seeking = TRUE;
	if (!gst_element_seek_simple(v->play, GST_FORMAT_TIME, GST_SEEK_FLAG_FLUSH | (final ? GST_SEEK_FLAG_ACCURATE : GST_SEEK_FLAG_KEY_UNIT), (gint64)(sec * GST_SECOND))) v->seeking = FALSE;
}
void gp_viewer_video_seek(GpViewer *v, double sec, gboolean final) {
	if (!v->play || !v->video_ready) return;
	if (v->seeking) { v->pending_seek = sec; v->pending_final = final; v->has_pending_seek = TRUE; return; }
	do_seek(v, sec, final);
}
static void element_added(GstBin *bin, GstBin *sub, GstElement *e, GpViewer *v) {
	GstElementFactory *f = gst_element_get_factory(e);
	if (f && gst_element_factory_list_is_type(f, GST_ELEMENT_FACTORY_TYPE_DECODER | GST_ELEMENT_FACTORY_TYPE_MEDIA_VIDEO)) { g_free(v->decoder); v->decoder = g_strdup(GST_OBJECT_NAME(f)); if (gp_marks) fprintf(stderr, "VIDEO decoder %s\n", v->decoder); }
}
static gboolean bus_msg(GstBus *bus, GstMessage *m, gpointer d) {
	GpViewer *v = d;
	switch (GST_MESSAGE_TYPE(m)) {
	case GST_MESSAGE_EOS: v->playing = FALSE; gst_element_set_state(v->play, GST_STATE_PAUSED); do_seek(v, 0, TRUE); break;
	case GST_MESSAGE_ERROR: { GError *e = NULL; gst_message_parse_error(m, &e, NULL); g_warning("video: %s", e ? e->message : "?"); if (!v->video_ready) { g_free(v->verror); v->verror = g_strdup(e ? e->message : "Неизвестная ошибка"); gtk_widget_queue_draw(GTK_WIDGET(v)); } g_clear_error(&e); v->playing = FALSE; } break;
	case GST_MESSAGE_ASYNC_DONE:
		v->seeking = FALSE;
		if (!v->video_ready) { v->video_ready = TRUE; if (gp_marks) fprintf(stderr, "MARKABS video-ready    %.1f\n", gp_now_ms()); if (v->want_play) { gst_element_set_state(v->play, GST_STATE_PLAYING); v->playing = TRUE; } gtk_widget_queue_draw(GTK_WIDGET(v)); }
		if (v->has_pending_seek) { v->has_pending_seek = FALSE; do_seek(v, v->pending_seek, v->pending_final); }
		break;
	case GST_MESSAGE_TAG: {
		GstTagList *tl = NULL; char *o = NULL; gst_message_parse_tag(m, &tl);
		if (gst_tag_list_get_string(tl, "image-orientation", &o)) { v->vrot = !strcmp(o, "rotate-90") ? 90 : !strcmp(o, "rotate-180") ? 180 : !strcmp(o, "rotate-270") ? 270 : 0; g_free(o); video_size(v); }
		gst_tag_list_unref(tl);
	} break;
	default: return G_SOURCE_CONTINUE;
	}
	g_signal_emit(v, sig[SIG_VIDEO], 0);
	return G_SOURCE_CONTINUE;
}
static void video_size(GpViewer *v) { /* the real frame size replaces the guess from the thumbnail */
	int w = v->vpaint ? gdk_paintable_get_intrinsic_width(v->vpaint) : 0, h = v->vpaint ? gdk_paintable_get_intrinsic_height(v->vpaint) : 0;
	if (w > 0 && h > 0 && v->s[1].kind == GP_VIDEO) { gboolean sw = v->vrot == 90 || v->vrot == 270; v->s[1].iw = sw ? h : w; v->s[1].ih = sw ? w : h; }
	gtk_widget_queue_draw(GTK_WIDGET(v));
}
static void source_setup(GstElement *play, GstElement *src, GpViewer *v) { if (v->vfix) { gp_mp4_attach(v->vfix, src); v->vfix = NULL; } }
static void video_start(GpViewer *v) {
	if (v->play && v->video_id == v->s[1].id) return;
	video_stop(v);
	int li = gp_viewer_get_item(v); if (li < 0) return;
	g_clear_pointer(&v->verror, g_free);
	{ GStatBuf sb; const char *p = gp_lib_path(v->lib, li); /* an empty or vanished file: say so instead of a spinner that never ends */
	  if (g_stat(p, &sb) || !sb.st_size) { v->verror = g_strdup(g_file_test(p, G_FILE_TEST_EXISTS) ? "Файл пуст (0 байт): запись не состоялась" : "Файл не найден"); v->video_id = v->s[1].id; gtk_widget_queue_draw(GTK_WIDGET(v)); g_signal_emit(v, sig[SIG_VIDEO], 0); return; } }
	if (!gst_is_initialized()) gst_init(NULL, NULL);
	GstElement *sink = gst_element_factory_make("gtk4paintablesink", NULL);
	v->play = gst_element_factory_make("playbin3", NULL);
	if (!v->play) v->play = gst_element_factory_make("playbin", NULL);
	if (!sink || !v->play) { g_warning("video: playbin or gtk4paintablesink is missing"); g_clear_object(&v->play); if (sink) gst_object_unref(sink); return; }
	g_object_get(sink, "paintable", &v->vpaint, NULL);
	g_signal_connect_swapped(v->vpaint, "invalidate-contents", G_CALLBACK(gtk_widget_queue_draw), v);
	g_signal_connect_swapped(v->vpaint, "invalidate-size", G_CALLBACK(video_size), v);
	g_autofree char *uri = g_filename_to_uri(gp_lib_path(v->lib, li), NULL, NULL);
	v->vfix = gp_mp4_open(gp_lib_path(v->lib, li)); /* an index with a nonsense length: see mp4fix.h */
	if (v->vfix) g_signal_connect(v->play, "source-setup", G_CALLBACK(source_setup), v);
	g_object_set(v->play, "uri", v->vfix ? "appsrc://" : uri, "video-sink", sink, "mute", v->muted, NULL);
	g_signal_connect(v->play, "deep-element-added", G_CALLBACK(element_added), v);
	GstBus *bus = gst_element_get_bus(v->play); v->bus_watch = gst_bus_add_watch(bus, bus_msg, v); gst_object_unref(bus);
	v->video_id = v->s[1].id; v->video_ready = FALSE; v->vrot = 0; v->seeking = FALSE; v->has_pending_seek = FALSE;
	v->want_play = !g_getenv("GPPP_NO_AUTOPLAY"); v->playing = FALSE;
	gst_element_set_state(v->play, GST_STATE_PAUSED);
	v->pos_timer = g_timeout_add(200, pos_tick, v);
	g_signal_emit(v, sig[SIG_VIDEO], 0);
}
static void video_stop(GpViewer *v) {
	g_clear_pointer(&v->verror, g_free);
	if (!v->play) { v->video_id = 0; return; }
	if (v->pos_timer) { g_source_remove(v->pos_timer); v->pos_timer = 0; }
	if (v->bus_watch) { g_source_remove(v->bus_watch); v->bus_watch = 0; }
	gst_element_set_state(v->play, GST_STATE_NULL);
	if (v->vpaint) g_signal_handlers_disconnect_by_data(v->vpaint, v);
	g_clear_object(&v->vpaint); gst_object_unref(v->play); v->play = NULL;
	g_clear_pointer(&v->vfix, gp_mp4_free);
	v->playing = v->video_ready = v->seeking = FALSE; v->video_id = 0;
	g_signal_emit(v, sig[SIG_VIDEO], 0);
}
void gp_viewer_video_toggle(GpViewer *v) {
	if (!gp_viewer_is_video(v)) return;
	if (!v->play) { video_start(v); v->want_play = TRUE; return; }
	if (!v->video_ready) { v->want_play = !v->want_play; return; }
	v->playing = !v->playing;
	gst_element_set_state(v->play, v->playing ? GST_STATE_PLAYING : GST_STATE_PAUSED);
	g_signal_emit(v, sig[SIG_VIDEO], 0);
}

/* ---------- GObject ---------- */
static void gp_viewer_measure(GtkWidget *w, GtkOrientation o, int for_size, int *min, int *nat, int *mb, int *nb) { *min = *nat = 1; }
static void gp_viewer_class_init(GpViewerClass *k) {
	GtkWidgetClass *w = GTK_WIDGET_CLASS(k);
	w->snapshot = gp_viewer_snapshot; w->measure = gp_viewer_measure; w->realize = gp_viewer_realize; w->unrealize = gp_viewer_unrealize;
	const char *names[N_SIG] = { "changed", "closed", "tap", "video-changed", "swipe-up" };
	for (int i = 0; i < N_SIG; i++) sig[i] = g_signal_new(names[i], GP_TYPE_VIEWER, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}
static void gp_viewer_init(GpViewer *v) {
	for (int i = 0; i < 3; i++) v->s[i].pos = -1;
	v->z = 1; g_mutex_init(&v->want_lock);
	v->pool = g_thread_pool_new(job_run, NULL, 2, FALSE, NULL);
	g_thread_pool_set_sort_function(v->pool, job_order, NULL);
	gtk_widget_set_can_target(GTK_WIDGET(v), FALSE);
	GtkGesture *drag = gtk_gesture_drag_new();
	g_signal_connect(drag, "drag-begin", G_CALLBACK(drag_begin), v);
	g_signal_connect(drag, "drag-update", G_CALLBACK(drag_update), v);
	g_signal_connect(drag, "drag-end", G_CALLBACK(drag_end), v);
	gtk_widget_add_controller(GTK_WIDGET(v), GTK_EVENT_CONTROLLER(drag));
	GtkGesture *zoom = gtk_gesture_zoom_new();
	g_signal_connect(zoom, "begin", G_CALLBACK(zoom_begin), v);
	g_signal_connect(zoom, "scale-changed", G_CALLBACK(zoom_changed), v);
	g_signal_connect(zoom, "end", G_CALLBACK(zoom_end), v);
	g_signal_connect(zoom, "cancel", G_CALLBACK(zoom_end), v);
	gtk_widget_add_controller(GTK_WIDGET(v), GTK_EVENT_CONTROLLER(zoom));
	GtkGesture *click = gtk_gesture_click_new();
	g_signal_connect(click, "released", G_CALLBACK(click_released), v);
	gtk_widget_add_controller(GTK_WIDGET(v), GTK_EVENT_CONTROLLER(click));
}
GtkWidget *gp_viewer_new(GpLib *lib, GpGrid *grid) { GpViewer *v = g_object_new(GP_TYPE_VIEWER, NULL); v->lib = lib; v->grid = grid; return GTK_WIDGET(v); }
