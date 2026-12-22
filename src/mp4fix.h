/* mp4fix: play MP4 files whose index claims a nonsense length.
 * Some recorders write the video track with an empty edit of many hours in front (a start time that was never
 * rebased) and a movie duration to match. GStreamer's demuxer then drops every track as "shorter than 20 % of
 * the stream" and reports "no playable streams". The file itself is never touched: it is served through an
 * appsrc with the few wrong numbers of the index replaced in memory. */
#pragma once
#include <gst/gst.h>

typedef struct _GpMp4 GpMp4;
GpMp4 *gp_mp4_open(const char *path);            /* NULL: the file needs no help (or is not an MP4 we understand) */
void gp_mp4_attach(GpMp4 *m, GstElement *appsrc); /* takes ownership */
void gp_mp4_free(GpMp4 *m);
