#!/bin/bash
# The reload popup, its pointer handling and its environment switches. $QS: the program, $POINTER: the virtual mouse, PIC=directory keeps the pictures
unset QS_NO_RELOAD_POPUP
C=$XDG_CONFIG_HOME/quickshell/pop; OUT=$HOME/out; PIC=${PIC:-$HOME}; n=0; bad=0; P=
mkdir -p "$C"
ok() { n=$((n + 1)); if [ "$2" = "$3" ]; then echo "ok   $1"; else bad=$((bad + 1)); echo "FAIL $1: got '$2', want '$3'"; fi; }
# sway does not list layer surfaces, so the popup is what is lit above the test bar: "x y w h error|good", nothing without one.
pops() {
	grim -t ppm -g "0,0 1280x690" - | python3 -I -c '
import sys
d = sys.stdin.buffer.read()[-1280 * 690 * 3:]
rows = [(y, d[y * 3840:(y + 1) * 3840]) for y in range(690)]
rows = [(y, r) for y, r in rows if r.strip(b"\0")]
if rows:
    x = min(len(r) - len(r.lstrip(b"\0")) for _, r in rows) // 3
    e = max(len(r.rstrip(b"\0")) for _, r in rows)
    e = (e + 2) // 3
    y, top = rows[0]
    m = (x + e) // 2 * 3
    print(x, y, e - x, rows[-1][0] + 1 - y, "error" if top[m] > top[m + 2] else "good")'
}
count() { pops | wc -l; }
kind() { pops | cut -d" " -f5; }
until_count() { for _ in $(seq "$2"); do [ "$(count)" = "$1" ] && return; sleep 0.1; done; } # COUNT TENTHS
ipc() { "$QS" ipc -c pop call t "$@" 2>&1; }
logged() { grep -c "$1" "$OUT"; }
until_logged() { for _ in $(seq 60); do [ "$(logged "$1")" -ge "$2" ] && return; sleep 0.1; done; }
quiet() { m=0; for _ in $(seq 10); do c=$(count); [ "$c" -gt $m ] && m=$c; sleep 0.1; done; echo $m; } # most popups seen in a second
conf() { # VERSION [HANDLERS] [TAIL]
	cat > "$C/new" <<Q
import QtQuick
import Quickshell
import Quickshell.Io
import Quickshell.Wayland
ShellRoot {
	PersistentProperties { id: keep; reloadableId: "keep"; property int n: 0 }
	PanelWindow {
		WlrLayershell.namespace: "testbar"
		anchors { bottom: true; left: true; right: true }
		implicitHeight: 24
		color: "#204020"
		Text { text: "version $1"; color: "white" }
	}
	Connections { target: Quickshell; $2 }
	IpcHandler { target: "t"; function version(): int { return $1 } function bump(): int { return ++keep.n } function kept(): int { return keep.n } }
}
$3
Q
	mv "$C/new" "$C/shell.qml"
}
start() { "$QS" -c pop > "$OUT" 2>&1 7>&- & P=$!; until_logged "Configuration Loaded" 1; sleep 0.5; }
finish() { # NAME: ends the instance and reads its log
	"$QS" kill -c pop > /dev/null; wait $P; ok "$1: exit code" $? 0
	ok "$1: sanitizers" "$(logged 'AddressSanitizer\|LeakSanitizer\|runtime error')" 0
	ok "$1: warnings" "$(grep -v 'Failed to load' "$OUT" | grep -c 'WARN\|reload popup:')" 0
	[ $bad = 0 ] || sed "s/^/  | /" "$OUT" | cut -c1-200 | tail -${LOG_LINES:-15}
}
mkfifo "$HOME/ptr"; "$POINTER" < "$HOME/ptr" & PT=$!; exec 7> "$HOME/ptr"
move() { echo "move $1 $2" >&7; sleep 0.2; }
click() { echo click >&7; sleep 0.2; }
park() { move 1200 600; }
park

echo "== reload, error, reload"
conf 1; start
ok "first start shows nothing" "$(quiet)" 0
ok "state" "$(ipc bump)" 1
conf 2; until_logged "Configuration Loaded" 2; until_count 1 20
ok "popup after a reload" "$(kind)" good
ok "at the top left" "$(pops | cut -d' ' -f1,2)" "25 25"
sleep 0.3; grim -g "0,0 640x360" $PIC/reloaded.png
ok "new version runs" "$(ipc version)" 2
until_count 0 60; ok "it times out" "$(count)" 0
conf 3 "" "broken {"; until_logged "Failed to load" 1; until_count 1 20
ok "popup after an error" "$(kind)" error
sleep 0.3; grim -g "0,0 940x360" $PIC/failed.png
ok "old version still runs" "$(ipc version)" 2
ok "with its state" "$(ipc kept)" 1
sleep 4; ok "the error stays longer" "$(count)" 1
conf 4; until_logged "Configuration Loaded" 3; sleep 0.5
ok "a good reload replaces the error" "$(kind)" good
ok "fixed version runs" "$(ipc version)" 4
ok "state survives" "$(ipc kept)" 1

echo "== pointer"
move 60 45; sleep 4; ok "hovering holds it" "$(count)" 1
park; until_count 0 50; ok "leaving lets it expire" "$(count)" 0
conf 5; until_logged "Configuration Loaded" 4; until_count 1 20; sleep 0.2
move 60 45; click; until_count 0 8; ok "a click closes it" "$(count)" 0
park
conf 6 "" "broken {"; until_logged "Failed to load" 2; until_count 1 20; sleep 0.3
read -r x y w h _ < <(pops); move $((x + w - 30)) $((y + 24)); sleep 0.8
grim -g "0,0 940x360" $PIC/tooltip.png
click; sleep 0.4; grim -g "0,0 940x360" $PIC/copied.png
ok "copy does not close it" "$(count)" 1
ok "the error is in the clipboard" "$(timeout 3 wl-paste -n | head -1)" "Failed to load configuration"
move 60 45; click; until_count 0 8; ok "closes with the tooltip up" "$(count)" 0
park
conf 7; until_logged "Configuration Loaded" 5; until_count 1 20; ok "reload right after a click" "$(count)" 1
finish "popup open"

echo "== QS_NO_RELOAD_POPUP"
export QS_NO_RELOAD_POPUP=1; conf 1; start
conf 2; until_logged "Configuration Loaded" 2
ok "no popup after a reload" "$(quiet)" 0; ok "reloaded" "$(ipc version)" 2
conf 3 "" "broken {"; until_logged "Failed to load" 1
ok "no popup after an error" "$(quiet)" 0; ok "error reported" "$(logged 'Failed to load')" 1
finish "environment"; unset QS_NO_RELOAD_POPUP

echo "== inhibitReloadPopup"
H="function onReloadCompleted() { Quickshell.inhibitReloadPopup() } function onReloadFailed(e) { Quickshell.inhibitReloadPopup() }"
conf 1 "$H"; start
conf 2 "$H"; until_logged "Configuration Loaded" 2
ok "no popup after a reload" "$(quiet)" 0; ok "reloaded" "$(ipc version)" 2
conf 3 "$H" "broken {"; until_logged "Failed to load" 1
ok "no popup after an error" "$(quiet)" 0; ok "error reported" "$(logged 'Failed to load')" 1
conf 4; until_logged "Configuration Loaded" 3; until_count 1 20
ok "back without the call" "$(count)" 1
finish "inhibit"

echo "== long errors"
for k in 6 60; do
	LINES_N=$k "$QS" -p tests/programs/popup-long/shell.qml > "$OUT" 2>&1 7>&- & P=$!
	until_count 1 60; sleep 0.8; grim $PIC/long$k.png
	read -r x y w h _ < <(pops); ok "$k lines: on the screen" "$(( w > 0 && x + w <= 1280 && y + h <= 690 ))" 1
	if [ $k = 60 ]; then
		move 400 300; for _ in $(seq 40); do echo scroll >&7; sleep 0.05; done; sleep 0.8; grim $PIC/scrolled.png
		ok "the wheel scrolls it" "$(cmp -s <(magick $PIC/long60.png -crop 800x400+40+75 rgb:-) <(magick $PIC/scrolled.png -crop 800x400+40+75 rgb:-) && echo same || echo moved)" moved
		click; until_count 0 8; ok "a click on the text closes it" "$(count)" 0; park
	fi
	kill $P; wait $P
	ok "$k lines: sanitizers" "$(logged 'AddressSanitizer\|LeakSanitizer\|runtime error')" 0
	ok "$k lines: warnings" "$(grep -c 'WARN\|ERROR' "$OUT")" 0
done
exec 7>&-; wait $PT
echo "$n checks, $bad failed"
[ $bad = 0 ]
