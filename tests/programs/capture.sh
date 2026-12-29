#!/bin/bash
# Outputs that go away while a view captures them and starts again when it is stopped. $QS: the program
[ -n "$QS_PRIVATE_SWAY" ] && [ "$XDG_RUNTIME_DIR" = "$QS_PRIVATE_SWAY" ] && [ -S "$QS_PRIVATE_SWAY/$WAYLAND_DISPLAY" ] || { echo "private compositor only"; exit 9; }
export QS_NO_RELOAD_POPUP=1 ASAN_OPTIONS=$ASAN_OPTIONS:hard_rss_limit_mb=2000
C=$XDG_CONFIG_HOME/quickshell/capture; OUT=$HOME/capture.out; n=0; bad=0
mkdir -p "$C"
ok() { n=$((n + 1)); if [ "$2" = "$3" ]; then echo "ok   $1"; else bad=$((bad + 1)); echo "FAIL $1: got '$2', want '$3'"; fi; }
ipc() { timeout -s KILL 2 "$QS" ipc -c capture call t "$@" 2>&1; }
becomes() { for _ in $(seq 30); do kill -0 $P 2> /dev/null || break; [ "$(ipc state)" = "$2" ] && break; sleep 0.1; done; ok "$1" "$(ipc state)" "$2"; }
ticks() { awk '{ print $14 + $15 }' "/proc/$P/stat"; }
cat > "$C/shell.qml" <<'Q'
import QtQuick
import Quickshell
import Quickshell.Io
import Quickshell.Wayland
PanelWindow {
	id: root
	property int stops
	screen: Quickshell.screens.find(s => s.name == "HEADLESS-1")
	anchors { bottom: true; left: true; right: true }
	implicitHeight: 100
	IpcHandler {
		target: "t"
		function state(): string { return Quickshell.screens.length + " " + view.hasContent }
		function stopped(): int { return root.stops }
		function show(name: string): void { view.captureSource = Quickshell.screens.find(s => s.name == name) }
	}
	ScreencopyView {
		id: view
		anchors.fill: parent
		live: true
		onStopped: { root.stops++; const s = captureSource; captureSource = null; captureSource = s }
	}
}
Q
swaymsg -q create_output
"$QS" -c capture > "$OUT" 2>&1 & P=$!
becomes "two screens" "2 false"
for k in 2 3; do
	ipc show HEADLESS-$k > /dev/null; becomes "HEADLESS-$k is captured" "2 true"
	swaymsg -q output HEADLESS-$k unplug
	becomes "HEADLESS-$k is gone" "1 false"
	# The compositor may end the capture before it takes the output back, so the second start can be stopped as well.
	k2=$(ipc stopped); ok "HEADLESS-$k: stopped, and not over and over" "$([ "${k2:-0}" -gt 0 ] 2> /dev/null && [ "$k2" -le 6 ] && echo yes || echo "$k2")" yes
	t=$(ticks); sleep 1; t=$(($(ticks) - t)); ok "HEADLESS-$k: quiet" "$([ $t -lt 30 ] && echo yes || echo "$t ticks")" yes
	swaymsg -q create_output; becomes "another one" "2 false"
done
ipc show HEADLESS-1 > /dev/null; becomes "the first is captured" "2 true"
kill -0 $P 2> /dev/null && timeout -s KILL 5 "$QS" kill -c capture > /dev/null || kill -9 $P; for _ in $(seq 50); do kill -0 $P 2> /dev/null || break; sleep 0.1; done; kill -9 $P 2> /dev/null; wait $P; ok "exit code" $? 0
ok "sanitizers and protocol errors" "$(grep -c 'AddressSanitizer\|LeakSanitizer\|runtime error\|rotocol error' "$OUT")" 0
[ $bad = 0 ] || cut -c1-200 "$OUT" | tail -15 | sed 's/^/  | /'
echo "capture: $n checks, $bad failed"; [ $bad = 0 ]
