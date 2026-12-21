# Gallery research: UX of the best phone galleries and how the fast ones work

Date: 2026-12-21. Every claim carries a source URL. Items marked **unverified** come
from memory or from a secondary summary and must be checked on a device or in source
before they are relied on. Apple's iPhone User Guide pages could not be read in full
(only search excerpts), so several iOS gesture details are thinner than wanted.

---

## Part A - UX

### A1. iOS Photos (iOS 26, falling back to iOS 18)

**Structure**
- iOS 26 restored a tab bar: Library, Collections, plus a separate Search button; iOS 18 had
  merged everything into one scrolling screen. https://techcrunch.com/2025/06/09/after-user-backlash-apple-brings-back-tabs-to-the-photos-app-in-ios-26/
- While scrolling the Library, the tab bar morphs into Years / Months / All switches.
  https://www.macrumors.com/guide/ios-26-photos-app/
- A filter/view button is always visible; its menu has Zoom In, Zoom Out, and toggles to
  exclude screenshots and Shared With You. https://www.macrumors.com/guide/ios-26-photos-app/

**Grid density and pinch**
- Pinch changes density in the All view. In iOS 26 users report that pinching out stops at
  about 5 photos per row and no longer reaches the year overview; Years/Months are reached
  through the switcher instead. https://discussions.apple.com/thread/256234546
- Exact column steps (commonly quoted as 1 / 3 / 5 and denser on older versions): **unverified**.
- Square-crop vs aspect-ratio grid toggle ("Aspect Ratio Grid"): **unverified**.

**Date headers and scrubber**
- Navigation by time is done with the Years / Months / All levels rather than a draggable
  scrubber. https://www.macrumors.com/guide/ios-26-photos-app/
- A floating date/location title overlaid on the top of the grid, no draggable fast-scroll
  handle: **unverified**.

**Viewer**
- Double-tap or pinch out to zoom in, drag to pan, double-tap or pinch closed to zoom out.
  https://support.apple.com/guide/iphone/iph3d267610/ios
- In iOS 18 users reported double-tap zooming only far enough to fill the screen (a change
  from earlier, deeper double-tap zoom). https://discussions.apple.com/thread/255794865
- Drag the photo down to return to the grid (documented for older releases; still present
  in current ones: **unverified**). https://support.apple.com/en-asia/guide/iphone/iph3d267610/13.0/ios
- Swipe left/right between items, thumbnail filmstrip under the photo, shared-element zoom
  from grid cell to full screen: **unverified** (not found in a citable source).
- Maximum zoom factor: **unverified**.

**Video**
- Videos auto-play while scrolling the library; tapping opens full screen without sound.
  https://support.apple.com/guide/iphone/iph3d267610/ios
- Frame-strip scrubber under the video and the "Loop Videos" / "Auto-Play Motion" settings:
  **unverified**.

**Selection, share, delete, favourites, info**
- Tap Select, then drag a finger across thumbnails; starting sideways works better because
  a vertical start scrolls. Dragging can continue beyond the visible screen.
  https://www.popsci.com/diy/select-multiple-photos-ios-android/ and
  https://osxdaily.com/2018/02/08/select-multiple-images-photos-ios-gesture/
- Deleted items stay in Recently Deleted for 30 days. https://support.apple.com/124460
- Info: tap the info button or swipe up on the full-screen photo; shows people, a caption
  field and saved metadata. https://support.apple.com/guide/iphone/iph3d267610/ios
- EXIF line (camera, lens, megapixels, resolution, size, ISO, focal length, EV, f-number,
  shutter) plus a map: **unverified**.
- Heart button for favourites, share sheet button in the viewer toolbar: **unverified**.

### A2. Google Photos (Android / Pixel)

**Grid density and pinch**
- Three named layouts: Comfortable, Day, Month; since v7.14 they sit at the top of a
  settings page together with "Stack similar photos" and per-app content filters.
  https://9to5google.com/2025/02/04/google-photos-grid-customizations/
- Pinch moves between the levels, down to a month-level view. https://www.popsci.com/diy/select-multiple-photos-ios-android/
- Column counts per level and whether Comfortable is a justified (aspect-preserving) layout
  on phones: **unverified**.
- On screens wider than 600dp density is reduced and grid resizing is dynamic.
  https://developer.android.com/stories/apps/google-photos

**Date headers and scrubber**
- Holding the scroll bar jumps by year; a month label used to be shown beside the handle.
  A separate floating date pill appears at the top while scrolling and fades out. The month
  label was reported missing in 2026 builds. https://www.androidauthority.com/google-photos-dates-home-screen-grid-how-get-back-3702931/
- Android's system photo picker gained the same pattern: a handle that appears on scroll
  and is dragged to jump to a month. https://www.androidauthority.com/android-photo-picker-date-scrubber-voice-search-3607570
- At month level each month header has a circle that selects the whole month.
  https://www.popsci.com/diy/select-multiple-photos-ios-android/

**Viewer and video**
- Video: double-tap zooms on the tapped spot, second double-tap zooms out, pinch zooms
  freely (added 2021). https://9to5google.com/2021/02/08/google-photos-pinch-to-zoom-video/
- Swipe down to close, swipe up for the info sheet (date, file name, megapixels,
  resolution, size, camera, aperture, shutter, focal length, ISO, map): **unverified**.
- Seek bar with thumbnail preview, mute button, autoplay on open: **unverified**.

**Selection, delete, favourites**
- Long-press a thumbnail until the check mark appears, keep the finger down and drag to
  extend the selection. https://www.popsci.com/diy/select-multiple-photos-ios-android/
- Trash retention is now 30 days for backed-up items too (was 60); the change took effect
  around 2026-09-04. https://support.google.com/photos/answer/6128858?hl=en and
  https://9to5google.com/2026/09/08/google-photos-trash-bin-now-deletes-media-after-30-days-down-from-60-days/
- A full trash forces "Delete permanently". https://support.google.com/photos/answer/6128858?hl=en
- Star button for favourites in the viewer: **unverified**.

### A3. Samsung Gallery (One UI 7 / 8)

- Tabs: Pictures, Albums, Collections (Stories live there). https://www.samsung.com/us/support/answer/ANS10002535/
- Pinch in/out on the Pictures tab changes thumbnail size through several steps.
  https://www.samsung.com/ca/support/mobile-devices/galaxy-phone-use-the-gallery-app/ and
  https://android.gadgethacks.com/how-to/its-super-easy-get-full-size-thumbnails-samsungs-gallery-app-0215286
- Column counts per step and a month/year overview at the smallest step: **unverified**.
- Selection: touch and hold a thumbnail, then tap others; "All" selects everything.
  https://www.samsung.com/us/support/answer/ANS10002535/ - drag-to-extend: **unverified**.
- Trash keeps items 30 days; restore and delete from Menu > Trash.
  https://www.samsung.com/ca/support/mobile-devices/use-the-trash-feature-of-the-gallery-app-on-your-samsung-galaxy-device/
- Details: More options > Details; in One UI 7 edit suggestions (Remaster, Erase Shadows
  ...) are shown inside the photo details. https://www.samsung.com/us/support/answer/ANS10002535/ and
  https://www.samsung.com/ae/support/mobile-devices/where-did-the-suggestion-function-go-in-one-ui-7s-gallery/
  Swipe up to open details: **unverified**.
- Video: One UI 7 by default hands playback to the separate Video Player; turning off
  "Open in Video Player" restores inline playback with the play-time display.
  https://www.samsung.com/ae/support/mobile-devices/why-is-the-video-play-time-missing-and-the-video-player-button-appearing-in-one-ui-7s-gallery/
- Favourite and Share buttons in the bottom bar of the viewer. https://www.samsung.com/us/support/answer/ANS10002535/
- One UI 7 moved search to the bottom, which users disliked. https://eu.community.samsung.com/t5/galaxy-a-series/i-hate-the-changes-by-the-ui-7-update-especially-to-the-gallery/td-p/12877591
- No engineering write-up about Samsung Gallery internals was found.

### A4. Comparison

| Feature | iOS Photos 26 | Google Photos | Samsung Gallery |
|---|---|---|---|
| Density control | pinch + Zoom In/Out menu; Years/Months/All | pinch; Comfortable/Day/Month | pinch, several steps |
| Densest pinch level | ~5 per row (user reports) | month view | unverified |
| Fast scrubber | none; level switcher | drag handle + year/month label, floating date pill | unverified |
| Drag select | Select, then drag | long-press, then drag | long-press + taps (drag unverified) |
| Select whole group | - | circle on month header | "All" |
| Double-tap zoom | yes (fill-screen in 18) | yes, at tap point | unverified |
| Close viewer | drag down | swipe down (unverified) | unverified |
| Info | info button or swipe up | swipe up (unverified) | More options > Details |
| Video in grid | auto-plays muted | unverified | opens Video Player by default |
| Trash | 30 days | 30 days (60 until 2026-09) | 30 days |

Sources: rows repeat the per-app sections above.

### A5. What to copy for v1

1. One timeline grid, newest at the bottom or top (pick one), square cells, 3 pinch levels
   (for a 720 px wide screen: 3, 5 and a month overview of about 9-10 columns).
   Basis: iOS 5-per-row limit and Google's Comfortable/Day/Month.
2. Day headers at normal density, month headers at the dense level; a header tap-target
   that selects the whole group (Google month circle).
3. Google-style scrubber: handle appears on scroll, dragging shows a "Month Year" bubble.
   It is the only one of the three with a real random-access control.
4. Long-press then drag to select, continuing past the screen edge (Google); no separate
   Select mode needed.
5. Viewer: shared-element zoom from the cell, horizontal swipe, drag down to dismiss with
   the image shrinking back to its cell, double-tap toggles fit and a deeper zoom centred
   on the tap point, pinch to a hard cap.
6. Info sheet by swipe up: date, file name, resolution, megapixels, size, camera, lens,
   f-number, shutter, ISO, focal length, map if GPS.
7. Trash with 30-day retention (all three converged on 30 days). Favourite toggle. Share.
8. Video: inline player in the viewer, muted autoplay, tap for sound, seek bar; do not
   delegate to another app (Samsung's One UI 7 choice drew complaints).

---

## Part B - How the fast ones work

### B1. Google Photos web grid (the only detailed first-party write-up)

Primary post: https://medium.com/google-design/google-photos-45b714dfbed1 (returns 403 to
automated fetch; details below are from mirrors
https://forbsite.blogspot.com/2025/06/google-photos.html and
https://steemit.com/art/@whatspal/buildingthegooglephotoswebui-sinr80fhdv).
- First payload is only section names and photo counts; per-photo metadata is fetched for
  visible sections and split into day segments.
- Section heights are estimated from the count and an average aspect ratio, so the whole
  scroll range exists immediately and scrubbing can jump anywhere; when the real layout
  differs the following sections are shifted.
- Justified layout ("FlexLayout") is a line-breaking search with a target row height of
  about 180 px and a badness score: about 10 ms for 1,000 photos, 50 ms for 10,000; in
  practice only a few hundred photos are laid out at once (2-3 ms).
- Never more than about 50 photo elements exist; everything off-screen is removed.
- Frame budget: 16 ms, of which about 10 ms is available to the app.
- Two-stage images: a placeholder of about 889 bytes versus about 71 KB for the real
  thumbnail; placeholders are preloaded up to five screens ahead in the scroll direction,
  drawn pixelated (no blur), and replaced with a 100 ms opacity fade.
- Opening a photo scales the already-loaded thumbnail to full screen at once and fades the
  full image in later.
- Unloaded sections show a cheap repeating texture shaped like photo rows.
- Dominant-colour placeholders are not described in the mirrors: **unverified**.

### B2. iOS

- `PHImageRequestOptionsDeliveryMode.opportunistic` calls the result handler more than
  once: a degraded image first, then the high-quality one.
  https://developer.apple.com/documentation/photos/phimagerequestoptionsdeliverymode/opportunistic
  (page body not readable by the fetcher; behaviour stated from memory: **unverified**).
- `PHCachingImageManager` preheats thumbnails for assets about to scroll into view and
  drops those that left. https://developer.apple.com/documentation/photos/phcachingimagemanager
  (same caveat: **unverified**).
- The library keeps thumbnails in `.ithmb` files under `PhotoData/Thumbnails`, next to
  `Photos.sqlite`; the thumbnails survive deletion of the original for a while.
  https://www.msab.com/guides-whitepapers/forensic-dive-into-ios-photos-sqlite-database and
  https://www.packtpub.com/en-my/product/mobile-forensics-cookbook-9781785282058/chapter/ios-forensics-9/section/thumbnail-analysis-with-ithmb-converter-ch09lvl1sec67
- That `.ithmb` tables are fixed-size uncompressed slots indexed by a row number (so a
  cell is one mmap offset, no decode): **unverified**; no primary description found.

### B3. Android

- `ContentResolver.loadThumbnail(uri, size, signal)` (API 29) asks the provider for a
  thumbnail near the requested size and defensively resizes the result.
  https://developer.android.com/reference/android/content/ContentResolver
- Glide hardware bitmaps keep pixels only in graphics memory: half the memory and no
  texture upload at draw time, which is what causes jank. Opt-in, recommended on API 28+.
  https://bumptech.github.io/glide/doc/hardwarebitmaps.html
- Glide v3 defaulted to RGB_565 (2 bytes per pixel); v4 defaults to ARGB_8888 and
  `PREFER_RGB_565` is only a preference. https://bumptech.github.io/glide/javadocs/latest/com/bumptech/glide/load/DecodeFormat.html
- Fossify Gallery is Kotlin; its image-loading library (Glide): **unverified**.
  https://github.com/FossifyOrg/Gallery
- Aves is Flutter and scans the collection in a foreground service; no performance notes
  published. https://github.com/deckerst/aves

### B4. Linux desktop

- Freedesktop thumbnail spec: `$XDG_CACHE_HOME/thumbnails/{normal,large,x-large,xx-large}`
  = 128 / 256 / 512 / 1024 px, plus `fail/`; smaller sizes are made by downscaling the
  128 px one. https://specifications.freedesktop.org/thumbnail/latest/directory.html
  Files are PNG named by the MD5 of the URI (history: https://specifications.freedesktop.org/thumbnail/latest/).
  One PNG decode per cell is the cost of using this cache directly.
- Fotema (Rust; GTK4/relm4 and sqlite: **unverified**) generates 64 / 128 / 256 / 512 px
  thumbnails in the XDG format but deliberately stores them outside `~/.cache/thumbnails`
  because desktops purge that directory aggressively and regeneration is expensive.
  https://github.com/blissd/fotema/blob/main/THUMBNAILS.md
- glycin (Loupe's loader) decodes in a bwrap sandbox process per loader; the author states
  exec latency is negligible but creating a sandbox is the costly part, so sandboxes are
  reused; no timings published. https://blogs.gnome.org/sophieh/2025/06/13/making-gnomes-gdkpixbuf-image-loading-safer/
  GTK's own docs point to glycin for untrusted images. https://docs.gtk.org/gdk4/class.Texture.html

### B5. Decoding

- libjpeg-turbo IDCT scaling supports 1/8, 1/4, 3/8, 1/2 ... 2/1 on decode.
  https://chromium.googlesource.com/chromium/deps/libjpeg_turbo/+show/refs/heads/main/README.md
- Measured on a 4992x4272 JPEG (decode + Lanczos to target, versus full decode + Lanczos):
  1/2 = 1.78x, 1/4 = 2.04x, 1/8 = 2.38x faster; peak memory 3.3x / 9.9x / 20.5x lower
  (84 MB down to 4 MB at 1/8). Not gamma-aware; images whose size is not a whole number of
  MCUs can show edge bleed. https://bugzilla.mozilla.org/show_bug.cgi?id=2033250
  The gain is bounded because entropy (Huffman) decoding is not skipped.
- EXIF thumbnails live in the APP1 segment, capped at about 64 KB.
  https://exiftool.org/forum/index.php?msg=16208 - typical size 160x120: **unverified**.
  At 720 px width a 5-column cell is 144 px, so 160x120 is enough for dense levels and as a
  first frame, not for a 3-column (240 px) cell.

### B6. GTK4 / GSK

- Renderers: `ngl` and `vulkan` are one code base needing GL 3.3+ / GLES 3.0+; the old
  `gl` renderer has simpler shaders and "makes fewer demands on the GPU" for old hardware.
  https://blog.gtk.org/2024/01/28/new-renderers-for-gtk/
- Since GTK 4.16 the default on Wayland is Vulkan; `GSK_RENDERER` overrides it.
  https://download.gnome.org/sources/gtk/4.16/gtk-4.16.0.news
- Mali-T860 under Panfrost: GLES 3.1, no Vulkan (PanVK targets Bifrost and later).
  https://docs.mesa3d.org/drivers/panfrost.html - so GTK must fail the Vulkan probe and
  fall back on every start. The cost of that probe on this device: **unverified, measure**.
- Known cases of Vulkan init costing startup time: 1-3 s when it wakes a discrete GPU
  (https://archive.lists.launchpad.net/debcrafters-packages/msg08778.html); a terminal
  project pinned `GSK_RENDERER=ngl` for this reason
  (https://git.uoc.run.place/Applied-Software/ghostty/commit/f6c5ad292f4556d54a82f46c3170a7014b9a6d0e);
  an ARM board saw ~10 s in `gtk_window_present` with `gl` and none with `cairo`
  (https://discourse.gnome.org/t/gtk4-gtk-window-present-takes-seconds-on-i-mx8mp-with-gpu-gl-renderer/38645).
- `GdkTexture` is immutable; subclasses are Memory, GL and Dmabuf only.
  https://docs.gtk.org/gdk4/class.Texture.html
- `GdkMemoryFormat` has 8-bit RGB/RGBA variants, 16-bit and float formats, grey/alpha and
  (4.20) YUV, but **no RGB565 and no ETC2/ASTC/BCn**. Confirmed: compressed textures cannot
  be handed to GTK through `GdkTexture`. https://docs.gtk.org/gdk4/enum.MemoryFormat.html
  The only route would be an own GL texture wrapped by `GdkGLTextureBuilder` (**unverified**
  whether GSK samples a compressed GL texture correctly).
- Panfrost supports ETC and ASTC families in principle, hardware permitting; a query tool
  was tested on T860. https://docs.mesa3d.org/drivers/panfrost/texcomp.html
- The old GL renderer packs only small items (glyphs, icons) into 512x512 atlases; larger
  textures are standalone. https://codebrowser.dev/gtk/gtk/gsk/gl/gskgltexturelibrary.c.html
  So each thumbnail is its own GPU texture and its own draw; atlas behaviour of the new
  renderer for 128-256 px images: **unverified**.
- When a `GdkMemoryTexture` is uploaded and how long it is cached: **unverified**; GTK 4.16
  added CPU-side mipmapping and a thread pool for colour conversion.
  https://download.gnome.org/sources/gtk/4.16/gtk-4.16.0.news
- `GtkGridView` recycles a limited set of row widgets and scales to very large models;
  `max-columns` controls how many it creates. Section headers for GridView are documented
  as new in 4.26 (ListView had them earlier). https://docs.gtk.org/gtk4/section-list-widget.html
  It has no pinch-density animation, no shared-element hooks and no justified rows, so a
  custom widget drawing textures in `snapshot()` is the fit for the Google-style design.

### B7. Instant reopen

- `--gapplication-service` puts a GApplication in service mode: it claims its bus name and
  waits (up to 10 s with use count zero) for an activation; the D-Bus service file should
  start it with that single argument. `g_application_hold()` or
  `set_inactivity_timeout()` keeps it alive. https://docs.gtk.org/gio/method.Application.run.html
- A second launch only signals the primary instance and returns at once.
  https://docs.gtk.org/gio/class.Application.html

### B8. Design implications for our app

1. Own the thumbnail store; do not depend on `~/.cache/thumbnails` (PNG decode per cell,
   purged by the desktop). Fotema made the same call.
2. Two tiers, as Google and iOS do:
   - a "micro" table of tiny uncompressed thumbnails in one mmap-able file, fixed-size
     slots (for example 32x32 or 48x48 `R8G8B8`), so the first frame needs no decoding at
     all, only `GBytes` slices of the mapping;
   - a cell-size tier (about 256 px JPEG, quality ~80) in a packed file or sqlite blob,
     decoded on a worker pool and faded in over ~100 ms.
3. Use `GDK_MEMORY_R8G8B8` for the raw tier: RGB565 and compressed GPU formats are not
   available through GdkTexture. 3 bytes per pixel instead of 4 is the saving on offer.
4. Generate thumbnails with libjpeg-turbo IDCT scaling (pick the largest of 1/8, 1/4, 1/2
   that still exceeds the target, then filter down). Expect about 2.4x, not 8x; the larger
   win is 20x lower peak memory, which matters on a 4 GB phone.
5. Use the EXIF thumbnail as an immediate stand-in for files not yet indexed (new photo
   straight from the camera) and for the dense zoom levels.
6. Layout from counts only: keep per-day counts in the index so total height and the
   scrubber exist before any per-photo data is read. Square cells make height exact;
   a justified layout would need the estimate-then-correct scheme.
7. Custom snapshot widget rather than `GtkGridView`: draw only visible cells (tens of
   textures), keep a small LRU of textures, preload several screens in the scroll
   direction, cancel work for cells that scrolled away.
8. Viewer opens by scaling the cell's existing texture to full screen in the same frame,
   then swaps in a screen-size decode, then the full-resolution one on zoom.
9. Pin the renderer at startup (`GSK_RENDERER=ngl`, compare with `gl`) to skip the Vulkan
   probe on Mali-T860; measure cold start with each, including `cairo` as a baseline.
10. Run as a D-Bus activated service with a hold or a long inactivity timeout, mapping the
    micro table once; reopening is then only window presentation.
11. Decode in-process with libjpeg-turbo for the user's own camera files; a glycin-style
    sandbox per decode is too costly for grid thumbnails and is better reserved for
    foreign formats in the full-screen viewer.
12. Trash: move to an app-owned directory with a deletion timestamp, purge after 30 days.

### Open items to verify on hardware

- Vulkan-probe cost and renderer choice on the phone (B6).
- Upload cost of a 256 px `GdkMemoryTexture` under `ngl` on Mali-T860 and whether batching
  many small textures per frame causes hitches.
- Exact column counts and viewer gestures of the three reference apps (A1-A3), ideally
  from screen recordings.
