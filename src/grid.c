/* grid.c: see grid.h.
 * Drawing model: the content is cut into "pages" of PAGE_H device pixels. A page is composed on a worker
 * thread (thumbnail JPEGs from the atlas, DCT-scaled, resampled to the exact tile size) into one bitmap
 * the width of the widget and becomes one texture, drawn 1:1 on device pixels. A screen is three or four
 * textured quads whatever the density, so scrolling costs the GPU next to nothing and the main thread
 * never decodes. Until a page arrives its tiles are drawn in their average colour. */
#include "grid.h"
#include "img.h"
#include "util.h"
#include <math.h>
#include <string.h>

#define PAGE_H 512
#define MAX_PAGES 28
#define N_DENSITY 3
static const int tile_target[N_DENSITY] = { 240, 144, 80 }; /* device pixels */

typedef struct { int y, h, first, n, section; } Row;                 /* n == 0: header row */
typedef struct { int first, count, row; gint64 time; char *label; PangoLayout *pl; } Section;
typedef struct { GArray *rows, *sections; int cols, tile, gap, margin, header_h, W, height, density; double scale; } Layout;
typedef struct { GdkTexture *tex; guint content_gen; gboolean pending; guint pending_gen; } Page;
typedef struct { int x, y, w, h; guint64 off; guint32 len, color; } TileSpec;
typedef struct { GpGrid *grid; guint geom_gen, content_gen, serial; int page, W, n, fd; guint32 bg; TileSpec *tiles; GBytes *result; } PageJob;
typedef struct { GPtrArray *tex; GArray *ys; int W; double k0, k1; int tile; } OldView;

struct _GpGrid {
	GtkWidget parent;
	GpLib *lib; GArray *shown; gboolean favs_only; guint shown_gen;
	GtkAdjustment *hadj, *vadj; guint hpolicy, vpolicy;
	Layout L; gboolean have_layout; int density; gboolean dark;
	volatile gint geom_gen;      /* width/density/scale changes: old pages are useless */
	guint content_gen;           /* library changes: old pages may be shown until replaced */
	GHashTable *pages; GThreadPool *pool; guint job_serial; volatile gint want_lo, want_hi;
	int scroll_y, last_scroll_y; int Wd, Hd; double scale, expect_scale; gboolean scale_confirmed;
	gboolean full_emitted; guint full_idle;
	/* selection */
	gboolean selecting; GHashTable *selected, *sel_base; int sel_anchor; gboolean lp_active; double lp_x, lp_y, drag_y; guint autoscroll_id;
	double press_x, press_y;
	/* pinch / density transition */
	double pinch_k; gboolean pinching; double focal_x, focal_y; OldView *old; double tr_start; guint tr_tick; double tr_k_new0;
	/* overlays */
	GdkTexture *ic_check, *ic_heart, *ic_play, *ic_film, *ic_image; int ic_size; GHashTable *dur_layouts;
	/* test */
	guint test_tick; double test_v, test_end, test_last, test_pos; GArray *test_dt; int test_missing, test_frames; gint64 test_last_ft;
	int missing_now;
};
static void gp_grid_scrollable_init(GtkScrollableInterface *iface) {}
G_DEFINE_FINAL_TYPE_WITH_CODE(GpGrid, gp_grid, GTK_TYPE_WIDGET, G_IMPLEMENT_INTERFACE(GTK_TYPE_SCROLLABLE, gp_grid_scrollable_init))
enum { PROP_0, PROP_HADJ, PROP_VADJ, PROP_HPOL, PROP_VPOL };
enum { SIG_ACTIVATE, SIG_SELECTION, SIG_FULL, SIG_DENSITY, SIG_CONTENT, N_SIG };
static guint sig[N_SIG];

static const char *month_gen[] = { "января", "февраля", "марта", "апреля", "мая", "июня", "июля", "августа", "сентября", "октября", "ноября", "декабря" };
static const char *month_nom[] = { "Январь", "Февраль", "Март", "Апрель", "Май", "Июнь", "Июль", "Август", "Сентябрь", "Октябрь", "Ноябрь", "Декабрь" };

/* ---------- shown items ---------- */
static void rebuild_shown(GpGrid *g) {
	g_array_set_size(g->shown, 0);
	guint n = gp_lib_count(g->lib);
	for (guint i = 0; i < n; i++) {
		const GpItem *it = gp_lib_item(g->lib, i);
		if (!g->favs_only || (it->flags & GP_FAV)) g_array_append_val(g->shown, i);
	}
	g->shown_gen = gp_lib_generation(g->lib);
}
guint gp_grid_n_shown(GpGrid *g) { return g->shown->len; }
int gp_grid_shown_item(GpGrid *g, guint pos) { return pos < g->shown->len ? (int)g_array_index(g->shown, guint, pos) : -1; }
int gp_grid_pos_of_item(GpGrid *g, guint li) {
	guint lo = 0, hi = g->shown->len; /* shown is ascending */
	while (lo < hi) { guint m = (lo + hi) / 2, v = g_array_index(g->shown, guint, m); if (v == li) return m; if (v < li) lo = m + 1; else hi = m; }
	return -1;
}
static const GpItem *shown_item(GpGrid *g, guint pos) { return gp_lib_item(g->lib, g_array_index(g->shown, guint, pos)); }

/* ---------- layout ---------- */
static void layout_clear(Layout *L) {
	if (L->sections) { for (guint i = 0; i < L->sections->len; i++) { Section *s = &g_array_index(L->sections, Section, i); g_free(s->label); g_clear_object(&s->pl); } g_array_free(L->sections, TRUE); }
	if (L->rows) g_array_free(L->rows, TRUE);
	memset(L, 0, sizeof *L);
}
static char *section_label(gint64 t, gboolean by_month, const struct tm *now, gboolean with_year_always) {
	time_t tt = t; struct tm tm; localtime_r(&tt, &tm);
	if (by_month) return tm.tm_year == now->tm_year && !with_year_always ? g_strdup(month_nom[tm.tm_mon]) : g_strdup_printf("%s %d", month_nom[tm.tm_mon], tm.tm_year + 1900);
	if (!with_year_always) {
		if (tm.tm_year == now->tm_year && tm.tm_yday == now->tm_yday) return g_strdup("Сегодня");
		time_t y = mktime((struct tm *)now) - 86400; struct tm ytm; localtime_r(&y, &ytm);
		if (tm.tm_year == ytm.tm_year && tm.tm_yday == ytm.tm_yday) return g_strdup("Вчера");
	}
	return tm.tm_year == now->tm_year ? g_strdup_printf("%d %s", tm.tm_mday, month_gen[tm.tm_mon]) : g_strdup_printf("%d %s %d", tm.tm_mday, month_gen[tm.tm_mon], tm.tm_year + 1900);
}
static void layout_build(GpGrid *g, Layout *L, int W, double scale, int density) {
	layout_clear(L);
	L->rows = g_array_new(FALSE, FALSE, sizeof(Row)); L->sections = g_array_new(FALSE, TRUE, sizeof(Section));
	L->W = W; L->scale = scale; L->density = density;
	L->cols = MAX(2, (int)((double)W / tile_target[density] + 0.5));
	L->gap = density == 2 ? 2 : 3;
	L->tile = (W - L->gap * (L->cols - 1)) / L->cols;
	L->margin = (W - (L->tile * L->cols + L->gap * (L->cols - 1))) / 2;
	L->header_h = (int)(44 * scale + 0.5);
	gboolean by_month = density == 2;
	time_t nowt = time(NULL); struct tm now; localtime_r(&nowt, &now);
	int y = 0, key = -1; guint n = g->shown->len;
	Section *sec = NULL;
	for (guint i = 0; i < n; ) {
		const GpItem *it = shown_item(g, i);
		time_t tt = it->time; struct tm tm; localtime_r(&tt, &tm);
		int k = by_month ? tm.tm_year * 12 + tm.tm_mon : tm.tm_year * 400 + tm.tm_yday;
		if (k != key) {
			key = k;
			Section s = { .first = i, .row = L->rows->len, .time = it->time };
			s.label = section_label(it->time, by_month, &now, FALSE);
			g_array_append_val(L->sections, s);
			sec = &g_array_index(L->sections, Section, L->sections->len - 1);
			Row h = { y, L->header_h, i, 0, L->sections->len - 1 };
			g_array_append_val(L->rows, h); y += L->header_h;
		}
		/* one row: up to cols items of the same section */
		int cnt = 0;
		while (i + cnt < n && cnt < L->cols) {
			if (cnt) { time_t t2 = shown_item(g, i + cnt)->time; struct tm tm2; localtime_r(&t2, &tm2); int k2 = by_month ? tm2.tm_year * 12 + tm2.tm_mon : tm2.tm_year * 400 + tm2.tm_yday; if (k2 != key) break; }
			cnt++;
		}
		Row r = { y, L->tile + L->gap, i, cnt, L->sections->len - 1 };
		g_array_append_val(L->rows, r); y += L->tile + L->gap;
		sec->count += cnt; i += cnt;
	}
	L->height = y + (int)(24 * scale);
}
static int row_at(Layout *L, int y) { /* last row with row.y <= y */
	int lo = 0, hi = (int)L->rows->len - 1, r = 0;
	while (lo <= hi) { int m = (lo + hi) / 2; if (g_array_index(L->rows, Row, m).y <= y) { r = m; lo = m + 1; } else hi = m - 1; }
	return r;
}
static int row_of_pos(Layout *L, int pos) {
	int lo = 0, hi = (int)L->rows->len - 1, r = -1;
	while (lo <= hi) { int m = (lo + hi) / 2; Row *x = &g_array_index(L->rows, Row, m); if (x->first <= pos) { r = m; lo = m + 1; } else hi = m - 1; }
	while (r >= 0 && g_array_index(L->rows, Row, r).n == 0) r++; /* header rows share `first` with the row after them */
	return r < (int)L->rows->len ? r : -1;
}
static gboolean pos_rect(Layout *L, int pos, int *x, int *y) {
	int r = row_of_pos(L, pos); if (r < 0) return FALSE;
	Row *row = &g_array_index(L->rows, Row, r); if (pos >= row->first + row->n) return FALSE;
	*x = L->margin + (pos - row->first) * (L->tile + L->gap); *y = row->y;
	return TRUE;
}
static int pos_at(GpGrid *g, int dx, int dy /* device, content coordinates */) {
	Layout *L = &g->L; if (!g->have_layout || !L->rows->len || dy < 0) return -1;
	Row *row = &g_array_index(L->rows, Row, row_at(L, dy));
	if (!row->n || dy >= row->y + L->tile) return -1;
	int c = (dx - L->margin) / (L->tile + L->gap);
	if (dx < L->margin || c >= row->n || (dx - L->margin) % (L->tile + L->gap) >= L->tile) return -1;
	return row->first + c;
}

/* ---------- pages ---------- */
static void page_free(gpointer p) { Page *pg = p; g_clear_object(&pg->tex); g_free(pg); }
static guint32 bg_color(GpGrid *g) { return g->dark ? 0x222226 : 0xfafafb; }
static void compose(PageJob *j) {
	int W = j->W; gsize stride = (gsize)W * 4;
	guint8 *buf = g_malloc(stride * PAGE_H);
	guint8 px[4] = { j->bg >> 16, j->bg >> 8, j->bg, 255 };
	for (int x = 0; x < W; x++) memcpy(buf + x * 4, px, 4);
	for (int y = 1; y < PAGE_H; y++) memcpy(buf + y * stride, buf, stride);
	guint8 *tmp = NULL; int tmp_side = 0;
	for (int i = 0; i < j->n; i++) {
		TileSpec *t = &j->tiles[i];
		int y0 = MAX(t->y, 0), y1 = MIN(t->y + t->h, PAGE_H);
		if (y1 <= y0) continue;
		guint8 *jpg = gp_atlas_read(j->fd, t->off, t->len); int sw, sh; guint8 *src = jpg ? gp_jpeg_decode(jpg, t->len, t->w, t->h, &sw, &sh) : NULL;
		g_free(jpg);
		if (!src) { /* no thumbnail yet: the average colour */
			guint8 c[4] = { t->color >> 16, t->color >> 8, t->color, 255 };
			for (int y = y0; y < y1; y++) for (int x = 0; x < t->w; x++) memcpy(buf + y * stride + (gsize)(t->x + x) * 4, c, 4);
			continue;
		}
		int side = MIN(sw, sh), cx = (sw - side) / 2, cy = (sh - side) / 2;
		if (t->y >= 0 && t->y + t->h <= PAGE_H) gp_resize_rgbx(src, sw * 4, cx, cy, side, side, buf + t->y * stride + (gsize)t->x * 4, stride, t->w, t->h);
		else {
			if (tmp_side < t->w) { g_free(tmp); tmp = g_malloc((gsize)t->w * t->h * 4); tmp_side = t->w; }
			gp_resize_rgbx(src, sw * 4, cx, cy, side, side, tmp, t->w * 4, t->w, t->h);
			for (int y = y0; y < y1; y++) memcpy(buf + y * stride + (gsize)t->x * 4, tmp + (gsize)(y - t->y) * t->w * 4, (gsize)t->w * 4);
		}
		free(src);
	}
	g_free(tmp);
	j->result = g_bytes_new_take(buf, stride * PAGE_H);
}
static gboolean page_done(gpointer data) {
	PageJob *j = data; GpGrid *g = j->grid;
	if (gp_marks && j->serial < 8) fprintf(stderr, "GRID page %d done at %.1f\n", j->page, gp_now_ms() - gp_t0_ms);
	if (j->geom_gen == (guint)g_atomic_int_get(&g->geom_gen)) {
		Page *pg = g_hash_table_lookup(g->pages, GINT_TO_POINTER(j->page));
		if (pg) {
			if (pg->pending_gen == j->content_gen) pg->pending = FALSE;
			if (j->result && (!pg->tex || j->content_gen >= pg->content_gen)) {
				g_clear_object(&pg->tex);
				pg->tex = gdk_memory_texture_new(j->W, PAGE_H, GDK_MEMORY_R8G8B8A8_PREMULTIPLIED, j->result, (gsize)j->W * 4);
				pg->content_gen = j->content_gen;
				gtk_widget_queue_draw(GTK_WIDGET(g));
			}
		}
	}
	if (j->result) g_bytes_unref(j->result);
	g_free(j->tiles); g_free(j); g_object_unref(g);
	return G_SOURCE_REMOVE;
}
static void page_job(gpointer data, gpointer user) {
	PageJob *j = data; GpGrid *g = j->grid;
	if (j->geom_gen == (guint)g_atomic_int_get(&g->geom_gen) && j->page >= g_atomic_int_get(&g->want_lo) && j->page <= g_atomic_int_get(&g->want_hi)) compose(j);
	g_main_context_invoke_full(NULL, G_PRIORITY_HIGH, page_done, j, NULL);
}
static int job_order(gconstpointer a, gconstpointer b, gpointer u) { return (int)((const PageJob *)b)->serial - (int)((const PageJob *)a)->serial; } /* newest request first */
static void request_page(GpGrid *g, int p) {
	Layout *L = &g->L;
	if (p < 0 || p * PAGE_H >= L->height) return;
	Page *pg = g_hash_table_lookup(g->pages, GINT_TO_POINTER(p));
	if (!pg) { pg = g_new0(Page, 1); g_hash_table_insert(g->pages, GINT_TO_POINTER(p), pg); }
	if ((pg->tex && pg->content_gen == g->content_gen) || (pg->pending && pg->pending_gen == g->content_gen)) return;
	PageJob *j = g_new0(PageJob, 1);
	j->grid = g_object_ref(g); j->geom_gen = g->geom_gen; j->content_gen = g->content_gen; j->serial = ++g->job_serial;
	j->page = p; j->W = L->W; j->fd = gp_lib_atlas_fd(g->lib); j->bg = bg_color(g);
	int top = p * PAGE_H, bottom = top + PAGE_H;
	GArray *tiles = g_array_new(FALSE, FALSE, sizeof(TileSpec));
	if (L->rows->len) for (int r = row_at(L, top); r < (int)L->rows->len; r++) {
		Row *row = &g_array_index(L->rows, Row, r);
		if (row->y >= bottom) break;
		for (int c = 0; c < row->n; c++) {
			const GpItem *it = shown_item(g, row->first + c);
			TileSpec t = { L->margin + c * (L->tile + L->gap), row->y - top, L->tile, L->tile, it->thumb_off, it->thumb_len, it->color };
			g_array_append_val(tiles, t);
		}
	}
	j->n = tiles->len; j->tiles = (TileSpec *)g_array_free(tiles, FALSE);
	pg->pending = TRUE; pg->pending_gen = g->content_gen;
	g_thread_pool_push(g->pool, j, NULL);
}
static void evict_pages(GpGrid *g, int center) {
	if (g_hash_table_size(g->pages) <= MAX_PAGES) return;
	GHashTableIter it; gpointer k, v;
	g_hash_table_iter_init(&it, g->pages);
	while (g_hash_table_iter_next(&it, &k, &v)) { int d = abs(GPOINTER_TO_INT(k) - center); if (d > MAX_PAGES / 2 - 2 && !((Page *)v)->pending) g_hash_table_iter_remove(&it); }
}
static void ensure_pages(GpGrid *g) {
	if (!g->have_layout) return;
	double k = g->pinching && g->pinch_k < 1 ? MAX(g->pinch_k, 0.45) : 1;
	int extra = (int)(g->Hd * (1 / k - 1));
	int p0 = (g->scroll_y - extra) / PAGE_H, p1 = (g->scroll_y + g->Hd + extra - 1) / PAGE_H;
	if (g->scroll_y - extra < 0) p0 = 0;
	int dir = g->scroll_y >= g->last_scroll_y ? 1 : -1;
	int lo = p0 - (dir < 0 ? 3 : 1), hi = p1 + (dir > 0 ? 3 : 1);
	g_atomic_int_set(&g->want_lo, lo - 1); g_atomic_int_set(&g->want_hi, hi + 1);
	/* look-ahead first, visible last: the pool serves the newest request first */
	for (int p = dir > 0 ? hi : lo; dir > 0 ? p > p1 : p < p0; p -= dir) request_page(g, p);
	for (int p = dir > 0 ? lo : hi; dir > 0 ? p < p0 : p > p1; p += dir) request_page(g, p);
	for (int p = dir > 0 ? p1 : p0; p >= p0 && p <= p1; p -= dir) request_page(g, p);
	evict_pages(g, (p0 + p1) / 2);
}

/* ---------- geometry ---------- */
static void set_scroll_device(GpGrid *g, int y) {
	int maxy = MAX(0, g->L.height - g->Hd);
	y = CLAMP(y, 0, maxy);
	g->scroll_y = y;
	if (g->vadj) gtk_adjustment_set_value(g->vadj, y / g->scale);
}
static void update_adjustment(GpGrid *g) {
	if (!g->vadj || !g->have_layout) return;
	double h = gtk_widget_get_height(GTK_WIDGET(g)), upper = MAX(g->L.height / g->scale, h);
	g_signal_handlers_block_matched(g->vadj, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, g);
	gtk_adjustment_configure(g->vadj, MIN(g->scroll_y / g->scale, upper - h), 0, upper, h * 0.1, h * 0.9, h);
	g_signal_handlers_unblock_matched(g->vadj, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, g);
}
static void relayout(GpGrid *g, gboolean geometry_changed, int anchor_pos, int anchor_screen_y) {
	if (g->Wd <= 0) return;
	if (g->shown_gen != gp_lib_generation(g->lib)) rebuild_shown(g);
	/* keep what is on screen where it is: anchor on the id of the first visible item */
	guint32 anchor_id = 0; int anchor_dy = 0;
	if (anchor_pos < 0 && g->have_layout && g->scroll_y > 0 && g->L.rows->len) {
		for (int r = row_at(&g->L, g->scroll_y); r < (int)g->L.rows->len; r++) {
			Row *row = &g_array_index(g->L.rows, Row, r);
			if (row->n && row->first < (int)g->shown->len) { anchor_id = shown_item(g, row->first)->id; anchor_dy = row->y - g->scroll_y; break; }
		}
	}
	guint n_before = g->shown->len;
	rebuild_shown(g);
	layout_build(g, &g->L, g->Wd, g->scale, g->density);
	g->have_layout = TRUE;
	if (geometry_changed) { g_atomic_int_inc(&g->geom_gen); g_hash_table_remove_all(g->pages); }
	g->content_gen++; g->full_emitted = FALSE;
	g_hash_table_remove_all(g->dur_layouts);
	int x, y;
	if (anchor_pos >= 0 && pos_rect(&g->L, anchor_pos, &x, &y)) g->scroll_y = y + g->L.tile / 2 - anchor_screen_y;
	else if (anchor_id) { int li = gp_lib_find_id(g->lib, anchor_id), pos = li >= 0 ? gp_grid_pos_of_item(g, li) : -1; if (pos >= 0 && pos_rect(&g->L, pos, &x, &y)) g->scroll_y = y - anchor_dy; }
	(void)n_before;
	g->scroll_y = CLAMP(g->scroll_y, 0, MAX(0, g->L.height - g->Hd));
	g->last_scroll_y = g->scroll_y;
	update_adjustment(g);
	ensure_pages(g);
	gtk_widget_queue_draw(GTK_WIDGET(g));
}
void gp_grid_prewarm(GpGrid *g, int lw, int lh, double scale) {
	if (g->have_layout || lw <= 0 || scale <= 0) return;
	if (gp_marks) fprintf(stderr, "GRID prewarm %dx%d scale %.3f at %.1f\n", lw, lh, scale, gp_now_ms() - gp_t0_ms);
	g->expect_scale = scale;
	g->scale = scale; g->Wd = (int)(lw * scale + 0.5); g->Hd = (int)ceil(lh * scale);
	relayout(g, TRUE, -1, 0);
}
static void value_changed(GtkAdjustment *a, GpGrid *g) {
	g->last_scroll_y = g->scroll_y;
	g->scroll_y = (int)(gtk_adjustment_get_value(a) * g->scale + 0.5);
	ensure_pages(g);
	gtk_widget_queue_draw(GTK_WIDGET(g));
}
static void lib_changed(gpointer d) { GpGrid *g = d; if (gp_lib_change_is_quiet(g->lib)) { g_signal_emit(g, sig[SIG_CONTENT], 0); return; } if (g->Wd > 0) relayout(g, FALSE, -1, 0); else rebuild_shown(g); g_signal_emit(g, sig[SIG_CONTENT], 0); }
gboolean gp_grid_pages_ready(GpGrid *g) {
	if (!g->have_layout) return FALSE;
	for (int p = g->scroll_y / PAGE_H; p <= (g->scroll_y + g->Hd - 1) / PAGE_H && p * PAGE_H < g->L.height; p++) {
		Page *pg = g_hash_table_lookup(g->pages, GINT_TO_POINTER(p));
		if (!pg || !pg->tex || pg->content_gen != g->content_gen) return FALSE;
	}
	return TRUE;
}
static void gp_grid_size_allocate(GtkWidget *w, int width, int height, int baseline) {
	GpGrid *g = GP_GRID(w);
	GdkSurface *s = gtk_native_get_surface(gtk_widget_get_native(w));
	double scale = s ? gdk_surface_get_scale(s) : 1;
	/* GDK draws its first frame before the compositor has sent the fractional scale (it guesses an integer).
	 * Until the real value arrives, keep the scale remembered from the last run: the pages composed for it
	 * while GTK was starting stay valid and the first frame is the real grid. */
	if (g->expect_scale > 0 && !g->scale_confirmed) { if (scale == g->expect_scale) g->scale_confirmed = TRUE; else scale = g->expect_scale; }
	int Wd = (int)(width * scale + 0.5), Hd = (int)ceil(height * scale);
	gboolean geom = !g->have_layout || Wd != g->Wd || scale != g->scale;
	if (gp_marks && geom) fprintf(stderr, "GRID allocate %dx%d scale %.3f -> %dx%d device (had %d, scale %.3f)\n", width, height, scale, Wd, Hd, g->Wd, g->scale);
	g->Hd = Hd;
	if (geom) { g->Wd = Wd; g->scale = scale; relayout(g, TRUE, -1, 0); }
	else { update_adjustment(g); ensure_pages(g); }
}
static void surface_scale_changed(GdkSurface *s, GParamSpec *p, GtkWidget *w) { GP_GRID(w)->scale_confirmed = TRUE; gtk_widget_queue_allocate(w); }
static gboolean scale_timeout(gpointer w) { GpGrid *g = GP_GRID(w); if (!g->scale_confirmed) { g->scale_confirmed = TRUE; gtk_widget_queue_allocate(w); } return G_SOURCE_REMOVE; }
static void gp_grid_map(GtkWidget *w) { GTK_WIDGET_CLASS(gp_grid_parent_class)->map(w); if (!GP_GRID(w)->scale_confirmed) g_timeout_add_full(G_PRIORITY_DEFAULT, 700, scale_timeout, g_object_ref(w), g_object_unref); }
static void gp_grid_realize(GtkWidget *w) {
	GTK_WIDGET_CLASS(gp_grid_parent_class)->realize(w);
	g_signal_connect_object(gtk_native_get_surface(gtk_widget_get_native(w)), "notify::scale", G_CALLBACK(surface_scale_changed), w, 0);
}
static void gp_grid_measure(GtkWidget *w, GtkOrientation o, int for_size, int *min, int *nat, int *mb, int *nb) { *min = 1; *nat = 1; }

/* ---------- overlay icons (drawn once with cairo, then plain textures) ---------- */
static GdkTexture *icon_texture(int size, int kind) {
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size); cairo_t *c = cairo_create(s);
	double u = size / 24.0; cairo_scale(c, u, u);
	if (kind == 0) { /* selected: accent disc with a check */
		cairo_arc(c, 12, 12, 11, 0, 2 * G_PI); cairo_set_source_rgb(c, 1, 1, 1); cairo_fill(c);
		cairo_arc(c, 12, 12, 9.5, 0, 2 * G_PI); cairo_set_source_rgb(c, 0.208, 0.518, 0.894); cairo_fill(c);
		cairo_move_to(c, 7.2, 12.4); cairo_line_to(c, 10.6, 15.6); cairo_line_to(c, 16.8, 8.8);
		cairo_set_source_rgb(c, 1, 1, 1); cairo_set_line_width(c, 2.2); cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND); cairo_set_line_join(c, CAIRO_LINE_JOIN_ROUND); cairo_stroke(c);
	} else if (kind == 1) { /* favourite: heart */
		for (int pass = 0; pass < 2; pass++) {
			cairo_move_to(c, 12, 20.5); cairo_curve_to(c, 2, 13.5, 3.5, 5.5, 8.2, 5.5); cairo_curve_to(c, 10.2, 5.5, 11.4, 6.8, 12, 8);
			cairo_curve_to(c, 12.6, 6.8, 13.8, 5.5, 15.8, 5.5); cairo_curve_to(c, 20.5, 5.5, 22, 13.5, 12, 20.5); cairo_close_path(c);
			if (!pass) { cairo_set_source_rgba(c, 0, 0, 0, 0.35); cairo_set_line_width(c, 2.5); cairo_stroke(c); } else { cairo_set_source_rgb(c, 1, 1, 1); cairo_fill(c); }
		}
	} else if (kind == 3 || kind == 4) { /* no thumbnail: a strip of film, or a picture frame */
		cairo_set_source_rgba(c, 1, 1, 1, 0.55); cairo_set_line_width(c, 1.6); cairo_set_line_join(c, CAIRO_LINE_JOIN_ROUND);
		cairo_rectangle(c, 3.5, 5, 17, 14); cairo_stroke(c);
		if (kind == 3) {
			cairo_move_to(c, 7.5, 5); cairo_line_to(c, 7.5, 19); cairo_move_to(c, 16.5, 5); cairo_line_to(c, 16.5, 19); cairo_stroke(c);
			for (int i = 0; i < 3; i++) { cairo_move_to(c, 3.5, 8.5 + i * 3.5); cairo_line_to(c, 7.5, 8.5 + i * 3.5); cairo_move_to(c, 16.5, 8.5 + i * 3.5); cairo_line_to(c, 20.5, 8.5 + i * 3.5); }
			cairo_stroke(c);
		} else { cairo_move_to(c, 5.5, 16.5); cairo_line_to(c, 10, 11.5); cairo_line_to(c, 13, 14.5); cairo_line_to(c, 15.5, 12.5); cairo_line_to(c, 18.5, 16.5); cairo_stroke(c); cairo_arc(c, 15.5, 9, 1.2, 0, 2 * G_PI); cairo_fill(c); }
	} else { /* video: play triangle */
		cairo_move_to(c, 8, 5.5); cairo_line_to(c, 19, 12); cairo_line_to(c, 8, 18.5); cairo_close_path(c);
		cairo_set_source_rgba(c, 0, 0, 0, 0.35); cairo_set_line_width(c, 2.5); cairo_set_line_join(c, CAIRO_LINE_JOIN_ROUND); cairo_stroke_preserve(c);
		cairo_set_source_rgb(c, 1, 1, 1); cairo_fill(c);
	}
	cairo_destroy(c);
	GBytes *b = g_bytes_new(cairo_image_surface_get_data(s), (gsize)cairo_image_surface_get_stride(s) * size);
	GdkTexture *t = gdk_memory_texture_new(size, size, GDK_MEMORY_DEFAULT, b, cairo_image_surface_get_stride(s));
	g_bytes_unref(b); cairo_surface_destroy(s);
	return t;
}
static void ensure_icons(GpGrid *g) {
	int size = (int)(22 * g->scale + 0.5);
	if (g->ic_size == size) return;
	g_clear_object(&g->ic_check); g_clear_object(&g->ic_heart); g_clear_object(&g->ic_play); g_clear_object(&g->ic_film); g_clear_object(&g->ic_image);
	g->ic_check = icon_texture(size, 0); g->ic_heart = icon_texture(size, 1); g->ic_play = icon_texture(size, 2); g->ic_film = icon_texture(size * 2, 3); g->ic_image = icon_texture(size * 2, 4); g->ic_size = size;
}

/* ---------- drawing ---------- */
static gboolean emit_full(gpointer d) { GpGrid *g = d; g->full_idle = 0; g_signal_emit(g, sig[SIG_FULL], 0); return G_SOURCE_REMOVE; }
/* draws content rows [top, bottom) at their place relative to the current scroll position */
static void draw_pages(GpGrid *g, GtkSnapshot *snap, int top_y, int bottom_y, gboolean count) {
	Layout *L = &g->L; int scroll_y = g->scroll_y;
	int p0 = MAX(0, top_y) / PAGE_H, p1 = (MAX(1, bottom_y) - 1) / PAGE_H, missing = 0, stale = 0;
	for (int p = p0; p <= p1 && p * PAGE_H < L->height; p++) {
		Page *pg = g_hash_table_lookup(g->pages, GINT_TO_POINTER(p));
		if (pg && pg->tex) {
			if (pg->content_gen != g->content_gen) stale++;
			gtk_snapshot_append_texture(snap, pg->tex, &GRAPHENE_RECT_INIT(0, p * PAGE_H - scroll_y, L->W, PAGE_H));
			continue;
		}
		missing++;
		int top = MAX(p * PAGE_H, top_y), bottom = MIN((p + 1) * PAGE_H, bottom_y);
		if (L->rows->len) for (int r = row_at(L, top); r < (int)L->rows->len; r++) {
			Row *row = &g_array_index(L->rows, Row, r);
			if (row->y >= bottom) break;
			for (int c = 0; c < row->n; c++) {
				guint32 col = shown_item(g, row->first + c)->color;
				GdkRGBA rgba = { (col >> 16 & 255) / 255.f, (col >> 8 & 255) / 255.f, (col & 255) / 255.f, 1 };
				gtk_snapshot_append_color(snap, &rgba, &GRAPHENE_RECT_INIT(L->margin + c * (L->tile + L->gap), row->y - scroll_y, L->tile, L->tile));
			}
		}
	}
	if (count) {
		static int dbg; if (gp_marks && dbg < 8) { dbg++; fprintf(stderr, "GRID draw at %.1f: pages %d..%d missing %d stale %d scroll %d Hd %d\n", gp_now_ms() - gp_t0_ms, p0, p1, missing, stale, scroll_y, g->Hd); }
		g->missing_now = missing;
		if (!missing && !stale && !g->full_emitted && !g->full_idle && gp_lib_count(g->lib)) { g->full_emitted = TRUE; g->full_idle = g_idle_add_full(G_PRIORITY_HIGH, emit_full, g, NULL); }
	}
}
static void draw_overlays(GpGrid *g, GtkSnapshot *snap, int W, int H) {
	Layout *L = &g->L; double s = g->scale;
	if (!L->rows->len) return;
	GdkRGBA fg; gtk_widget_get_color(GTK_WIDGET(g), &fg);
	ensure_icons(g);
	float isz = g->ic_size / s, pad = L->density == 2 ? 2 : 5;
	for (int r = row_at(L, g->scroll_y); r < (int)L->rows->len; r++) {
		Row *row = &g_array_index(L->rows, Row, r);
		if (row->y >= g->scroll_y + g->Hd) break;
		float ry = (row->y - g->scroll_y) / s;
		if (!row->n) { /* date header */
			Section *sec = &g_array_index(L->sections, Section, row->section);
			if (!sec->pl) {
				sec->pl = gtk_widget_create_pango_layout(GTK_WIDGET(g), sec->label);
				PangoAttrList *al = pango_attr_list_new(); pango_attr_list_insert(al, pango_attr_weight_new(PANGO_WEIGHT_BOLD)); pango_attr_list_insert(al, pango_attr_scale_new(L->density == 2 ? 1.25 : 1.1));
				pango_layout_set_attributes(sec->pl, al); pango_attr_list_unref(al);
			}
			int tw, th; pango_layout_get_pixel_size(sec->pl, &tw, &th);
			gtk_snapshot_save(snap); gtk_snapshot_translate(snap, &GRAPHENE_POINT_INIT(12, ry + (L->header_h / s - th) / 2 + 2));
			gtk_snapshot_append_layout(snap, sec->pl, &fg); gtk_snapshot_restore(snap);
			continue;
		}
		for (int c = 0; c < row->n; c++) {
			const GpItem *it = shown_item(g, row->first + c);
			gboolean sel = g->selecting && g_hash_table_contains(g->selected, GUINT_TO_POINTER(it->id));
			if (!sel && it->kind != GP_VIDEO && !(it->flags & (GP_FAV | GP_THUMB_FAILED))) continue;
			float tx = (L->margin + c * (L->tile + L->gap)) / s, tsz = L->tile / s;
			if ((it->flags & GP_THUMB_FAILED) && !it->thumb_len) { /* no picture could be made of it: say what it is, it still opens */
				float big = MIN(isz * 2, tsz * 0.6f);
				gtk_snapshot_append_texture(snap, it->kind == GP_VIDEO ? g->ic_film : g->ic_image, &GRAPHENE_RECT_INIT(tx + (tsz - big) / 2, ry + (tsz - big) / 2, big, big));
			}
			if (it->kind == GP_VIDEO) {
				gtk_snapshot_append_texture(snap, g->ic_play, &GRAPHENE_RECT_INIT(tx + pad - 2, ry + tsz - isz - pad + 2, isz, isz));
				if (L->density < 2 && it->duration_ms) {
					PangoLayout *pl = g_hash_table_lookup(g->dur_layouts, GUINT_TO_POINTER(it->id));
					if (!pl) {
						guint sec = (it->duration_ms + 500) / 1000; char txt[32];
						if (sec >= 3600) g_snprintf(txt, sizeof txt, "%u:%02u:%02u", sec / 3600, sec / 60 % 60, sec % 60); else g_snprintf(txt, sizeof txt, "%u:%02u", sec / 60, sec % 60);
						pl = gtk_widget_create_pango_layout(GTK_WIDGET(g), txt);
						PangoAttrList *al = pango_attr_list_new(); pango_attr_list_insert(al, pango_attr_weight_new(PANGO_WEIGHT_SEMIBOLD)); pango_attr_list_insert(al, pango_attr_scale_new(0.82));
						pango_layout_set_attributes(pl, al); pango_attr_list_unref(al);
						g_hash_table_insert(g->dur_layouts, GUINT_TO_POINTER(it->id), pl);
					}
					int tw, th; pango_layout_get_pixel_size(pl, &tw, &th);
					for (int pass = 0; pass < 2; pass++) {
						gtk_snapshot_save(snap); gtk_snapshot_translate(snap, &GRAPHENE_POINT_INIT(tx + pad + isz - 1 + (pass ? 0 : 0.7f), ry + tsz - pad - (isz + th) / 2 + 2 + (pass ? 0 : 0.7f)));
						gtk_snapshot_append_layout(snap, pl, pass ? &(GdkRGBA){ 1, 1, 1, 1 } : &(GdkRGBA){ 0, 0, 0, 0.55 }); gtk_snapshot_restore(snap);
					}
				}
			}
			if (it->flags & GP_FAV) gtk_snapshot_append_texture(snap, g->ic_heart, &GRAPHENE_RECT_INIT(tx + tsz - isz - pad + 2, ry + pad - 2, isz, isz));
			if (sel) {
				gtk_snapshot_append_color(snap, &(GdkRGBA){ 1, 1, 1, 0.35 }, &GRAPHENE_RECT_INIT(tx, ry, tsz, tsz));
				gtk_snapshot_append_texture(snap, g->ic_check, &GRAPHENE_RECT_INIT(tx + tsz - isz - pad + 2, ry + tsz - isz - pad + 2, isz, isz));
			}
		}
	}
}
static void gp_grid_snapshot(GtkWidget *w, GtkSnapshot *snap) {
	GpGrid *g = GP_GRID(w);
	int width = gtk_widget_get_width(w), height = gtk_widget_get_height(w);
	if (!g->have_layout || width <= 0) return;
	double s = g->scale;
	gtk_snapshot_push_clip(snap, &GRAPHENE_RECT_INIT(0, 0, width, height));
	/* device-pixel space, snapped to the pixel grid of the surface so textures map 1:1 */
	graphene_point_t org = GRAPHENE_POINT_INIT(0, 0), in_native;
	GtkWidget *native = GTK_WIDGET(gtk_widget_get_native(w));
	double fx = 0, fy = 0;
	if (native && gtk_widget_compute_point(w, native, &org, &in_native)) { fx = round(in_native.x * s) - in_native.x * s; fy = round(in_native.y * s) - in_native.y * s; }
	gtk_snapshot_save(snap);
	gtk_snapshot_scale(snap, 1 / s, 1 / s);
	gtk_snapshot_translate(snap, &GRAPHENE_POINT_INIT(fx, fy));
	double k = g->pinching ? g->pinch_k : 1;
	if (g->old) { /* density transition: the old pages shrink or grow into the new ones around the focal point */
		double t = CLAMP((gp_now_ms() - g->tr_start) / 230.0, 0, 1), e = 1 - (1 - t) * (1 - t) * (1 - t);
		double ko = g->old->k0 + (g->old->k1 - g->old->k0) * e, kn = g->tr_k_new0 + (1 - g->tr_k_new0) * e;
		gtk_snapshot_save(snap);
		gtk_snapshot_translate(snap, &GRAPHENE_POINT_INIT(g->focal_x, g->focal_y)); gtk_snapshot_scale(snap, kn, kn); gtk_snapshot_translate(snap, &GRAPHENE_POINT_INIT(-g->focal_x, -g->focal_y));
		draw_pages(g, snap, g->scroll_y + (int)(g->focal_y - g->focal_y / kn) - 1, g->scroll_y + (int)(g->focal_y + (g->Hd - g->focal_y) / kn) + 2, FALSE);
		gtk_snapshot_restore(snap);
		gtk_snapshot_push_opacity(snap, 1 - e);
		gtk_snapshot_save(snap);
		gtk_snapshot_translate(snap, &GRAPHENE_POINT_INIT(g->focal_x, g->focal_y)); gtk_snapshot_scale(snap, ko, ko); gtk_snapshot_translate(snap, &GRAPHENE_POINT_INIT(-g->focal_x, -g->focal_y));
		for (guint i = 0; i < g->old->tex->len; i++) gtk_snapshot_append_texture(snap, g->old->tex->pdata[i], &GRAPHENE_RECT_INIT(0, g_array_index(g->old->ys, int, i), g->old->W, PAGE_H));
		gtk_snapshot_restore(snap);
		gtk_snapshot_pop(snap);
		gtk_snapshot_restore(snap);
	} else if (k != 1) {
		gtk_snapshot_translate(snap, &GRAPHENE_POINT_INIT(g->focal_x, g->focal_y)); gtk_snapshot_scale(snap, k, k); gtk_snapshot_translate(snap, &GRAPHENE_POINT_INIT(-g->focal_x, -g->focal_y));
		draw_pages(g, snap, g->scroll_y + (int)(g->focal_y - g->focal_y / k) - 1, g->scroll_y + (int)(g->focal_y + (g->Hd - g->focal_y) / k) + 2, FALSE);
		gtk_snapshot_restore(snap);
	} else {
		draw_pages(g, snap, g->scroll_y, g->scroll_y + g->Hd, TRUE);
		gtk_snapshot_restore(snap);
		draw_overlays(g, snap, width, height);
	}
	gtk_snapshot_pop(snap);
	if (g->test_tick) { g->test_frames++; if (g->missing_now) g->test_missing++; }
}

/* ---------- density ---------- */
static gboolean transition_tick(GtkWidget *w, GdkFrameClock *c, gpointer d) {
	GpGrid *g = GP_GRID(w);
	gtk_widget_queue_draw(w);
	if (gp_now_ms() - g->tr_start < 230) return G_SOURCE_CONTINUE;
	if (g->old) { g_ptr_array_unref(g->old->tex); g_array_free(g->old->ys, TRUE); g_free(g->old); g->old = NULL; }
	g->tr_tick = 0;
	return G_SOURCE_REMOVE;
}
static void change_density(GpGrid *g, int density, double from_k, double fx, double fy, gboolean animate) {
	density = CLAMP(density, 0, N_DENSITY - 1);
	if (density == g->density && from_k == 1) return;
	if (!g->have_layout) { g->density = density; return; }
	int anchor = pos_at(g, (int)fx, g->scroll_y + (int)fy);
	if (anchor < 0 && g->L.rows->len) { Row *row = &g_array_index(g->L.rows, Row, row_at(&g->L, g->scroll_y + (int)fy)); anchor = MIN(row->first, (int)g->shown->len - 1); }
	if (g->old) { g_ptr_array_unref(g->old->tex); g_array_free(g->old->ys, TRUE); g_free(g->old); g->old = NULL; }
	int old_tile = g->L.tile;
	if (animate) {
		OldView *o = g_new0(OldView, 1);
		o->tex = g_ptr_array_new_with_free_func(g_object_unref); o->ys = g_array_new(FALSE, FALSE, sizeof(int)); o->W = g->L.W;
		int ext = (int)(g->Hd * 0.8);
		for (int p = MAX(0, g->scroll_y - ext) / PAGE_H; p <= (g->scroll_y + g->Hd + ext) / PAGE_H; p++) {
			Page *pg = g_hash_table_lookup(g->pages, GINT_TO_POINTER(p));
			if (pg && pg->tex) { g_ptr_array_add(o->tex, g_object_ref(pg->tex)); int y = p * PAGE_H - g->scroll_y; g_array_append_val(o->ys, y); }
		}
		g->old = o;
	}
	g->density = density;
	g->pinching = FALSE; g->pinch_k = 1;
	g->focal_x = fx; g->focal_y = fy;
	relayout(g, TRUE, anchor, (int)fy);
	if (g->old) {
		double r = (double)g->L.tile / old_tile;
		g->old->k0 = from_k; g->old->k1 = r; g->tr_k_new0 = from_k / r;
		g->tr_start = gp_now_ms();
		if (!g->tr_tick) g->tr_tick = gtk_widget_add_tick_callback(GTK_WIDGET(g), transition_tick, NULL, NULL);
	}
	g_signal_emit(g, sig[SIG_DENSITY], 0);
}
void gp_grid_set_density(GpGrid *g, int density, gboolean animate) { change_density(g, density, 1, g->Wd / 2.0, g->Hd / 2.0, animate && gtk_widget_get_mapped(GTK_WIDGET(g))); }
int gp_grid_get_density(GpGrid *g) { return g->density; }
void gp_grid_set_dark(GpGrid *g, gboolean dark) { if (g->dark == dark) return; g->dark = dark; if (g->have_layout) relayout(g, TRUE, -1, 0); }
void gp_grid_set_favs_only(GpGrid *g, gboolean only) { if (g->favs_only == only) return; g->favs_only = only; g->scroll_y = 0; if (g->have_layout) relayout(g, TRUE, -1, 0); }
gboolean gp_grid_get_favs_only(GpGrid *g) { return g->favs_only; }
static void zoom_begin(GtkGesture *z, GdkEventSequence *seq, GpGrid *g) {
	gtk_gesture_set_state(z, GTK_EVENT_SEQUENCE_CLAIMED);
	double x, y; gtk_gesture_get_bounding_box_center(z, &x, &y);
	g->pinching = TRUE; g->pinch_k = 1; g->focal_x = x * g->scale; g->focal_y = y * g->scale;
}
static void zoom_scale(GtkGestureZoom *z, double scale, GpGrid *g) {
	if (!g->pinching) return;
	double lo = g->density == N_DENSITY - 1 ? 0.85 : 0.45, hi = g->density == 0 ? 1.15 : 2.2;
	g->pinch_k = CLAMP(scale, lo, hi);
	ensure_pages(g);
	gtk_widget_queue_draw(GTK_WIDGET(g));
}
static void zoom_end(GtkGesture *z, GdkEventSequence *seq, GpGrid *g) {
	if (!g->pinching) return;
	double k = g->pinch_k; int d = g->density;
	if (k > 1.25 && d > 0) d--; else if (k < 0.8 && d < N_DENSITY - 1) d++;
	if (d == g->density && k == 1) { g->pinching = FALSE; return; }
	change_density(g, d, k, g->focal_x, g->focal_y, TRUE);
}

/* ---------- selection and taps ---------- */
static void selection_changed(GpGrid *g) { g_signal_emit(g, sig[SIG_SELECTION], 0); gtk_widget_queue_draw(GTK_WIDGET(g)); }
void gp_grid_set_selecting(GpGrid *g, gboolean on) { if (g->selecting == on) return; g->selecting = on; if (!on) g_hash_table_remove_all(g->selected); selection_changed(g); }
gboolean gp_grid_get_selecting(GpGrid *g) { return g->selecting; }
guint gp_grid_n_selected(GpGrid *g) { return g_hash_table_size(g->selected); }
GArray *gp_grid_get_selection(GpGrid *g) {
	GArray *a = g_array_new(FALSE, FALSE, sizeof(guint32)); GHashTableIter it; gpointer k;
	g_hash_table_iter_init(&it, g->selected);
	while (g_hash_table_iter_next(&it, &k, NULL)) { guint32 id = GPOINTER_TO_UINT(k); g_array_append_val(a, id); }
	return a;
}
void gp_grid_select_all(GpGrid *g) {
	g->selecting = TRUE;
	for (guint i = 0; i < g->shown->len; i++) g_hash_table_add(g->selected, GUINT_TO_POINTER(shown_item(g, i)->id));
	selection_changed(g);
}
static void click_pressed(GtkGestureClick *c, int n, double x, double y, GpGrid *g) { g->press_x = x; g->press_y = y; }
static void click_released(GtkGestureClick *c, int n, double x, double y, GpGrid *g) {
	if (gp_marks) fprintf(stderr, "click-released %.1f %.1f\n", x, y);
	if (fabs(x - g->press_x) > 12 || fabs(y - g->press_y) > 12) return; /* a swipe, not a tap */
	if (g->lp_active || g->pinching || g->old) return;
	int pos = pos_at(g, (int)(x * g->scale), g->scroll_y + (int)(y * g->scale));
	if (pos < 0) return;
	if (g->selecting) {
		gpointer id = GUINT_TO_POINTER(shown_item(g, pos)->id);
		if (!g_hash_table_remove(g->selected, id)) g_hash_table_add(g->selected, id);
		selection_changed(g);
	} else {
		if (gp_marks) { GdkEvent *ev = gtk_event_controller_get_current_event(GTK_EVENT_CONTROLLER(c)); fprintf(stderr, "MARKABS tap            %.1f (event type %d source %d)\n", gp_now_ms(), ev ? (int)gdk_event_get_event_type(ev) : -1, ev && gdk_event_get_device(ev) ? (int)gdk_device_get_source(gdk_event_get_device(ev)) : -1); }
		g_signal_emit(g, sig[SIG_ACTIVATE], 0, (guint)pos);
	}
}
static void select_range(GpGrid *g, int a, int b) {
	g_hash_table_remove_all(g->selected);
	GHashTableIter it; gpointer k;
	g_hash_table_iter_init(&it, g->sel_base);
	while (g_hash_table_iter_next(&it, &k, NULL)) g_hash_table_add(g->selected, k);
	for (int i = MIN(a, b); i <= MAX(a, b); i++) if (i >= 0 && i < (int)g->shown->len) g_hash_table_add(g->selected, GUINT_TO_POINTER(shown_item(g, i)->id));
	selection_changed(g);
}
static void long_pressed(GtkGestureLongPress *lp, double x, double y, GpGrid *g) {
	int pos = pos_at(g, (int)(x * g->scale), g->scroll_y + (int)(y * g->scale));
	if (pos < 0) return;
	gtk_gesture_set_state(GTK_GESTURE(lp), GTK_EVENT_SEQUENCE_CLAIMED);
	g->selecting = TRUE; g->lp_active = TRUE; g->sel_anchor = pos; g->lp_x = x; g->lp_y = y; g->drag_y = y;
	g_hash_table_remove_all(g->sel_base);
	GHashTableIter it; gpointer k;
	g_hash_table_iter_init(&it, g->selected);
	while (g_hash_table_iter_next(&it, &k, NULL)) g_hash_table_add(g->sel_base, k);
	select_range(g, pos, pos);
}
static gboolean autoscroll_tick(GtkWidget *w, GdkFrameClock *c, gpointer d) {
	GpGrid *g = GP_GRID(w);
	double h = gtk_widget_get_height(w), v = 0;
	if (g->drag_y < 70) v = -(70 - g->drag_y) * 0.35; else if (g->drag_y > h - 70) v = (g->drag_y - (h - 70)) * 0.35;
	if (!g->lp_active || v == 0) { g->autoscroll_id = 0; return G_SOURCE_REMOVE; }
	gtk_adjustment_set_value(g->vadj, gtk_adjustment_get_value(g->vadj) + v);
	int pos = pos_at(g, (int)(g->lp_x * g->scale), g->scroll_y + (int)(g->drag_y * g->scale));
	if (pos >= 0) select_range(g, g->sel_anchor, pos);
	return G_SOURCE_CONTINUE;
}
static void drag_update(GtkGestureDrag *dg, double ox, double oy, GpGrid *g) {
	if (!g->lp_active) return;
	double sx, sy; gtk_gesture_drag_get_start_point(dg, &sx, &sy);
	g->lp_x = sx + ox; g->drag_y = sy + oy;
	int pos = pos_at(g, (int)(g->lp_x * g->scale), g->scroll_y + (int)(g->drag_y * g->scale));
	if (pos >= 0) select_range(g, g->sel_anchor, pos);
	double h = gtk_widget_get_height(GTK_WIDGET(g));
	if ((g->drag_y < 70 || g->drag_y > h - 70) && !g->autoscroll_id) g->autoscroll_id = gtk_widget_add_tick_callback(GTK_WIDGET(g), autoscroll_tick, NULL, NULL);
}
static gboolean lp_clear(gpointer d) { GP_GRID(d)->lp_active = FALSE; return G_SOURCE_REMOVE; }
static void drag_end(GtkGestureDrag *dg, double ox, double oy, GpGrid *g) { if (g->lp_active) g_idle_add(lp_clear, g); }

/* ---------- public bits ---------- */
gboolean gp_grid_tile_rect(GpGrid *g, guint pos, graphene_rect_t *r) {
	int x, y;
	if (!g->have_layout || !pos_rect(&g->L, pos, &x, &y)) return FALSE;
	double s = g->scale;
	*r = GRAPHENE_RECT_INIT(x / s, (y - g->scroll_y) / s, g->L.tile / s, g->L.tile / s);
	return y + g->L.tile > g->scroll_y && y < g->scroll_y + g->Hd;
}
void gp_grid_scroll_to(GpGrid *g, guint pos) {
	int x, y;
	if (!g->have_layout || !pos_rect(&g->L, pos, &x, &y)) return;
	if (y >= g->scroll_y && y + g->L.tile <= g->scroll_y + g->Hd) return;
	set_scroll_device(g, y - (g->Hd - g->L.tile) / 2);
}
void gp_grid_scroll_top(GpGrid *g) { if (g->have_layout) set_scroll_device(g, 0); }
gboolean gp_grid_is_full(GpGrid *g) { return g->full_emitted; }
void gp_grid_trim(GpGrid *g) {
	GHashTableIter it; gpointer k, v; int keep = g->Hd / PAGE_H + 1;
	g_hash_table_iter_init(&it, g->pages);
	while (g_hash_table_iter_next(&it, &k, &v)) if (GPOINTER_TO_INT(k) > keep && !((Page *)v)->pending) g_hash_table_iter_remove(&it);
	g_hash_table_remove_all(g->dur_layouts);
}
char *gp_grid_label_at(GpGrid *g, double frac) {
	Layout *L = &g->L;
	if (!g->have_layout || !L->rows->len) return NULL;
	int y = (int)(frac * MAX(0, L->height - g->Hd)) + g->Hd / 3;
	Row *row = &g_array_index(L->rows, Row, row_at(L, y));
	Section *s = &g_array_index(L->sections, Section, row->section);
	time_t nowt = time(NULL); struct tm now; localtime_r(&nowt, &now);
	return section_label(s->time, TRUE, &now, TRUE);
}

/* ---------- scroll benchmark ---------- */
static int cmp_double(gconstpointer a, gconstpointer b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }
static gboolean test_tick(GtkWidget *w, GdkFrameClock *c, gpointer d) {
	GpGrid *g = GP_GRID(w);
	gint64 ft = gdk_frame_clock_get_frame_time(c); double now = gp_now_ms();
	if (g->test_last_ft) { double dt = (ft - g->test_last_ft) / 1000.0; g_array_append_val(g->test_dt, dt); }
	double step = g->test_last_ft ? (ft - g->test_last_ft) / 1e6 * g->test_v : 0;
	g->test_last_ft = ft;
	g->test_pos += step;
	double maxv = gtk_adjustment_get_upper(g->vadj) - gtk_adjustment_get_page_size(g->vadj);
	gboolean end = now >= g->test_end || g->test_pos / g->scale >= maxv;
	gtk_adjustment_set_value(g->vadj, MIN(g->test_pos / g->scale, maxv));
	if (!end) return G_SOURCE_CONTINUE;
	GArray *a = g->test_dt; guint n = a->len; double sum = 0, max = 0; int over20 = 0, over36 = 0;
	for (guint i = 0; i < n; i++) { double v = g_array_index(a, double, i); sum += v; if (v > max) max = v; if (v > 20) over20++; if (v > 36) over36++; }
	g_array_sort(a, cmp_double);
	fprintf(stderr, "SCROLLTEST density=%d speed=%.0fpx/s frames=%u avg=%.2fms p50=%.2f p95=%.2f p99=%.2f max=%.2f over20ms=%d over36ms=%d placeholder_frames=%d of %d distance=%.0fpx\n",
	        g->density, g->test_v, n, n ? sum / n : 0, n ? g_array_index(a, double, n / 2) : 0, n ? g_array_index(a, double, n * 95 / 100) : 0, n ? g_array_index(a, double, n * 99 / 100) : 0,
	        max, over20, over36, g->test_missing, g->test_frames, g->test_pos);
	g_array_free(a, TRUE); g->test_dt = NULL; g->test_tick = 0;
	return G_SOURCE_REMOVE;
}
void gp_grid_test_scroll(GpGrid *g, double v, double seconds) {
	if (g->test_tick || !g->vadj) return;
	g->test_v = v; g->test_end = gp_now_ms() + seconds * 1000; g->test_dt = g_array_new(FALSE, FALSE, sizeof(double));
	g->test_missing = g->test_frames = 0; g->test_last_ft = 0; g->test_pos = g->scroll_y;
	g->test_tick = gtk_widget_add_tick_callback(GTK_WIDGET(g), test_tick, NULL, NULL);
}

/* ---------- GObject ---------- */
static void set_adj(GpGrid *g, GtkAdjustment **slot, GtkAdjustment *a, gboolean vertical) {
	if (*slot) { g_signal_handlers_disconnect_by_data(*slot, g); g_object_unref(*slot); }
	*slot = a ? g_object_ref_sink(a) : NULL;
	if (a && vertical) { g_signal_connect(a, "value-changed", G_CALLBACK(value_changed), g); update_adjustment(g); }
}
static void gp_grid_set_property(GObject *o, guint id, const GValue *v, GParamSpec *p) {
	GpGrid *g = GP_GRID(o);
	switch (id) {
	case PROP_HADJ: set_adj(g, &g->hadj, g_value_get_object(v), FALSE); break;
	case PROP_VADJ: set_adj(g, &g->vadj, g_value_get_object(v), TRUE); break;
	case PROP_HPOL: g->hpolicy = g_value_get_enum(v); break;
	case PROP_VPOL: g->vpolicy = g_value_get_enum(v); break;
	}
}
static void gp_grid_get_property(GObject *o, guint id, GValue *v, GParamSpec *p) {
	GpGrid *g = GP_GRID(o);
	switch (id) {
	case PROP_HADJ: g_value_set_object(v, g->hadj); break;
	case PROP_VADJ: g_value_set_object(v, g->vadj); break;
	case PROP_HPOL: g_value_set_enum(v, g->hpolicy); break;
	case PROP_VPOL: g_value_set_enum(v, g->vpolicy); break;
	}
}
static void gp_grid_class_init(GpGridClass *k) {
	GObjectClass *o = G_OBJECT_CLASS(k); GtkWidgetClass *w = GTK_WIDGET_CLASS(k);
	o->set_property = gp_grid_set_property; o->get_property = gp_grid_get_property;
	w->snapshot = gp_grid_snapshot; w->size_allocate = gp_grid_size_allocate; w->measure = gp_grid_measure; w->realize = gp_grid_realize; w->map = gp_grid_map;
	g_object_class_override_property(o, PROP_HADJ, "hadjustment"); g_object_class_override_property(o, PROP_VADJ, "vadjustment");
	g_object_class_override_property(o, PROP_HPOL, "hscroll-policy"); g_object_class_override_property(o, PROP_VPOL, "vscroll-policy");
	sig[SIG_ACTIVATE] = g_signal_new("activate", GP_TYPE_GRID, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_UINT);
	sig[SIG_SELECTION] = g_signal_new("selection-changed", GP_TYPE_GRID, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
	sig[SIG_FULL] = g_signal_new("full", GP_TYPE_GRID, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
	sig[SIG_CONTENT] = g_signal_new("content-changed", GP_TYPE_GRID, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
	sig[SIG_DENSITY] = g_signal_new("density-changed", GP_TYPE_GRID, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
	gtk_widget_class_set_css_name(w, "gpgrid");
}
static void gp_grid_init(GpGrid *g) {
	g->shown = g_array_new(FALSE, FALSE, sizeof(guint));
	g->pages = g_hash_table_new_full(NULL, NULL, NULL, page_free);
	g->selected = g_hash_table_new(NULL, NULL); g->sel_base = g_hash_table_new(NULL, NULL);
	g->dur_layouts = g_hash_table_new_full(NULL, NULL, NULL, g_object_unref);
	g->pool = g_thread_pool_new(page_job, NULL, 3, FALSE, NULL);
	g_thread_pool_set_sort_function(g->pool, job_order, NULL);
	g->pinch_k = 1; g->density = 1; g->scale = 1;
	GtkGesture *click = gtk_gesture_click_new();
	g_signal_connect(click, "released", G_CALLBACK(click_released), g);
	g_signal_connect(click, "pressed", G_CALLBACK(click_pressed), g);
	gtk_widget_add_controller(GTK_WIDGET(g), GTK_EVENT_CONTROLLER(click));
	GtkGesture *lp = gtk_gesture_long_press_new(), *drag = gtk_gesture_drag_new();
	g_signal_connect(lp, "pressed", G_CALLBACK(long_pressed), g);
	g_signal_connect(drag, "drag-update", G_CALLBACK(drag_update), g);
	g_signal_connect(drag, "drag-end", G_CALLBACK(drag_end), g);
	gtk_widget_add_controller(GTK_WIDGET(g), GTK_EVENT_CONTROLLER(lp)); gtk_widget_add_controller(GTK_WIDGET(g), GTK_EVENT_CONTROLLER(drag));
	gtk_gesture_group(lp, drag);
	GtkGesture *zoom = gtk_gesture_zoom_new();
	g_signal_connect(zoom, "begin", G_CALLBACK(zoom_begin), g);
	g_signal_connect(zoom, "scale-changed", G_CALLBACK(zoom_scale), g);
	g_signal_connect(zoom, "end", G_CALLBACK(zoom_end), g);
	g_signal_connect(zoom, "cancel", G_CALLBACK(zoom_end), g);
	gtk_widget_add_controller(GTK_WIDGET(g), GTK_EVENT_CONTROLLER(zoom));
}
GtkWidget *gp_grid_new(GpLib *lib) {
	GpGrid *g = g_object_new(GP_TYPE_GRID, NULL);
	g->lib = lib;
	rebuild_shown(g);
	gp_lib_set_changed(lib, lib_changed, g);
	return GTK_WIDGET(g);
}

/* ---------- scrubber: a handle on the right edge, with the month under the finger ---------- */
#define GP_TYPE_SCRUBBER (gp_scrubber_get_type())
G_DECLARE_FINAL_TYPE(GpScrubber, gp_scrubber, GP, SCRUBBER, GtkWidget)
struct _GpScrubber { GtkWidget parent; GpGrid *grid; gboolean dragging; double shown_until; guint hide_id; char *label; double grab_dy; };
G_DEFINE_FINAL_TYPE(GpScrubber, gp_scrubber, GTK_TYPE_WIDGET)
#define SCRUB_W 44
#define HANDLE_H 52
static gboolean scrub_usable(GpScrubber *s) { GtkAdjustment *a = s->grid->vadj; return a && gtk_adjustment_get_upper(a) > gtk_adjustment_get_page_size(a) * 2.5; }
static double scrub_frac(GpScrubber *s) { GtkAdjustment *a = s->grid->vadj; double m = gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a); return m > 0 ? gtk_adjustment_get_value(a) / m : 0; }
static gboolean scrub_hide(gpointer d) {
	GpScrubber *s = d;
	if (s->dragging || gp_now_ms() < s->shown_until) return G_SOURCE_CONTINUE;
	s->hide_id = 0; gtk_widget_set_can_target(GTK_WIDGET(s), FALSE); gtk_widget_queue_draw(GTK_WIDGET(s));
	return G_SOURCE_REMOVE;
}
static void scrub_show(GpScrubber *s) {
	if (!scrub_usable(s)) return;
	s->shown_until = gp_now_ms() + 1600;
	if (!s->hide_id) { s->hide_id = g_timeout_add(250, scrub_hide, s); gtk_widget_set_can_target(GTK_WIDGET(s), TRUE); }
	gtk_widget_queue_draw(GTK_WIDGET(s));
}
static void scrub_value_changed(GtkAdjustment *a, GpScrubber *s) { scrub_show(s); }
static void scrub_snapshot(GtkWidget *w, GtkSnapshot *snap) {
	GpScrubber *s = GP_SCRUBBER(w);
	if (!s->hide_id || !s->grid->vadj) return;
	int W = gtk_widget_get_width(w), H = gtk_widget_get_height(w);
	float y = 6 + scrub_frac(s) * (H - HANDLE_H - 12);
	GskRoundedRect rr; float hw = s->dragging ? 30 : 22;
	gsk_rounded_rect_init_from_rect(&rr, &GRAPHENE_RECT_INIT(W - hw - 4, y, hw, HANDLE_H), hw / 2);
	gtk_snapshot_push_rounded_clip(snap, &rr);
	gtk_snapshot_append_color(snap, &(GdkRGBA){ 0.21f, 0.52f, 0.89f, 0.96f }, &rr.bounds);
	gtk_snapshot_pop(snap);
	/* grip: two chevrons */
	for (int i = 0; i < 2; i++) gtk_snapshot_append_color(snap, &(GdkRGBA){ 1, 1, 1, 0.95f }, &GRAPHENE_RECT_INIT(W - 4 - hw / 2 - 5, y + HANDLE_H / 2 - 4 + i * 6, 10, 2));
	if (s->dragging && s->label) {
		PangoLayout *pl = gtk_widget_create_pango_layout(w, s->label);
		PangoAttrList *al = pango_attr_list_new(); pango_attr_list_insert(al, pango_attr_weight_new(PANGO_WEIGHT_BOLD)); pango_layout_set_attributes(pl, al); pango_attr_list_unref(al);
		int tw, th; pango_layout_get_pixel_size(pl, &tw, &th);
		float bw = tw + 28, bh = th + 16, bx = W - hw - 16 - bw, by = y + (HANDLE_H - bh) / 2;
		gsk_rounded_rect_init_from_rect(&rr, &GRAPHENE_RECT_INIT(bx, by, bw, bh), bh / 2);
		gtk_snapshot_push_rounded_clip(snap, &rr); gtk_snapshot_append_color(snap, &(GdkRGBA){ 0.12f, 0.12f, 0.13f, 0.92f }, &rr.bounds); gtk_snapshot_pop(snap);
		gtk_snapshot_save(snap); gtk_snapshot_translate(snap, &GRAPHENE_POINT_INIT(bx + 14, by + 8)); gtk_snapshot_append_layout(snap, pl, &(GdkRGBA){ 1, 1, 1, 1 }); gtk_snapshot_restore(snap);
		g_object_unref(pl);
	}
}
static void scrub_set(GpScrubber *s, double y) {
	GtkAdjustment *a = s->grid->vadj; int H = gtk_widget_get_height(GTK_WIDGET(s));
	double f = CLAMP((y - s->grab_dy - 6) / MAX(1, H - HANDLE_H - 12), 0, 1);
	gtk_adjustment_set_value(a, f * (gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a)));
	g_free(s->label); s->label = gp_grid_label_at(s->grid, f);
	gtk_widget_queue_draw(GTK_WIDGET(s));
}
static void scrub_drag_begin(GtkGestureDrag *d, double x, double y, GpScrubber *s) {
	int H = gtk_widget_get_height(GTK_WIDGET(s)), W = gtk_widget_get_width(GTK_WIDGET(s));
	double hy = 6 + scrub_frac(s) * (H - HANDLE_H - 12);
	if (!s->hide_id || y < hy - 14 || y > hy + HANDLE_H + 14 || x < W - SCRUB_W) { gtk_gesture_set_state(GTK_GESTURE(d), GTK_EVENT_SEQUENCE_DENIED); return; }
	gtk_gesture_set_state(GTK_GESTURE(d), GTK_EVENT_SEQUENCE_CLAIMED);
	s->dragging = TRUE; s->grab_dy = y - hy;
	scrub_set(s, y);
}
static void scrub_drag_update(GtkGestureDrag *d, double ox, double oy, GpScrubber *s) { if (!s->dragging) return; double sx, sy; gtk_gesture_drag_get_start_point(d, &sx, &sy); scrub_set(s, sy + oy); }
static void scrub_drag_end(GtkGestureDrag *d, double ox, double oy, GpScrubber *s) { s->dragging = FALSE; s->shown_until = gp_now_ms() + 1600; gtk_widget_queue_draw(GTK_WIDGET(s)); }
static void scrub_measure(GtkWidget *w, GtkOrientation o, int for_size, int *min, int *nat, int *mb, int *nb) { *min = *nat = o == GTK_ORIENTATION_HORIZONTAL ? 200 : 1; }
static gboolean scrub_contains(GtkWidget *w, double x, double y) {
	GpScrubber *s = GP_SCRUBBER(w); int H = gtk_widget_get_height(w), W = gtk_widget_get_width(w);
	if (!s->hide_id || !s->grid->vadj) return FALSE;
	double hy = 6 + scrub_frac(s) * (H - HANDLE_H - 12);
	return s->dragging || (x >= W - SCRUB_W && y >= hy - 14 && y <= hy + HANDLE_H + 14);
}
static void gp_scrubber_class_init(GpScrubberClass *k) { GtkWidgetClass *w = GTK_WIDGET_CLASS(k); w->snapshot = scrub_snapshot; w->measure = scrub_measure; w->contains = scrub_contains; }
static void gp_scrubber_init(GpScrubber *s) {
	GtkGesture *d = gtk_gesture_drag_new();
	g_signal_connect(d, "drag-begin", G_CALLBACK(scrub_drag_begin), s);
	g_signal_connect(d, "drag-update", G_CALLBACK(scrub_drag_update), s);
	g_signal_connect(d, "drag-end", G_CALLBACK(scrub_drag_end), s);
	gtk_widget_add_controller(GTK_WIDGET(s), GTK_EVENT_CONTROLLER(d));
	gtk_widget_set_can_target(GTK_WIDGET(s), FALSE);
}
static void scrub_adj_notify(GpGrid *g, GParamSpec *p, GpScrubber *s) { if (g->vadj) g_signal_connect_object(g->vadj, "value-changed", G_CALLBACK(scrub_value_changed), s, 0); }
GtkWidget *gp_grid_scrubber_new(GpGrid *g) {
	GpScrubber *s = g_object_new(GP_TYPE_SCRUBBER, "halign", GTK_ALIGN_END, "valign", GTK_ALIGN_FILL, NULL);
	s->grid = g;
	if (g->vadj) g_signal_connect_object(g->vadj, "value-changed", G_CALLBACK(scrub_value_changed), s, 0);
	g_signal_connect_object(g, "notify::vadjustment", G_CALLBACK(scrub_adj_notify), s, 0);
	return GTK_WIDGET(s);
}
