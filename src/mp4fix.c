#define _GNU_SOURCE
#include "mp4fix.h"
#include <gst/app/gstappsrc.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <sys/stat.h>

struct _GpMp4 { int fd; gint64 size, moov_off, pos; guint8 *moov; gsize moov_len; };

static guint32 r32(const guint8 *p) { return GST_READ_UINT32_BE(p); }
static guint64 r64(const guint8 *p) { return GST_READ_UINT64_BE(p); }
/* the next box of the given type inside [*from, end): payload start and end; *from moves past it */
static gboolean child(const guint8 *b, gsize *from, gsize end, const char *type, gsize *ps, gsize *pe) {
	gsize p = *from;
	while (p + 8 <= end) {
		guint64 sz = r32(b + p); gsize hl = 8;
		if (sz == 1) { if (p + 16 > end) return FALSE; sz = r64(b + p + 8); hl = 16; } else if (sz == 0) sz = end - p;
		if (sz < hl || sz > end - p) return FALSE;
		if (!memcmp(b + p + 4, type, 4)) { *ps = p + hl; *pe = p + sz; *from = p + sz; return TRUE; }
		p += sz;
	}
	return FALSE;
}
/* mvhd, tkhd and mdhd start alike; where their time scale (not in tkhd) and duration sit */
typedef struct { guint8 *dur; gboolean wide; guint32 scale; guint64 duration; } Times;
static gboolean times(guint8 *b, gsize s, gsize e, gboolean tkhd, Times *t) {
	if (s + 1 > e) return FALSE;
	t->wide = b[s] == 1;
	gsize off = s + 4 + (t->wide ? 16 : 8) + (tkhd ? 8 : 0), need = (tkhd ? 0 : 4) + (t->wide ? 8 : 4);
	if (off + need > e) return FALSE;
	t->scale = tkhd ? 0 : r32(b + off); t->dur = b + off + (tkhd ? 0 : 4);
	t->duration = t->wide ? r64(t->dur) : r32(t->dur);
	return TRUE;
}
static void set_duration(Times *t, guint64 d) { if (t->wide) GST_WRITE_UINT64_BE(t->dur, d); else GST_WRITE_UINT32_BE(t->dur, (guint32)MIN(d, G_MAXUINT32)); }

static gboolean repair(guint8 *b, gsize len) {
	gsize from = 0, s, e; Times mv;
	if (!child(b, &from, len, "mvhd", &s, &e) || !times(b, s, e, FALSE, &mv) || !mv.scale) return FALSE;
	/* how long the media really is */
	double real = 0; gsize ts, te;
	for (from = 0; child(b, &from, len, "trak", &ts, &te); ) {
		gsize f2 = ts, ms, me, f3, hs, he; Times md;
		if (!child(b, &f2, te, "mdia", &ms, &me)) continue;
		f3 = ms; if (!child(b, &f3, me, "mdhd", &hs, &he) || !times(b, hs, he, FALSE, &md) || !md.scale) continue;
		real = MAX(real, (double)md.duration / md.scale);
	}
	if (real <= 0 || (double)mv.duration / mv.scale <= real * 1.5 + 2) return FALSE; /* consistent: leave it alone */
	guint64 longest = 0;
	for (from = 0; child(b, &from, len, "trak", &ts, &te); ) {
		gsize f2 = ts, ms, me, f3, hs, he, es, ee, ls, le; Times md, tk; gboolean have_tk, have_md = FALSE;
		f2 = ts; have_tk = child(b, &f2, te, "tkhd", &hs, &he) && times(b, hs, he, TRUE, &tk);
		f2 = ts; if (child(b, &f2, te, "mdia", &ms, &me)) { f3 = ms; have_md = child(b, &f3, me, "mdhd", &hs, &he) && times(b, hs, he, FALSE, &md) && md.scale; }
		guint64 shown = have_md ? md.duration * mv.scale / md.scale : 0;
		f2 = ts;
		if (child(b, &f2, te, "edts", &es, &ee) && (f3 = es, child(b, &f3, ee, "elst", &ls, &le)) && ls + 8 <= le) {
			gboolean wide = b[ls] == 1; gsize esz = wide ? 20 : 12; guint32 n = r32(b + ls + 4); guint8 *ent = b + ls + 8;
			if ((gsize)n * esz <= le - ls - 8 && n) {
				guint64 d0 = wide ? r64(ent) : r32(ent); gint64 m0 = wide ? (gint64)r64(ent + 8) : (gint32)r32(ent + 4);
				if (m0 == -1 && (double)d0 / mv.scale > real + 2) { /* the bogus gap in front */
					if (n > 1) { memmove(ent, ent + esz, (gsize)(n - 1) * esz); n--; GST_WRITE_UINT32_BE(b + ls + 4, n); }
					else { if (wide) { GST_WRITE_UINT64_BE(ent, shown); GST_WRITE_UINT64_BE(ent + 8, 0); } else { GST_WRITE_UINT32_BE(ent, (guint32)shown); GST_WRITE_UINT32_BE(ent + 4, 0); } }
				}
				guint64 sum = 0; for (guint32 i = 0; i < n; i++) sum += wide ? r64(ent + i * esz) : r32(ent + i * esz);
				if (sum) shown = sum;
			}
		}
		if (have_tk && tk.duration > shown && shown) set_duration(&tk, shown);
		longest = MAX(longest, shown);
	}
	if (!longest) return FALSE;
	set_duration(&mv, longest);
	return TRUE;
}

GpMp4 *gp_mp4_open(const char *path) {
	int fd = open(path, O_RDONLY | O_CLOEXEC); if (fd < 0) return NULL;
	struct stat st; if (fstat(fd, &st) || st.st_size < 16) { close(fd); return NULL; }
	gint64 p = 0, moov = -1; guint64 msz = 0;
	for (int i = 0; i < 64 && p + 8 <= st.st_size; i++) { /* the top-level boxes */
		guint8 h[16]; if (pread(fd, h, 16, p) < 8) break;
		guint64 sz = r32(h); if (sz == 1) sz = r64(h + 8); else if (sz == 0) sz = st.st_size - p;
		if (sz < 8 || (gint64)sz > st.st_size - p) break;
		if (!memcmp(h + 4, "moov", 4)) { moov = p + (r32(h) == 1 ? 16 : 8); msz = sz - (r32(h) == 1 ? 16 : 8); break; }
		p += sz;
	}
	if (moov < 0 || !msz || msz > 32u << 20) { close(fd); return NULL; }
	guint8 *b = g_malloc(msz);
	if (pread(fd, b, msz, moov) != (gssize)msz || !repair(b, msz)) { g_free(b); close(fd); return NULL; }
	GpMp4 *m = g_new0(GpMp4, 1); m->fd = fd; m->size = st.st_size; m->moov_off = moov; m->moov = b; m->moov_len = msz;
	return m;
}
void gp_mp4_free(GpMp4 *m) { if (!m) return; close(m->fd); g_free(m->moov); g_free(m); }

static void need_data(GstAppSrc *src, guint want, gpointer d) {
	GpMp4 *m = d;
	if (m->pos >= m->size) { gst_app_src_end_of_stream(src); return; }
	gsize n = MIN((gint64)CLAMP(want, 4096, 1 << 20), m->size - m->pos);
	GstBuffer *buf = gst_buffer_new_allocate(NULL, n, NULL); GstMapInfo map;
	if (!buf || !gst_buffer_map(buf, &map, GST_MAP_WRITE)) { if (buf) gst_buffer_unref(buf); gst_app_src_end_of_stream(src); return; }
	gssize got = pread(m->fd, map.data, n, m->pos); if (got < 0) got = 0;
	gint64 a = MAX(m->pos, m->moov_off), z = MIN(m->pos + got, m->moov_off + (gint64)m->moov_len);
	if (a < z) memcpy(map.data + (a - m->pos), m->moov + (a - m->moov_off), z - a);
	gst_buffer_unmap(buf, &map);
	if (got <= 0) { gst_buffer_unref(buf); gst_app_src_end_of_stream(src); return; }
	gst_buffer_set_size(buf, got); GST_BUFFER_OFFSET(buf) = m->pos; m->pos += got; GST_BUFFER_OFFSET_END(buf) = m->pos;
	gst_app_src_push_buffer(src, buf);
}
static gboolean seek_data(GstAppSrc *src, guint64 off, gpointer d) { GpMp4 *m = d; m->pos = MIN((gint64)off, m->size); return TRUE; }
void gp_mp4_attach(GpMp4 *m, GstElement *appsrc) {
	g_object_set(appsrc, "stream-type", GST_APP_STREAM_TYPE_RANDOM_ACCESS, "format", GST_FORMAT_BYTES, "size", m->size, NULL);
	g_signal_connect(appsrc, "need-data", G_CALLBACK(need_data), m);
	g_signal_connect(appsrc, "seek-data", G_CALLBACK(seek_data), m);
	g_object_set_data_full(G_OBJECT(appsrc), "gp-mp4", m, (GDestroyNotify)gp_mp4_free);
}
