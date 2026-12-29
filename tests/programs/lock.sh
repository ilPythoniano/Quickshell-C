#!/bin/bash
# Reloads while the session is locked. $QS: the program, $POINTER: the virtual mouse and keyboard, PIC=directory keeps the pictures
[ -n "$QS_PRIVATE_SWAY" ] && [ "$XDG_RUNTIME_DIR" = "$QS_PRIVATE_SWAY" ] && [ -S "$QS_PRIVATE_SWAY/$WAYLAND_DISPLAY" ] || { echo "private compositor only"; exit 9; } # never lock anyone's session
export QS_NO_RELOAD_POPUP=1 ASAN_OPTIONS=$ASAN_OPTIONS:hard_rss_limit_mb=2000
C=$XDG_CONFIG_HOME/quickshell/lock; OUT=$HOME/lock.out; PIC=${PIC:-$HOME}; n=0; bad=0; loads=0; P=
mkdir -p "$C"
ok() { n=$((n + 1)); if [ "$2" = "$3" ]; then echo "ok   $1"; else bad=$((bad + 1)); echo "FAIL $1: got '$2', want '$3'"; fi; }
logged() { grep -c "$1" "$OUT"; }
until_logged() { for _ in $(seq 80); do [ "$(logged "$1")" -ge "$2" ] && return; sleep 0.1; done; echo "FAIL no '$1'"; bad=$((bad + 1)); }
ipc() { timeout -s KILL 20 "$QS" ipc -c lock call t "$@" 2>&1; }
pixel() { grim -t ppm -g "$1 1x1" - | tail -c 3 | od -An -tx1 | tr -d ' '; }
sees() { for _ in $(seq 30); do [ "$(pixel "${3:-600,300}")" = "$2" ] && break; sleep 0.1; done; ok "$1" "$(pixel "${3:-600,300}")" "$2"; } # NAME COLOR [PLACE]
unlocks() { logged 'unlock_and_destroy'; }
lock() { # WANTED COLOR [MORE]
	echo "WlSessionLock { id: lock; locked: $1; $3 WlSessionLockSurface { color: '#$2'; Item { focus: true; Keys.onPressed: e => console.info('key $2 ' + e.text) } } }"
}
conf() { # LOCK [TAIL]
	cat > "$C/new" <<Q
import QtQuick
import Quickshell
import Quickshell.Io
import Quickshell.Wayland
ShellRoot {
	id: root
	PanelWindow { anchors { bottom: true; left: true; right: true } implicitHeight: 24; color: "#204020" }
	property var held: ${3:-lock}
	IpcHandler {
		target: "t"
		function state(): string { return root.held ? root.held.locked + " " + root.held.secure : "none" }
		function set(on: bool): void { root.held.locked = on }
	}
	$1
}
$2
Q
	mv "$C/new" "$C/shell.qml"
}
loaded() { loads=$((loads + 1)); until_logged "Configuration Loaded" $loads; sleep 0.3; }
start() { loads=0; WAYLAND_DEBUG=1 "$QS" -c lock > "$OUT" 2>&1 7>&- & P=$!; loaded; }
finish() { # NAME WARNINGS
	"$QS" kill -c lock > /dev/null; wait $P; ok "$1: exit code" $? 0
	ok "$1: sanitizers and protocol errors" "$(logged 'AddressSanitizer\|LeakSanitizer\|runtime error\|rotocol error\|wl_display[@#]1.error')" 0
	ok "$1: warnings" "$(logged ' WARN')" "$2"
	[ $bad = 0 ] || grep -v '^\[ *[0-9]' "$OUT" | cut -c1-200 | tail -15 | sed 's/^/  | /'
}
unlock() { # NAME: ends every part, a locked compositor would spoil the next
	ipc set false > /dev/null; ok "$1: unlock" "$(ipc state)" "false false"
	sees "$1: the panel is back" 204020 "600,710"
}
mkfifo "$HOME/keys"; "$POINTER" < "$HOME/keys" & KT=$!; exec 7> "$HOME/keys"
echo keyboard >&7

echo "== five reloads"
conf "$(lock false 100000)"; start
sees "the panel" 204020 "600,710"
ipc set true > /dev/null; until_logged '\.locked()' 1; sees "locked" 100000
echo "key 30" >&7; until_logged "key 100000 a" 1
for k in 1 2 3 4 5; do
	conf "$(lock true ${k}0${k}000)"; loaded
	sees "reload $k: the new surface" ${k}0${k}000; sees "reload $k: over the panel" ${k}0${k}000 "600,710"
	ok "reload $k: state" "$(ipc state)" "true true"
	ok "reload $k: never unlocked" "$(unlocks)" 0
	echo "key 30" >&7; until_logged "key ${k}0${k}000 a" 1
done
grim "$PIC/lock.png"
ok "one lock, one surface" "$(logged 'get_lock_surface') $(logged 'ext_session_lock_manager_v1.*\.lock(')" "1 1"
unlock "five reloads"; ok "one unlock" "$(unlocks)" 1

echo "== a lock that does not want it"
ipc set true > /dev/null; until_logged '\.locked()' 2
conf "$(lock false 600000)"; loaded
ok "unlocked" "$(unlocks) $(ipc state)" "2 false false"; sees "the panel" 204020 "600,710"

echo "== a reload that fails"
ipc set true > /dev/null; until_logged '\.locked()' 3
conf "$(lock false 700000)" "broken {"; until_logged "Failed to load" 1; sleep 0.3
ok "syntax error: still locked" "$(unlocks) $(ipc state)" "2 true true"; sees "by the old lock" 600000
conf "$(lock false 700000) Nonsense {}"; until_logged "Failed to load" 2; sleep 0.3
ok "unknown type: still locked" "$(unlocks) $(ipc state)" "2 true true"; sees "by the old lock" 600000
echo "key 48" >&7; until_logged "key 600000 b" 1
unlock "failed"; ok "one unlock" "$(unlocks)" 3
finish "first" 0

echo "== no lock left"
conf "$(lock true 100000)"; start; until_logged '\.locked()' 1
conf "" "" null; loaded
ok "still locked" "$(unlocks) $(ipc state)" "0 none"; ok "warning" "$(logged 'WARN.*stays locked')" 1
ok "the panel stays hidden" "$([ "$(pixel 600,710)" = 204020 ] && echo shown || echo hidden)" hidden
conf "$(lock false 200000)" "broken {"; until_logged "Failed to load" 1; sleep 0.3
ok "a failed reload does not unlock" "$(unlocks)" 0
conf "$(lock false 200000)"; loaded; ok "nor a lock that never had it" "$(unlocks) $(ipc state)" "0 false false"
conf "$(lock true 300000)"; loaded; sees "a new lock takes over" 300000; ok "state" "$(unlocks) $(ipc state)" "0 true true"
echo "key 30" >&7; until_logged "key 300000 a" 1

echo "== a lock without a surface"
conf "WlSessionLock { id: lock; locked: true }"; loaded
ok "stays locked" "$(unlocks) $(ipc state)" "0 false false"
conf "$(lock true 400000)"; loaded; sees "repaired" 400000

echo "== two locks"
two() { echo "WlSessionLock { id: other; $1 WlSessionLockSurface { color: '#0000ff' } }"; }
conf "$(two "reloadableId: 'b';") $(lock true 500000 "reloadableId: 'a';")"; loaded; sees "the one that wants it" 500000
conf "$(two "reloadableId: 'b'; locked: true;") $(lock true 600000 "reloadableId: 'a';")"; loaded; sees "the matching one first" 600000
ok "state" "$(unlocks) $(ipc state)" "0 true true"
conf "$(two "reloadableId: 'b';") $(lock false 700000 "reloadableId: 'a';")"; loaded; ok "the matching one unlocks" "$(unlocks)" 1
sees "the panel" 204020 "600,710"
unlock "last"
finish "second" 4

echo "== given up before it was granted, then leaving at once"
conf "$(lock true 800000) Component.onCompleted: { lock.locked = false; Qt.quit() }"
WAYLAND_DEBUG=1 timeout -s KILL 30 "$QS" -c lock > "$OUT" 2>&1 7>&-; ok "exit code" $? 0
ok "locked and unlocked" "$(logged 'manager_v1.*\.lock(') $(unlocks)" "1 1";
conf ""  "" null; start; sees "nobody is locked out" 204020 "600,710"; finish "third" 0
echo quit >&7; exec 7>&-; wait $KT
echo "$n checks, $bad failed"
[ $bad = 0 ]
