# Gallery-PPP

A photo and video gallery for Linux phones (GTK 4 / libadwaita, written in C), built around one goal:
be on screen at once and never make the finger wait. Developed and measured on a PinePhone Pro
(RK3399, Mali-T860 with panfrost, phosh).

<p>
  <img src="docs/screenshots/grid.png" width="190" alt="Grid by date">
  <img src="docs/screenshots/grid-large.png" width="190" alt="Larger tiles">
  <img src="docs/screenshots/viewer.png" width="190" alt="Viewer">
  <img src="docs/screenshots/video.png" width="190" alt="Video">
</p>

<p>
  <img src="docs/screenshots/info.png" width="190" alt="Info sheet">
  <img src="docs/screenshots/select.png" width="190" alt="Selection">
  <img src="docs/screenshots/landscape.png" width="380" alt="Landscape">
</p>

Screenshots from the phone; the pictures in them are [CC0 photos](docs/screenshots/CREDITS.md).

Interface language: Russian. Application id: `ru.toxblh.GalleryPPP`.

## What it does

- Grid by date with three densities (pinch, or the menu), date headers and a scrubber with the month under the finger.
- Viewer: swipe between pictures, pinch and double-tap zoom (full resolution is decoded only when zoomed, in tiles), pull down to close, portrait and landscape.
- Video: hardware decoding where GStreamer has it (v4l2 stateless H.264 on the PinePhone Pro), play/pause, scrubbing, sound, mute.
- Info sheet (EXIF), share (the portal's "open with" chooser; several files go to the clipboard), delete to the trash with undo, multiple selection (long press, then drag), favourites.
- Opens files given on the command line or over D-Bus (`org.freedesktop.Application.Open`).

## Why it is fast

Measured numbers and the experiments behind each decision are in [docs/measurements.md](docs/measurements.md);
the survey of how the big phone galleries behave and work is in [docs/research.md](docs/research.md).

- **Launch snapshot.** The executable links only libc and libwayland-client. A few milliseconds after exec it
  shows the last rendered state of the grid: the snapshot file itself is handed to the compositor as a
  `wl_shm` pool, so nothing is decoded or even copied. GTK is loaded with `dlopen` after that.
- **One index file, one atlas file.** The index (64 bytes per item) loads in under a millisecond; every
  thumbnail is a small JPEG in a single append-only atlas. The picture folders are not touched until the
  grid is drawn; a background scan and directory monitors keep the index current afterwards.
- **Pages, not widgets.** The grid is one custom widget. Worker threads compose "pages" (512 device pixels
  high, the width of the screen) from DCT-scaled thumbnails; a screen is three or four textures drawn 1:1
  on device pixels whatever the density.
- **Thumbnail first.** A tapped picture is drawn from its thumbnail in the next frame, then replaced by a
  screen-sized decode (libjpeg-turbo scaled decoding), neighbours are decoded ahead.
- **Nothing early that can be late.** libadwaita (about 0.3 s to initialise on this phone) is initialised
  after the grid is on screen, GStreamer when the first video is near, the session bus after the first frame.
- **Resident.** Closing the window hides it; the next opening is a map of a live window.

## Build and install

Needs meson, a C compiler and the development files of GTK 4 (>= 4.14), libadwaita (>= 1.6), GStreamer,
libjpeg-turbo and wayland-client; `gtk4paintablesink` (gst-plugins-rs) at run time for video.

    meson setup build --prefix=$HOME/.local
    ninja -C build install

This installs `bin/gallery-ppp`, `lib*/gallery-ppp/libgallery-ppp-core.so`, the desktop file, the icon and a
D-Bus service file. Nothing makes it the default application. To do that yourself:

    xdg-mime default ru.toxblh.GalleryPPP.desktop image/jpeg image/png video/mp4

## Use from other programs

    gallery-ppp /path/to/picture.jpg          # opens that picture (in the running instance if there is one)
    gdbus call --session -d ru.toxblh.GalleryPPP -o /ru/toxblh/GalleryPPP \
        -m org.freedesktop.Application.Open "['file:///path/to/picture.jpg']" '{}'

`gallery-ppp --background` starts it resident without a window (for an autostart entry, if wanted).
"Выйти" in the menu ends the resident process.

## Files

- cache: `~/.cache/gallery-ppp/` (`index`, `atlas`, `snap-WxH`, `state`); safe to delete.
- favourites: `~/.local/share/gallery-ppp/favourites`.
- deleted items go to the freedesktop trash (`~/.local/share/Trash`).

## Environment (testing)

`GPPP_MARK=1` timing marks on stderr; `GPPP_ROOTS=dir1:dir2` other folders than the XDG pictures and videos;
`GPPP_CACHE=dir` another cache (and favourites) folder; `GPPP_NO_SPLASH=1`; `GPPP_NO_RESIDENT=1` quit on close;
`GPPP_NO_AUTOPLAY=1`.

## Known limits

- No "recently deleted" view yet; undo works for the trash of the home partition.
- In the background it keeps about 150 MB (RSS); end it with "Выйти" in the menu.
- A thin green line can show at the top of hardware-decoded video.
- Start-up leans on GTK internals and was only tried with GTK 4.20 and libadwaita 1.8.

Goes well with [Camera-PPP](https://github.com/Toxblh/camera-ppp).

## License

GPL-3.0, see [LICENSE](LICENSE). The files in `protocol/` are from wayland-protocols under their own (MIT) terms.
