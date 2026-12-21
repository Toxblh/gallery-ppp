/* grid.h: the photo grid: one custom widget that draws pre-composed page textures (no child widgets),
 * with three densities, pinch between them, date headers, selection and a scrubber. */
#pragma once
#include <gtk/gtk.h>
#include "lib.h"

#define GP_TYPE_GRID (gp_grid_get_type())
G_DECLARE_FINAL_TYPE(GpGrid, gp_grid, GP, GRID, GtkWidget)

GtkWidget *gp_grid_new(GpLib *lib);
/* start composing the first screen before the widget has a size (sizes remembered from the last run) */
void gp_grid_prewarm(GpGrid *g, int logical_w, int logical_h, double scale);
void gp_grid_set_density(GpGrid *g, int density, gboolean animate);
int gp_grid_get_density(GpGrid *g);
void gp_grid_set_dark(GpGrid *g, gboolean dark);
void gp_grid_set_favs_only(GpGrid *g, gboolean only);
gboolean gp_grid_get_favs_only(GpGrid *g);
/* library index <-> position among the shown items */
guint gp_grid_n_shown(GpGrid *g);
int gp_grid_shown_item(GpGrid *g, guint pos);      /* library index */
int gp_grid_pos_of_item(GpGrid *g, guint lib_index);
gboolean gp_grid_tile_rect(GpGrid *g, guint pos, graphene_rect_t *r); /* widget coordinates; FALSE if off screen */
void gp_grid_scroll_to(GpGrid *g, guint pos);
void gp_grid_scroll_top(GpGrid *g);
gboolean gp_grid_pages_ready(GpGrid *g);            /* the same, asked without drawing (window hidden) */
gboolean gp_grid_is_full(GpGrid *g);               /* every visible page is drawn from real thumbnails */
void gp_grid_set_selecting(GpGrid *g, gboolean on);
gboolean gp_grid_get_selecting(GpGrid *g);
GArray *gp_grid_get_selection(GpGrid *g);          /* guint32 ids, caller frees */
guint gp_grid_n_selected(GpGrid *g);
void gp_grid_select_all(GpGrid *g);
void gp_grid_trim(GpGrid *g);                      /* drop caches not needed for the top of the grid */
char *gp_grid_label_at(GpGrid *g, double frac);    /* "декабрь 2026" for the scrubber */
GtkWidget *gp_grid_scrubber_new(GpGrid *g);
/* test hook: scroll through the content at px/s (device pixels) for at most seconds; prints SCROLLTEST */
void gp_grid_test_scroll(GpGrid *g, double px_per_s, double seconds);
/* signals: "activate" (guint pos), "selection-changed", "full" (first time every visible page is real), "density-changed", "content-changed" */
