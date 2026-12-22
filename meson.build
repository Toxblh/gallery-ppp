project('gallery-ppp', 'c', version: '0.1', default_options: ['c_std=gnu11', 'buildtype=release', 'warning_level=1', 'b_lto=true'])

cc = meson.get_compiler('c')
gtk = dependency('gtk4', version: '>= 4.14')
adw = dependency('libadwaita-1', version: '>= 1.6')
gst = dependency('gstreamer-1.0')
gstapp = dependency('gstreamer-app-1.0')
turbojpeg = dependency('libturbojpeg')
wl = dependency('wayland-client')
threads = dependency('threads')
m = cc.find_library('m')
dl = cc.find_library('dl', required: false)

# Wayland protocol code for the launch snapshot (the XML files are vendored: no wayland-protocols needed)
scanner = find_program('wayland-scanner')
proto_src = []
foreach p : ['xdg-shell', 'viewporter', 'fractional-scale-v1']
  proto_src += custom_target(p + '-h', input: 'protocol' / p + '.xml', output: p + '-client.h', command: [scanner, 'client-header', '@INPUT@', '@OUTPUT@'])
  proto_src += custom_target(p + '-c', input: 'protocol' / p + '.xml', output: p + '.c', command: [scanner, 'private-code', '@INPUT@', '@OUTPUT@'])
endforeach

libdir = get_option('prefix') / get_option('libdir') / 'gallery-ppp'

# the executable: libc + libwayland-client only, so it is running a few ms after exec
executable('gallery-ppp', 'src/main.c', 'src/splash.c', proto_src,
  dependencies: [wl, threads, dl], link_args: ['-Wl,--as-needed', '-Wl,-O1'], install: true,
  c_args: ['-DCORE_DIR="' + get_option('prefix') / get_option('libdir') / 'gallery-ppp' + '"'])

# everything else, loaded after the snapshot is on screen
shared_library('gallery-ppp-core',
  'src/app.c', 'src/grid.c', 'src/viewer.c', 'src/lib.c', 'src/img.c', 'src/exif.c', 'src/mp4fix.c',
  dependencies: [gtk, adw, gst, gstapp, turbojpeg, threads, m, dl],
  c_args: ['-DG_LOG_DOMAIN="gallery-ppp"', '-O2'], link_args: ['-Wl,--as-needed', '-Wl,-O1'],
  install: true, install_dir: libdir)

# an absolute Exec: the shell's PATH may lack the prefix (~/.local/bin), and it then hides the entry
configure_file(input: 'data/ru.toxblh.GalleryPPP.desktop.in', output: 'ru.toxblh.GalleryPPP.desktop',
  configuration: {'bindir': get_option('prefix') / get_option('bindir')}, install_dir: get_option('datadir') / 'applications')
install_data('data/ru.toxblh.GalleryPPP.svg', install_dir: get_option('datadir') / 'icons/hicolor/scalable/apps')
configure_file(input: 'data/ru.toxblh.GalleryPPP.service.in', output: 'ru.toxblh.GalleryPPP.service',
  configuration: {'bindir': get_option('prefix') / get_option('bindir')}, install_dir: get_option('datadir') / 'dbus-1/services')
