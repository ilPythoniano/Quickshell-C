#!/bin/sh
# with-sway-gpu.sh CMD [ARGS...]: with-sway.sh with a compositor that draws on the GPU, so that it accepts dmabufs.
# Prints SKIP and succeeds when there is no usable render node; a compositor that does not start is a failure.
[ $# -gt 0 ] || { echo "usage: $0 command [args...]" >&2; exit 2; }
node=
for n in /dev/dri/renderD*; do [ -z "$node" ] && [ -r "$n" ] && [ -w "$n" ] && node=$n; done
[ -n "$node" ] || { echo "SKIP: no GPU render node"; exit 0; }
conf=$(cd "$(dirname "$0")" && pwd)/sway.conf
dir=$(mktemp -d "${TMPDIR:-/tmp}/qs-sway.XXXXXX") || exit 2
pid=
cleanup() {
	trap - EXIT INT TERM HUP
	if [ -n "$pid" ]; then
		kill "$pid" 2>/dev/null
		n=0
		while kill -0 "$pid" 2>/dev/null && [ $n -lt 40 ]; do sleep 0.05; n=$((n + 1)); done
		kill -9 "$pid" 2>/dev/null
		wait "$pid" 2>/dev/null
	fi
	rm -rf "$dir"
}
trap cleanup EXIT
trap 'cleanup; exit 130' INT TERM HUP

unset WAYLAND_DISPLAY WAYLAND_SOCKET DISPLAY SWAYSOCK I3SOCK HYPRLAND_INSTANCE_SIGNATURE
export XDG_RUNTIME_DIR="$dir"
env -u DBUS_SESSION_BUS_ADDRESS WLR_BACKENDS=headless WLR_LIBINPUT_NO_DEVICES=1 WLR_RENDERER=gles2 WLR_RENDER_DRM_DEVICE="$node" \
	sway -c "$conf" >"${SWAY_LOG:-$dir/sway.log}" 2>&1 &
pid=$!
n=0
while :; do
	for s in "$dir"/wayland-*; do [ -S "$s" ] && WAYLAND_DISPLAY=${s##*/}; done
	for s in "$dir"/sway-ipc.*.sock; do [ -S "$s" ] && SWAYSOCK=$s; done
	[ -n "$WAYLAND_DISPLAY" ] && [ -n "$SWAYSOCK" ] && swaymsg -s "$SWAYSOCK" -t get_outputs 2>/dev/null | grep -q HEADLESS-1 && break
	n=$((n + 1))
	if [ $n -gt 200 ] || ! kill -0 "$pid" 2>/dev/null; then
		echo "with-sway-gpu: sway did not start" >&2
		cat "${SWAY_LOG:-$dir/sway.log}" >&2
		exit 2
	fi
	sleep 0.05
done
export WAYLAND_DISPLAY SWAYSOCK QS_PRIVATE_SWAY="$dir" QS_GPU_SWAY=1
"$@"
exit $?
