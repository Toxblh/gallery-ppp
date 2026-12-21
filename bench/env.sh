# source on the phone: the session environment for anything that draws
export XDG_RUNTIME_DIR=/run/user/$(id -u) WAYLAND_DISPLAY=wayland-0 DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/$(id -u)/bus
B=$HOME/git/gallery-ppp/build; T=$HOME/git/gallery-ppp/bench
act() { gdbus call --session -d ru.toxblh.GalleryPPP -o /ru/toxblh/GalleryPPP -m org.gtk.Actions.Activate test "[<'$*'>]" '{}' >/dev/null; }
shot() { grim -t png -l 1 "/dev/shm/$1.png"; }
temp() { cat /sys/class/thermal/thermal_zone0/temp; }
