/* lib.h: the media library: an index file that loads in a millisecond, one atlas file with every
 * thumbnail, a background scanner that brings both up to date, and directory monitors while running.
 * All functions are called from the main thread; change callbacks arrive on the main thread. */
#pragma once
#include <glib.h>

enum { GP_PHOTO = 0, GP_VIDEO = 1 };
enum { GP_FAV = 1, GP_THUMB_FAILED = 2, GP_EXTERNAL = 4 /* opened from outside the library folders: this session only */ };

typedef struct {
	gint64 time;          /* capture time, epoch seconds */
	gint64 mtime;
	guint64 size;
	guint64 thumb_off;    /* JPEG thumbnail in the atlas; thumb_len 0 = none yet */
	guint32 thumb_len;
	guint32 path_off;
	guint32 id;           /* stable while the item lives */
	guint32 duration_ms;
	guint32 color;        /* average colour 0xRRGGBB: the placeholder */
	guint16 width, height;/* upright size of the original, 0 = unknown */
	guint16 tw, th;       /* thumbnail size */
	guint8 kind, orient, flags, pad;
} GpItem;

typedef struct GpLib GpLib;
typedef void (*GpLibChanged)(gpointer user);

GpLib *gp_lib_new(void);
guint gp_lib_count(GpLib *l);
const GpItem *gp_lib_item(GpLib *l, guint i);
const char *gp_lib_path(GpLib *l, guint i);
int gp_lib_atlas_fd(GpLib *l);
guint gp_lib_generation(GpLib *l);             /* bumps on every change */
gboolean gp_lib_change_is_quiet(GpLib *l); /* inside the callback: nothing but the scanning state changed */
void gp_lib_set_changed(GpLib *l, GpLibChanged cb, gpointer user);
void gp_lib_start(GpLib *l);                   /* first scan + monitors */
gboolean gp_lib_busy(GpLib *l);
int gp_lib_find_path(GpLib *l, const char *path);
int gp_lib_find_id(GpLib *l, guint32 id);
int gp_lib_ensure(GpLib *l, const char *path); /* index of the file, adding it at once if unknown; -1 if unusable */
void gp_lib_set_fav(GpLib *l, guint i, gboolean fav);
/* take an item out (after it went to the trash); the copy can be given back to gp_lib_reinsert on undo */
void gp_lib_take(GpLib *l, guint i, GpItem *item, char **path);
void gp_lib_reinsert(GpLib *l, const GpItem *item, const char *path);
void gp_lib_save_now(GpLib *l);
const char *gp_lib_cache_dir(GpLib *l);
/* read a thumbnail's JPEG bytes (thread-safe); returns malloc'ed buffer or NULL */
guint8 *gp_atlas_read(int fd, guint64 off, guint32 len);
gboolean gp_is_media_name(const char *name, int *kind);
