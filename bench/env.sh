# source on the phone: the session environment for anything that draws
export XDG_RUNTIME_DIR=/run/user/$(id -u) WAYLAND_DISPLAY=wayland-0 DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/$(id -u)/bus
B=$HOME/git/gallery-ppp/build; T=$HOME/git/gallery-ppp/bench
act() { gdbus call --session -d ru.toxblh.GalleryPPP -o /ru/toxblh/GalleryPPP -m org.gtk.Actions.Activate test "[<'$*'>]" '{}' >/dev/null; }
shot() { grim -t png -l 1 "/dev/shm/$1.png"; }
temp() { cat /sys/class/thermal/thermal_zone0/temp; }
# start the build-tree app in the session, log to /tmp/gppp.log; extra VAR=value arguments become environment
start() { systemctl --user stop gppp 2>/dev/null; e=""; for a in "$@"; do e="$e -E $a"; done; systemd-run --user --quiet --collect -u gppp -E WAYLAND_DISPLAY=wayland-0 -E GPPP_MARK=1 $e sh -c "exec $B/gallery-ppp 2>/tmp/gppp.log"; }
stop() { gdbus call --session -d ru.toxblh.GalleryPPP -o /ru/toxblh/GalleryPPP -m org.gtk.Actions.Activate quit '[]' '{}' >/dev/null 2>&1; sleep 0.3; systemctl --user stop gppp 2>/dev/null; true; }
# real touches in screen pixels (the screen lies in landscape: 1440x720, the panel itself is 720x1440)
tch() { TOUCH_ROT=${TOUCH_ROT:-2} $T/touch ${SCREEN:-1440 720} "$@"; }
