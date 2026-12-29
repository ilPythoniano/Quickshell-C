#!/bin/bash
# private.sh CMD...: runs CMD with a private compositor, session bus and XDG dirs; the system bus is unreachable. GPU=1: a compositor that draws on the GPU.
cd "$(dirname "$0")/.."
[ -n "$IN_PRIV" ] || { export IN_PRIV=1; exec env -u DBUS_SESSION_BUS_ADDRESS -u PIPEWIRE_RUNTIME_DIR -u WAYLAND_DISPLAY -u DISPLAY -u HYPRLAND_INSTANCE_SIGNATURE -u XDG_RUNTIME_DIR DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent/bus dbus-run-session --config-file=tests/bus.conf -- sh tests/with-sway${GPU:+-gpu}.sh bash "$0" "$@"; }
[ -n "$QS_PRIVATE_SWAY" ] || exit 9
export HOME=$XDG_RUNTIME_DIR/home XDG_CONFIG_HOME=$XDG_RUNTIME_DIR/home/.config XDG_CACHE_HOME=$XDG_RUNTIME_DIR/home/.cache XDG_STATE_HOME=$XDG_RUNTIME_DIR/home/.state XDG_DATA_HOME=$XDG_RUNTIME_DIR/home/.share
mkdir -p $HOME; export ASAN_OPTIONS=handle_abort=1 UBSAN_OPTIONS=print_stacktrace=1 LSAN_OPTIONS=suppressions=$PWD/tests/lsan.supp:print_suppressions=0
QS=${QS:-$PWD/build-san/quickshell}; export QS
"$@"
