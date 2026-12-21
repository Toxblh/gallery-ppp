/* viewer.h: the single picture / video view: thumbnail at once, screen-sized decode next, full
 * resolution in tiles only when zoomed; swipe, pinch, double tap, pull down to close. */
#pragma once
#include <gtk/gtk.h>
#include "lib.h"
#include "grid.h"

#define GP_TYPE_VIEWER (gp_viewer_get_type())
G_DECLARE_FINAL_TYPE(GpViewer, gp_viewer, GP, VIEWER, GtkWidget)

GtkWidget *gp_viewer_new(GpLib *lib, GpGrid *grid);
void gp_viewer_open(GpViewer *v, guint pos, gboolean animate);
void gp_viewer_close(GpViewer *v, gboolean animate);
gboolean gp_viewer_is_open(GpViewer *v);
int gp_viewer_get_pos(GpViewer *v);       /* position among the grid's shown items, -1 when closed */
int gp_viewer_get_item(GpViewer *v);      /* library index */
void gp_viewer_refresh(GpViewer *v);      /* the library changed */
void gp_viewer_step(GpViewer *v, int dir);
void gp_viewer_trim(GpViewer *v);
void gp_viewer_prewarm_video(void);       /* load GStreamer on a thread */
gboolean gp_viewer_is_video(GpViewer *v);
gboolean gp_viewer_video_playing(GpViewer *v);
double gp_viewer_video_position(GpViewer *v);
double gp_viewer_video_duration(GpViewer *v);
void gp_viewer_video_toggle(GpViewer *v);
void gp_viewer_video_seek(GpViewer *v, double seconds, gboolean final);
void gp_viewer_video_set_muted(GpViewer *v, gboolean muted);
gboolean gp_viewer_video_get_muted(GpViewer *v);
const char *gp_viewer_video_decoder(GpViewer *v);
/* signals: "changed", "closed", "tap", "video-changed", "swipe-up" */
