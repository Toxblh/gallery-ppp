/* lib.c */
#define _GNU_SOURCE
#include "lib.h"
#include "mp4fix.h"
#include "img.h"
#include "exif.h"
#include "util.h"
#include <gio/gio.h>
#include <gdk/gdk.h>
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define INDEX_MAGIC 0x58495047u /* "GPIX" */
#define INDEX_VERSION 3
#define THUMB_SHORT 256
#define THUMB_LONG_MAX 1024

typedef struct { guint32 magic, version, count, strings_len, next_id, pad; guint64 atlas_size; } IndexHeader;
typedef struct { GpItem item; char *path; gboolean replace; } Add;
typedef struct { gint64 mtime; guint64 size; gboolean done; gboolean seen; } Known;
typedef struct { char *path; gint64 mtime; guint64 size; int kind; gboolean replace, external; GpLib *lib; } Job;

struct GpLib {
	GArray *items; GByteArray *strtab;
	int atlas_fd; guint64 atlas_size;
	char *cache_dir, *data_dir; char **roots;
	GHashTable *favs;
	guint32 next_id; guint generation;
	GpLibChanged changed; gpointer changed_user;
	GMutex lock; GArray *pending_adds; GPtrArray *pending_removes, *pending_dirs; guint flush_id; gboolean scan_done_pending;
	gboolean scanning, rescan_wanted; guint rescan_id, save_id;
	gboolean quiet;
	GHashTable *monitors; /* dir path -> GFileMonitor */
	GMutex video_lock;
};

/* ---------- small helpers ---------- */
gboolean gp_is_media_name(const char *name, int *kind) {
	const char *dot = strrchr(name, '.');
	if (!dot) return FALSE;
	static const char *photo[] = { "jpg", "jpeg", "png", "webp", NULL }, *video[] = { "mp4", "mov", "mkv", "webm", "m4v", NULL };
	for (int i = 0; photo[i]; i++) if (!g_ascii_strcasecmp(dot + 1, photo[i])) { if (kind) *kind = GP_PHOTO; return TRUE; }
	for (int i = 0; video[i]; i++) if (!g_ascii_strcasecmp(dot + 1, video[i])) { if (kind) *kind = GP_VIDEO; return TRUE; }
	return FALSE;
}
static gboolean is_jpeg_name(const char *p) { const char *d = strrchr(p, '.'); return d && (!g_ascii_strcasecmp(d, ".jpg") || !g_ascii_strcasecmp(d, ".jpeg")); }
guint8 *gp_atlas_read(int fd, guint64 off, guint32 len) {
	if (fd < 0 || !len) return NULL;
	guint8 *b = g_malloc(len);
	if (pread(fd, b, len, off) != (ssize_t)len) { g_free(b); return NULL; }
	return b;
}
/* "..._YYYYMMDD_HHMMSS..." in a file name -> epoch, 0 if absent */
static gint64 time_from_name(const char *path) {
	const char *n = strrchr(path, '/'); n = n ? n + 1 : path;
	for (const char *p = n; *p; p++) {
		int Y, M, D, h, m, s;
		if (g_ascii_isdigit(*p) && strlen(p) >= 15 && p[8] == '_' && sscanf(p, "%4d%2d%2d_%2d%2d%2d", &Y, &M, &D, &h, &m, &s) == 6 &&
		    Y > 1990 && Y < 2100 && M >= 1 && M <= 12 && D >= 1 && D <= 31 && h < 24 && m < 60 && s < 62) {
			struct tm tm = { .tm_year = Y - 1900, .tm_mon = M - 1, .tm_mday = D, .tm_hour = h, .tm_min = m, .tm_sec = s, .tm_isdst = -1 };
			time_t t = mktime(&tm); if (t != (time_t)-1) return t;
		}
	}
	return 0;
}
guint gp_lib_count(GpLib *l) { return l->items->len; }
const GpItem *gp_lib_item(GpLib *l, guint i) { return &g_array_index(l->items, GpItem, i); }
const char *gp_lib_path(GpLib *l, guint i) { return (const char *)l->strtab->data + gp_lib_item(l, i)->path_off; }
int gp_lib_atlas_fd(GpLib *l) { return l->atlas_fd; }
guint gp_lib_generation(GpLib *l) { return l->generation; }
const char *gp_lib_cache_dir(GpLib *l) { return l->cache_dir; }
gboolean gp_lib_change_is_quiet(GpLib *l) { return l->quiet; }
void gp_lib_set_changed(GpLib *l, GpLibChanged cb, gpointer user) { l->changed = cb; l->changed_user = user; }
gboolean gp_lib_busy(GpLib *l) { return l->scanning || l->flush_id || l->rescan_id; }

/* newest first; ties by path so the order is stable */
static int item_cmp(GpLib *l, const GpItem *a, const char *apath, guint bi) {
	const GpItem *b = gp_lib_item(l, bi);
	if (a->time != b->time) return a->time > b->time ? -1 : 1;
	return -strcmp(apath, gp_lib_path(l, bi));
}
static guint insert_pos(GpLib *l, const GpItem *it, const char *path) {
	guint lo = 0, hi = l->items->len;
	while (lo < hi) { guint mid = (lo + hi) / 2; if (item_cmp(l, it, path, mid) > 0) lo = mid + 1; else hi = mid; }
	return lo;
}
static guint insert_item(GpLib *l, GpItem it, const char *path) {
	it.path_off = l->strtab->len;
	g_byte_array_append(l->strtab, (const guint8 *)path, strlen(path) + 1);
	if (g_hash_table_contains(l->favs, path)) it.flags |= GP_FAV; else it.flags &= ~GP_FAV;
	guint pos = insert_pos(l, &it, path);
	g_array_insert_val(l->items, pos, it);
	return pos;
}
int gp_lib_find_path(GpLib *l, const char *path) {
	for (guint i = 0; i < l->items->len; i++) if (!strcmp(gp_lib_path(l, i), path)) return i;
	return -1;
}
int gp_lib_find_id(GpLib *l, guint32 id) {
	for (guint i = 0; i < l->items->len; i++) if (gp_lib_item(l, i)->id == id) return i;
	return -1;
}

/* ---------- persistence ---------- */
static void load_favs(GpLib *l) {
	g_autofree char *f = g_build_filename(l->data_dir, "favourites", NULL), *txt = NULL;
	if (!g_file_get_contents(f, &txt, NULL, NULL)) return;
	char **lines = g_strsplit(txt, "\n", -1);
	for (char **p = lines; *p; p++) if (**p) g_hash_table_add(l->favs, g_strdup(*p));
	g_strfreev(lines);
}
static void save_favs(GpLib *l) {
	GString *s = g_string_new(NULL); GHashTableIter it; gpointer k;
	g_hash_table_iter_init(&it, l->favs);
	while (g_hash_table_iter_next(&it, &k, NULL)) { g_string_append(s, k); g_string_append_c(s, '\n'); }
	g_autofree char *f = g_build_filename(l->data_dir, "favourites", NULL);
	g_mkdir_with_parents(l->data_dir, 0700);
	g_file_set_contents(f, s->str, s->len, NULL);
	g_string_free(s, TRUE);
}
static void load_index(GpLib *l) {
	g_autofree char *f = g_build_filename(l->cache_dir, "index", NULL);
	gsize len; char *data;
	if (!g_file_get_contents(f, &data, &len, NULL)) return;
	IndexHeader *h = (IndexHeader *)data;
	if (len >= sizeof *h && h->magic == INDEX_MAGIC && h->version == INDEX_VERSION &&
	    len == sizeof *h + (gsize)h->count * sizeof(GpItem) + h->strings_len && h->strings_len && data[len - 1] == 0) {
		g_array_append_vals(l->items, data + sizeof *h, h->count);
		g_byte_array_append(l->strtab, (guint8 *)data + sizeof *h + (gsize)h->count * sizeof(GpItem), h->strings_len);
		l->next_id = h->next_id;
		for (guint i = 0; i < l->items->len; i++) {
			GpItem *it = &g_array_index(l->items, GpItem, i);
			if (it->path_off >= l->strtab->len) { g_array_set_size(l->items, 0); g_byte_array_set_size(l->strtab, 0); break; }
			if (it->flags & GP_EXTERNAL) { g_array_remove_index(l->items, i); i--; continue; }
			if (it->thumb_off + it->thumb_len > l->atlas_size) it->thumb_len = 0;
			it->flags &= ~GP_THUMB_FAILED; /* a failure is never kept for good: every start tries again */
			if (g_hash_table_contains(l->favs, (char *)l->strtab->data + it->path_off)) it->flags |= GP_FAV; else it->flags &= ~GP_FAV;
		}
	}
	g_free(data);
}
void gp_lib_save_now(GpLib *l) {
	if (l->save_id) { g_source_remove(l->save_id); l->save_id = 0; }
	/* compact the string table while writing */
	GByteArray *st = g_byte_array_new(); GArray *items = g_array_sized_new(FALSE, FALSE, sizeof(GpItem), l->items->len);
	for (guint i = 0; i < l->items->len; i++) {
		GpItem it = *gp_lib_item(l, i); const char *p = gp_lib_path(l, i);
		it.path_off = st->len; g_byte_array_append(st, (const guint8 *)p, strlen(p) + 1);
		g_array_append_val(items, it);
	}
	if (!st->len) g_byte_array_append(st, (const guint8 *)"", 1);
	IndexHeader h = { INDEX_MAGIC, INDEX_VERSION, items->len, st->len, l->next_id, 0, l->atlas_size };
	GByteArray *out = g_byte_array_new();
	g_byte_array_append(out, (guint8 *)&h, sizeof h);
	g_byte_array_append(out, (guint8 *)items->data, items->len * sizeof(GpItem));
	g_byte_array_append(out, st->data, st->len);
	g_autofree char *f = g_build_filename(l->cache_dir, "index", NULL);
	g_file_set_contents(f, (char *)out->data, out->len, NULL); /* atomic: temp file + rename */
	g_byte_array_free(out, TRUE); g_array_free(items, TRUE);
	/* adopt the compacted table */
	for (guint i = 0, off = 0; i < l->items->len; i++) { GpItem *it = &g_array_index(l->items, GpItem, i); it->path_off = off; off += strlen((char *)st->data + off) + 1; }
	g_byte_array_free(l->strtab, TRUE); l->strtab = st;
}
static gboolean save_cb(gpointer d) { GpLib *l = d; l->save_id = 0; gp_lib_save_now(l); return G_SOURCE_REMOVE; }
static void changed(GpLib *l) {
	l->generation++;
	if (!l->save_id) l->save_id = g_timeout_add_seconds(2, save_cb, l);
	if (l->changed) l->changed(l->changed_user);
}

/* ---------- thumbnails (worker threads) ---------- */
static guint32 average_color(const guint8 *p, int w, int h) {
	guint64 r = 0, g = 0, b = 0; int n = 0;
	for (int y = 0; y < h; y += 4) for (int x = 0; x < w; x += 4) { const guint8 *q = p + ((gsize)y * w + x) * 4; r += q[0]; g += q[1]; b += q[2]; n++; }
	if (!n) return 0x808080;
	return (guint32)(r / n) << 16 | (guint32)(g / n) << 8 | (guint32)(b / n);
}
/* RGBX at any size -> upright thumbnail JPEG appended to the atlas */
static gboolean store_thumb(GpLib *l, GpItem *it, guint8 *rgbx, int w, int h, int orient) {
	int tw, th;
	if (w >= h) { th = MIN(h, THUMB_SHORT); tw = (int)((double)w * th / h + 0.5); if (tw > THUMB_LONG_MAX) { tw = THUMB_LONG_MAX; th = MAX(1, (int)((double)h * tw / w + 0.5)); } }
	else { tw = MIN(w, THUMB_SHORT); th = (int)((double)h * tw / w + 0.5); if (th > THUMB_LONG_MAX) { th = THUMB_LONG_MAX; tw = MAX(1, (int)((double)w * th / h + 0.5)); } }
	guint8 *small = g_malloc((gsize)tw * th * 4);
	gp_resize_rgbx(rgbx, w * 4, 0, 0, w, h, small, tw * 4, tw, th);
	int ow, oh; guint8 *up = gp_orient_rgbx(small, tw, th, orient, &ow, &oh);
	gsize len; guint8 *jpg = gp_jpeg_encode(up, ow, oh, 82, &len);
	gboolean ok = FALSE;
	if (jpg) {
		g_mutex_lock(&l->lock);
		guint64 off = l->atlas_size;
		if (pwrite(l->atlas_fd, jpg, len, off) == (ssize_t)len) { l->atlas_size += len; ok = TRUE; }
		g_mutex_unlock(&l->lock);
		if (ok) { it->thumb_off = off; it->thumb_len = len; it->tw = ow; it->th = oh; it->color = average_color(up, ow, oh); }
		gp_jpeg_free(jpg);
	}
	if (up != small) free(up);
	g_free(small);
	return ok;
}
static gboolean thumb_jpeg(GpLib *l, Job *j, GpItem *it) {
	int fd = open(j->path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return FALSE;
	gboolean ok = FALSE;
	guint8 *m = j->size ? mmap(NULL, j->size, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
	if (m != MAP_FAILED) {
		madvise(m, j->size, MADV_SEQUENTIAL);
		GpExif x; gp_exif_parse(m, MIN(j->size, 262144), &x);
		gint64 t = gp_exif_time(x.datetime); if (t) it->time = t;
		it->orient = x.orientation;
		int fw, fh, w, h;
		if (gp_jpeg_size(m, j->size, &fw, &fh)) {
			int ow, oh; gp_orient_size(x.orientation, fw, fh, &ow, &oh); it->width = MIN(ow, 65535); it->height = MIN(oh, 65535);
			guint8 *px = gp_jpeg_decode(m, j->size, THUMB_SHORT, THUMB_SHORT, &w, &h);
			if (px) { ok = store_thumb(l, it, px, w, h, x.orientation); free(px); }
		}
		munmap(m, j->size);
	}
	close(fd);
	return ok;
}
static gboolean thumb_other_image(GpLib *l, Job *j, GpItem *it) {
	GdkTexture *t = gdk_texture_new_from_filename(j->path, NULL);
	if (!t) return FALSE;
	int w = gdk_texture_get_width(t), h = gdk_texture_get_height(t);
	it->width = MIN(w, 65535); it->height = MIN(h, 65535); it->orient = 1;
	guint8 *px = g_malloc((gsize)w * h * 4);
	GdkTextureDownloader *d = gdk_texture_downloader_new(t);
	gdk_texture_downloader_set_format(d, GDK_MEMORY_R8G8B8A8);
	gdk_texture_downloader_download_into(d, px, (gsize)w * 4);
	gdk_texture_downloader_free(d); g_object_unref(t);
	/* flatten transparency on white */
	for (gsize i = 0, n = (gsize)w * h; i < n; i++) { guint8 *p = px + i * 4, a = p[3]; if (a != 255) { p[0] = (p[0] * a + 255 * (255 - a)) / 255; p[1] = (p[1] * a + 255 * (255 - a)) / 255; p[2] = (p[2] * a + 255 * (255 - a)) / 255; } }
	gboolean ok = store_thumb(l, it, px, w, h, 1);
	g_free(px);
	return ok;
}
/* first frame of a video through GStreamer (loaded here, lazily, never at start-up) */
/* decodebin asks before it plugs an element: 2 = skip this one (hardware decoders, for the second attempt) */
static int skip_hardware(GstElement *bin, GstPad *pad, GstCaps *caps, GstElementFactory *f, gpointer d) {
	return gst_element_factory_list_is_type(f, GST_ELEMENT_FACTORY_TYPE_DECODER | GST_ELEMENT_FACTORY_TYPE_HARDWARE) ? 2 : 0;
}
static gboolean thumb_video_try(GpLib *l, Job *j, GpItem *it, gboolean software) {
	gboolean ok = FALSE;
	GpMp4 *fix = gp_mp4_open(j->path); /* an index with a nonsense length: see mp4fix.h */
	/* decodebin picks the hardware decoder (v4l2slh264dec) when there is one; the audio pad stays unlinked */
	g_autofree char *desc = g_strdup_printf("%s name=d ! decodebin name=b ! videoconvert ! videoflip video-direction=auto ! videoconvert ! video/x-raw,format=RGBx ! appsink name=s sync=false max-buffers=1", fix ? "appsrc" : "filesrc");
	GstElement *pipe = gst_parse_launch(desc, NULL);
	if (pipe) {
		GstElement *d = gst_bin_get_by_name(GST_BIN(pipe), "d"), *s = gst_bin_get_by_name(GST_BIN(pipe), "s"), *b = gst_bin_get_by_name(GST_BIN(pipe), "b");
		if (fix) { gp_mp4_attach(fix, d); fix = NULL; } else g_object_set(d, "location", j->path, NULL);
		if (software) g_signal_connect(b, "autoplug-select", G_CALLBACK(skip_hardware), NULL);
		gst_element_set_state(pipe, GST_STATE_PAUSED);
		/* wait for the first frame or for the error, whichever comes */
		GstBus *wbus = gst_element_get_bus(pipe);
		GstMessage *wm = gst_bus_timed_pop_filtered(wbus, 8 * GST_SECOND, GST_MESSAGE_ASYNC_DONE | GST_MESSAGE_ERROR);
		gboolean prerolled = wm && GST_MESSAGE_TYPE(wm) == GST_MESSAGE_ASYNC_DONE;
		if (!prerolled) {
			GError *e = NULL; if (wm) gst_message_parse_error(wm, &e, NULL);
			g_message("no thumbnail for %s (%s decoding): %s", j->path, software ? "software" : "default", e ? e->message : "no frame in 8 s");
			g_clear_error(&e);
		}
		if (wm) gst_message_unref(wm);
		gst_object_unref(wbus);
		GstSample *sample = prerolled ? gst_app_sink_try_pull_preroll(GST_APP_SINK(s), GST_SECOND) : NULL;
		if (sample) {
			gint64 dur = 0; if (gst_element_query_duration(pipe, GST_FORMAT_TIME, &dur)) it->duration_ms = dur / GST_MSECOND;
			GstCaps *caps = gst_sample_get_caps(sample); GstStructure *st = gst_caps_get_structure(caps, 0);
			int w = 0, h = 0; gst_structure_get_int(st, "width", &w); gst_structure_get_int(st, "height", &h);
			GstBuffer *buf = gst_sample_get_buffer(sample); GstMapInfo map;
			if (w > 0 && h > 0 && gst_buffer_map(buf, &map, GST_MAP_READ)) {
				int stride = GST_ROUND_UP_4(w * 4);
				if (map.size >= (gsize)stride * h) { it->width = MIN(w, 65535); it->height = MIN(h, 65535); it->orient = 1; ok = store_thumb(l, it, map.data, w, h, 1); }
				gst_buffer_unmap(buf, &map);
			}
			gst_sample_unref(sample);
		}
		gst_element_set_state(pipe, GST_STATE_NULL);
		gst_object_unref(d); gst_object_unref(s); gst_object_unref(b);
	}
	if (pipe) gst_object_unref(pipe);
	gp_mp4_free(fix);
	return ok;
}
static gboolean thumb_video(GpLib *l, Job *j, GpItem *it) {
	if (!j->size) return FALSE; /* an empty file: nothing to try */
	g_mutex_lock(&l->video_lock); /* one at a time: there is one hardware decoder */
	if (!gst_is_initialized()) gst_init(NULL, NULL);
	gboolean ok = thumb_video_try(l, j, it, FALSE) || thumb_video_try(l, j, it, TRUE);
	g_mutex_unlock(&l->video_lock);
	return ok;
}
static gboolean flush_cb(gpointer d);
static void job_run(gpointer data, gpointer user) {
	Job *j = data; GpLib *l = j->lib;
	Add a = { .path = j->path, .replace = j->replace };
	GpItem *it = &a.item; memset(it, 0, sizeof *it);
	it->mtime = j->mtime; it->size = j->size; it->kind = j->kind; it->orient = 1; it->color = 0x30303a;
	it->time = time_from_name(j->path); if (!it->time) it->time = j->mtime;
	gboolean ok = j->kind == GP_VIDEO ? thumb_video(l, j, it) : is_jpeg_name(j->path) ? thumb_jpeg(l, j, it) : thumb_other_image(l, j, it);
	if (!ok) it->flags |= GP_THUMB_FAILED;
	if (j->external) it->flags |= GP_EXTERNAL;
	g_mutex_lock(&l->lock);
	g_array_append_val(l->pending_adds, a);
	if (!l->flush_id) l->flush_id = g_timeout_add(60, flush_cb, l);
	g_mutex_unlock(&l->lock);
	g_free(j);
}

/* ---------- scanning ---------- */
typedef struct { GpLib *lib; GHashTable *known; GPtrArray *jobs, *dirs; } Scan;
static void walk(Scan *s, const char *dir, int depth) {
	DIR *d = opendir(dir);
	if (!d) return;
	g_ptr_array_add(s->dirs, g_strdup(dir));
	struct dirent *e;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		gsize n = strlen(e->d_name);
		if (n > 4 && !g_ascii_strcasecmp(e->d_name + n - 4, ".raw")) continue; /* camera raw side-cars and folders */
		char *path = g_build_filename(dir, e->d_name, NULL);
		struct stat st; int kind;
		if (stat(path, &st)) { g_free(path); continue; }
		if (S_ISDIR(st.st_mode)) { if (depth < 8) walk(s, path, depth + 1); g_free(path); continue; }
		if (!S_ISREG(st.st_mode) || !gp_is_media_name(e->d_name, &kind) || st.st_size == 0) { g_free(path); continue; }
		Known *k = g_hash_table_lookup(s->known, path);
		if (k) { k->seen = TRUE; if (k->done && k->mtime == st.st_mtime && k->size == (guint64)st.st_size) { g_free(path); continue; } }
		Job *j = g_new0(Job, 1);
		j->path = path; j->mtime = st.st_mtime; j->size = st.st_size; j->kind = kind; j->replace = k != NULL; j->lib = s->lib;
		g_ptr_array_add(s->jobs, j);
	}
	closedir(d);
}
static int job_newest_first(gconstpointer a, gconstpointer b) { const Job *x = *(Job **)a, *y = *(Job **)b; return x->kind != y->kind ? x->kind - y->kind : (x->mtime < y->mtime) - (x->mtime > y->mtime); }
static gpointer scan_thread(gpointer data) {
	Scan *s = data; GpLib *l = s->lib;
	double t0 = gp_now_ms();
	for (char **r = l->roots; *r; r++) walk(s, *r, 0);
	g_ptr_array_sort(s->jobs, job_newest_first); /* photos before videos, newest first */
	g_mutex_lock(&l->lock);
	GHashTableIter it; gpointer k, v;
	g_hash_table_iter_init(&it, s->known);
	while (g_hash_table_iter_next(&it, &k, &v)) if (!((Known *)v)->seen) g_ptr_array_add(l->pending_removes, g_strdup(k));
	for (guint i = 0; i < s->dirs->len; i++) g_ptr_array_add(l->pending_dirs, g_strdup(s->dirs->pdata[i]));
	g_mutex_unlock(&l->lock);
	guint njobs = s->jobs->len;
	if (njobs) {
		GThreadPool *pool = g_thread_pool_new(job_run, NULL, MIN(4, g_get_num_processors()), FALSE, NULL);
		for (guint i = 0; i < njobs; i++) g_thread_pool_push(pool, s->jobs->pdata[i], NULL);
		g_thread_pool_free(pool, FALSE, TRUE);
	}
	if (gp_marks) fprintf(stderr, "SCAN %u dirs, %u new/changed, %.0f ms\n", s->dirs->len, njobs, gp_now_ms() - t0);
	g_mutex_lock(&l->lock);
	l->scan_done_pending = TRUE;
	if (!l->flush_id) l->flush_id = g_timeout_add(0, flush_cb, l);
	g_mutex_unlock(&l->lock);
	g_hash_table_unref(s->known); g_ptr_array_free(s->jobs, TRUE); g_ptr_array_free(s->dirs, TRUE); g_free(s);
	return NULL;
}
static void start_scan(GpLib *l);
static gboolean rescan_cb(gpointer d) { GpLib *l = d; l->rescan_id = 0; start_scan(l); return G_SOURCE_REMOVE; }
static void monitor_event(GFileMonitor *m, GFile *f, GFile *other, GFileMonitorEvent ev, gpointer d) {
	GpLib *l = d;
	if (ev == G_FILE_MONITOR_EVENT_ATTRIBUTE_CHANGED) return;
	if (l->scanning) { l->rescan_wanted = TRUE; return; }
	if (!l->rescan_id) l->rescan_id = g_timeout_add(ev == G_FILE_MONITOR_EVENT_CHANGED ? 700 : 150, rescan_cb, l);
}
static gboolean flush_cb(gpointer d) {
	GpLib *l = d;
	g_mutex_lock(&l->lock);
	GArray *adds = l->pending_adds; l->pending_adds = g_array_new(FALSE, FALSE, sizeof(Add));
	GPtrArray *rem = l->pending_removes; l->pending_removes = g_ptr_array_new_with_free_func(g_free);
	GPtrArray *dirs = l->pending_dirs; l->pending_dirs = g_ptr_array_new_with_free_func(g_free);
	gboolean done = l->scan_done_pending; l->scan_done_pending = FALSE;
	l->flush_id = 0;
	g_mutex_unlock(&l->lock);
	gboolean any = FALSE;
	for (guint i = 0; i < rem->len; i++) { int k = gp_lib_find_path(l, rem->pdata[i]); if (k >= 0) { g_array_remove_index(l->items, k); any = TRUE; } }
	for (guint i = 0; i < adds->len; i++) {
		Add *a = &g_array_index(adds, Add, i);
		int k = gp_lib_find_path(l, a->path); /* cheap enough: a few thousand short strings */
		if (k >= 0) { a->item.id = gp_lib_item(l, k)->id; g_array_remove_index(l->items, k); } else a->item.id = ++l->next_id;
		insert_item(l, a->item, a->path);
		g_free(a->path); any = TRUE;
	}
	if (dirs->len) { /* monitors: one per directory, kept across scans */
		GHashTable *want = g_hash_table_new(g_str_hash, g_str_equal);
		for (guint i = 0; i < dirs->len; i++) {
			g_hash_table_add(want, dirs->pdata[i]);
			if (!g_hash_table_contains(l->monitors, dirs->pdata[i])) {
				GFile *f = g_file_new_for_path(dirs->pdata[i]);
				GFileMonitor *m = g_file_monitor_directory(f, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
				g_object_unref(f);
				if (m) { g_file_monitor_set_rate_limit(m, 200); g_signal_connect(m, "changed", G_CALLBACK(monitor_event), l); g_hash_table_insert(l->monitors, g_strdup(dirs->pdata[i]), m); }
			}
		}
		GHashTableIter it; gpointer k;
		g_hash_table_iter_init(&it, l->monitors);
		while (g_hash_table_iter_next(&it, &k, NULL)) if (!g_hash_table_contains(want, k)) g_hash_table_iter_remove(&it);
		g_hash_table_unref(want);
	}
	g_array_free(adds, TRUE); g_ptr_array_free(rem, TRUE); g_ptr_array_free(dirs, TRUE);
	if (done) {
		l->scanning = FALSE;
		GP_MARK("scan-done");
		if (l->rescan_wanted) { l->rescan_wanted = FALSE; if (!l->rescan_id) l->rescan_id = g_timeout_add(150, rescan_cb, l); }
	}
	if (any) changed(l);
	else if (done) { l->quiet = TRUE; if (l->changed) l->changed(l->changed_user); l->quiet = FALSE; } /* scan over, same content */
	return G_SOURCE_REMOVE;
}
static void start_scan(GpLib *l) {
	if (l->scanning) { l->rescan_wanted = TRUE; return; }
	l->scanning = TRUE;
	Scan *s = g_new0(Scan, 1);
	s->lib = l; s->jobs = g_ptr_array_new(); s->dirs = g_ptr_array_new_with_free_func(g_free);
	s->known = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	for (guint i = 0; i < l->items->len; i++) {
		const GpItem *it = gp_lib_item(l, i); Known *k = g_new0(Known, 1);
		k->mtime = it->mtime; k->size = it->size; k->done = it->thumb_len || (it->flags & GP_THUMB_FAILED);
		if (it->flags & GP_EXTERNAL) { k->seen = TRUE; if (!k->done) { Job *j = g_new0(Job, 1); j->path = g_strdup(gp_lib_path(l, i)); j->mtime = it->mtime; j->size = it->size; j->kind = it->kind; j->replace = TRUE; j->lib = l; j->external = TRUE; g_ptr_array_add(s->jobs, j); } }
		g_hash_table_insert(s->known, g_strdup(gp_lib_path(l, i)), k);
	}
	g_thread_unref(g_thread_new("gp-scan", scan_thread, s));
}
void gp_lib_start(GpLib *l) { start_scan(l); }

/* ---------- edits from the UI ---------- */
int gp_lib_ensure(GpLib *l, const char *path) {
	int k = gp_lib_find_path(l, path);
	if (k >= 0) return k;
	struct stat st; int kind;
	if (stat(path, &st) || !S_ISREG(st.st_mode) || !gp_is_media_name(path, &kind)) return -1;
	GpItem it = {0};
	it.mtime = st.st_mtime; it.size = st.st_size; it.kind = kind; it.orient = 1; it.color = 0x30303a; it.id = ++l->next_id;
	it.time = time_from_name(path); if (!it.time) it.time = st.st_mtime;
	if (kind == GP_PHOTO && is_jpeg_name(path)) { /* orientation and size now, the thumbnail follows from the scanner */
		int fd = open(path, O_RDONLY | O_CLOEXEC); guint8 head[65536]; ssize_t n = fd >= 0 ? read(fd, head, sizeof head) : 0;
		if (fd >= 0) close(fd);
		GpExif x; if (n > 0 && gp_exif_parse(head, n, &x)) { it.orient = x.orientation; gint64 t = gp_exif_time(x.datetime); if (t) it.time = t; }
	}
	gboolean inside = FALSE;
	for (char **r = l->roots; *r; r++) { gsize n = strlen(*r); if (!strncmp(path, *r, n) && path[n] == '/') inside = TRUE; }
	if (!inside) it.flags |= GP_EXTERNAL;
	guint pos = insert_item(l, it, path);
	changed(l);
	if (!l->rescan_id) l->rescan_id = g_timeout_add(300, rescan_cb, l);
	return pos;
}
void gp_lib_set_fav(GpLib *l, guint i, gboolean fav) {
	GpItem *it = &g_array_index(l->items, GpItem, i); const char *p = gp_lib_path(l, i);
	if (fav) { it->flags |= GP_FAV; g_hash_table_add(l->favs, g_strdup(p)); } else { it->flags &= ~GP_FAV; g_hash_table_remove(l->favs, p); }
	save_favs(l);
	changed(l);
}
void gp_lib_take(GpLib *l, guint i, GpItem *item, char **path) {
	*item = *gp_lib_item(l, i); *path = g_strdup(gp_lib_path(l, i));
	g_array_remove_index(l->items, i);
	changed(l);
}
void gp_lib_reinsert(GpLib *l, const GpItem *item, const char *path) {
	if (gp_lib_find_path(l, path) >= 0) return;
	insert_item(l, *item, path);
	changed(l);
}

GpLib *gp_lib_new(void) {
	GpLib *l = g_new0(GpLib, 1);
	const char *c = g_getenv("GPPP_CACHE"), *r = g_getenv("GPPP_ROOTS");
	l->cache_dir = c ? g_strdup(c) : g_build_filename(g_get_user_cache_dir(), "gallery-ppp", NULL);
	l->data_dir = c ? g_strdup(c) : g_build_filename(g_get_user_data_dir(), "gallery-ppp", NULL);
	g_mkdir_with_parents(l->cache_dir, 0700);
	if (r) l->roots = g_strsplit(r, ":", -1);
	else {
		const char *p = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES), *v = g_get_user_special_dir(G_USER_DIRECTORY_VIDEOS);
		GPtrArray *a = g_ptr_array_new();
		if (p) g_ptr_array_add(a, g_strdup(p));
		if (v && g_strcmp0(p, v)) g_ptr_array_add(a, g_strdup(v));
		g_ptr_array_add(a, NULL);
		l->roots = (char **)g_ptr_array_free(a, FALSE);
	}
	l->items = g_array_new(FALSE, FALSE, sizeof(GpItem)); l->strtab = g_byte_array_new();
	l->favs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	l->pending_adds = g_array_new(FALSE, FALSE, sizeof(Add));
	l->pending_removes = g_ptr_array_new_with_free_func(g_free); l->pending_dirs = g_ptr_array_new_with_free_func(g_free);
	l->monitors = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_object_unref);
	g_mutex_init(&l->lock); g_mutex_init(&l->video_lock);
	g_autofree char *af = g_build_filename(l->cache_dir, "atlas", NULL);
	l->atlas_fd = open(af, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	struct stat st; if (l->atlas_fd >= 0 && !fstat(l->atlas_fd, &st)) l->atlas_size = st.st_size;
	load_favs(l);
	load_index(l);
	return l;
}
