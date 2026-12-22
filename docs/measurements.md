# Measurements

PinePhone Pro (RK3399, 2x A72 + 4x A53, eMMC), ALT p11, phosh, GTK 4.20.3, libadwaita 1.8.3, output 720x1440 at scale 1.75.
All times are ms from just before fork/exec (bench/tsrun) to a Wayland commit, unless said otherwise.
"Cold" = the program's own files dropped from the page cache with posix_fadvise (bench/evict); system libraries stay cached.

## The floor: a trivial window

| window | default | gl | cairo | vulkan |
|---|---|---|---|---|
| GtkWindow, one label | 747-874 | 752-759 | 376-381 | fails, falls back (2976) |
| AdwApplicationWindow | 1013-1045 | 1013-1045 | 703-707 | 1174-1190 |

Where the GTK+GL time goes: exec to main 77-88 (dynamic linking), main to activate ~195 (gtk_init 75, settings 80,
portal calls ~45), GL set-up ~200-260 (eglGetPlatformDisplay alone 73: the driver loads LLVM), first paint 130-200.
libadwaita adds ~320 (adw_init: style manager and style sheets). A bare Wayland client commits a frame 9-15 after exec.

So 300 ms to a GTK-drawn grid is not reachable on this phone; the target became "within 20 % of the floor".

## Gallery-PPP (installed in ~/.local, 88 shown items of 13 MP photos and 1080p videos)

| | ms |
|---|---|
| launch snapshot on screen, warm | 7-10 |
| launch snapshot on screen, cold | 11-12 |
| first GTK frame = complete real grid, warm | 756-837 (median 780) |
| the same, cold | 785-792 |
| the same with 5000 pictures in the library | 723 |
| resident: activation to frame | 21-31 (the forwarding process itself lives 38-46) |
| resident: open a given file, to thumbnail / sharp | 36 / 196 |
| tap to picture at thumbnail quality | 34-36 (first tap after start 103) |
| tap to sharp (13 MP JPEG decoded to screen size) | 217-226 (first 346) |
| adw_init, deferred until after the grid is drawn | 307-330 |

An earlier build measured 705-735 warm; the last 50 ms were lost somewhere in later work and not found again.

Stages of a warm start: snapshot 10, core library loaded 105, gtk_init done 140-160, window built 520-560
(pages of the grid are composed on worker threads meanwhile), first frame 760-780.

What each idea bought (warm, to full grid): first version 1186; lazy dlopen instead of -z now 250 -> 100;
plain GApplication registered after the first frame, not GtkApplication ~120; GDK_DEBUG=no-portals during init 45;
empty GTK theme plus own CSS 65; libadwaita after the first frame ~320; GStreamer on first use.
Tried and dropped, no gain: a warm-up thread for EGL and the bus (two big cores, loader lock), a libGLX shim for
libepoxy, GDK_DISABLE=dmabuf, gl-api selection, raw RGB thumbnails instead of JPEG (page cache cost exceeds decode).

## Other galleries, same ruler

| | first frame | content |
|---|---|---|
| Loupe 48.1, no file | 5447-5518 | - |
| Loupe 48.1, one 13 MP JPEG | 5623-5877 (cold 5741-5823) | picture at ~6500 |
| Fotema (flatpak) | 5590-6622, first run 11713 | grid on screen by 7 s, still loading at 10 s |

## Scrolling, 5000 generated 1024x768 pictures (8 s runs, frame-clock intervals)

Import: 35 s (7 ms a picture). Idle heap with this library: 37-46 MB.

| density | speed, device px/s | avg ms | p95 | p99 | max | frames over 20 ms | frames with a placeholder |
|---|---|---|---|---|---|---|---|
| middle | 1500 | 16.95 | 17.5 | 31.3 | 66.7 | 7 of 473 | 0 |
| middle | 5000 | 16.71 | 16.7 | 17.9 | 32.6 | 1 of 479 | 0 |
| middle | 15000 | 16.70 | 16.8 | 17.5 | 34.1 | 1 of 480 | 0 |
| large | 1500 | 16.99 | 17.2 | 31.1 | 83.3 | 8 of 472 | 0 |
| large | 5000 | 16.69 | 17.0 | 18.0 | 31.3 | 2 of 480 | 0 |
| large | 15000 | 16.98 | 18.4 | 33.0 | 48.0 | 10 of 472 | 20 |
| small | 1500 | 16.93 | 17.3 | 30.0 | 81.5 | 12 of 474 | 0 |
| small | 5000 | 16.86 | 17.4 | 20.0 | 33.5 | 3 of 303 | 0 |
| small | 15000 (21 screens a second) | 16.81 | 16.8 | 17.7 | 32.9 | 1 of 102 | 90 of 101 |

Placeholders are tiles in the picture's average colour, never blank.

## Resident process

Hidden after use: RSS 153 MB, PSS 87 MB, anonymous 52 MB; 0 CPU ticks in 30 s. Nothing is released on hiding yet.

## Library

First scan of 103 real files (13 MP photos, 1080p videos): 6.75 s. Films whose index begins hours late (a recorder that
mixed two clocks) are dropped by GStreamer's qtdemux; `src/mp4fix.c` corrects the index in memory, the file is not touched.