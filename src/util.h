/* util.h: clocks and timing marks shared by every file */
#pragma once
#include <glib.h>
#include <time.h>
#include <stdio.h>

static inline double gp_now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
extern double gp_t0_ms;      /* process start (before exec when measured from a launcher) */
extern int gp_marks;         /* GPPP_MARK=1: print timing marks to stderr */
#define GP_MARK(name) do { if (gp_marks) fprintf(stderr, "MARK %-14s %7.1f\n", name, gp_now_ms() - gp_t0_ms); } while (0)
/* marks with absolute CLOCK_MONOTONIC ms, for events timed from another process */
#define GP_MARK_ABS(name) do { if (gp_marks) fprintf(stderr, "MARKABS %-14s %.1f\n", name, gp_now_ms()); } while (0)
