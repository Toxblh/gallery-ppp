/* splash.h: the launch snapshot, shown with bare Wayland before GTK is even loaded */
#pragma once
#include <stdint.h>

#define SNAP_MAGIC 0x31504e53u /* "SNP1" */
#define SNAP_DATA_OFFSET 4096
typedef struct {
	uint32_t magic;
	uint32_t width, height, stride; /* device pixels, XRGB8888 */
	uint32_t logical_w, logical_h;  /* the toplevel size it was rendered for */
	uint32_t scale120;              /* wp_fractional_scale value (scale * 120) */
	uint32_t reserved;
} SnapHeader;

/* starts a thread that maps a toplevel showing DIR/snap-<width>x<height> for the size the compositor gives; 0 if started */
int splash_start(const char *dir, const char *app_id, const char *title, double t0_ms);
/* 1 once the snapshot frame was committed */
int splash_shown(void);
/* unmap and disconnect (call when the real window has drawn); safe if never started */
void splash_finish(void);
