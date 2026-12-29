#!/bin/bash
# What a configuration shares with the system: child processes, their environment, files that others write, its own files' dates.
C=$XDG_CONFIG_HOME/quickshell/sys; OUT=$HOME/sys-out; n=0; bad=0
mkdir -p "$C"
ok() { n=$((n + 1)); if [ "$2" = "$3" ]; then echo "ok   $1"; else bad=$((bad + 1)); echo "FAIL $1: got '$2', want '$3'"; fi; }
said() { grep -c "$1" "$OUT"; }
printf '{"name": "a\tb\\d", "size": 7., "list": [1, 2]}' > "$HOME/loose.json"
: > "$HOME/log.txt"
cat > "$C/shell.qml" <<Q
//@ pragma Env QS_FROM_PRAGMA = 1
//@ pragma DefaultEnv QS_DEFAULT = 2
import QtQuick
import Quickshell
import Quickshell.Io
ShellRoot {
	id: root
	property int rounds: 0
	property int seen: 0
	property double began: 0
	Variants {
		model: [0, 1, 2, 3]
		Process { required property var modelData; command: ["true"]; running: true; onExited: { root.rounds++; if (root.rounds < 100) running = true } }
	}
	Process {
		command: ["sh", "-c", "echo env=\$QS_FROM_PRAGMA,\$QS_DEFAULT,\$QS_OUTSIDE"]
		running: true
		stdout: SplitParser { onRead: s => console.info(s + " own=" + Quickshell.env("QS_FROM_PRAGMA")) }
	}
	Process { command: ["sh", "-c", "exec 3>>$HOME/log.txt; for i in 1 2 3; do sleep 0.3; echo \$i >&3; done; echo appended; sleep 60"]; running: true
		stdout: SplitParser { onRead: Qt.callLater(() => console.info("appends seen " + (root.seen >= 3))) } }
	FileView { path: "$HOME/log.txt"; watchChanges: true; onFileChanged: root.seen++ }
	FileView {
		path: "$HOME/loose.json"
		onAdapterUpdated: writeAdapter()
		onLoaded: { console.info("json " + JSON.stringify([a.name, a.size, a.list])); a.size = 8 }
		JsonAdapter { id: a; property string name: "default"; property int size: 1; property list<int> list: [] }
	}
	Process {
		id: endless
		command: ["sh", "-c", "head -c 60000000 /dev/zero | tr '\\\\0' x"]
		stdout: SplitParser { onRead: s => console.info("long line " + s.length + " in time " + (Date.now() - root.began < 6000)) }
		Component.onCompleted: { root.began = Date.now(); running = true }
	}
	Process { // the parser's limit, met exactly: what comes after the next marker is still told
		command: ["sh", "-c", "head -c 268435456 /dev/zero | tr '\\\\0' x; sleep 0.5; printf '\\\\nhello\\\\nworld\\\\n'"]
		running: true
		stdout: SplitParser { onRead: s => { if (s.length < 9) console.info("after the limit " + s) } }
	}
	Timer { running: true; interval: 2500; onTriggered: { console.info("timers run, rounds " + (root.rounds >= 40 ? "true " : "false ") + root.rounds); try { root.destroy() } catch (e) { console.info("destroy: " + e) } } }
	Timer { running: true; interval: 6500; onTriggered: Quickshell.reload(false) }
}
Q
touch -d tomorrow "$C/shell.qml"
QS_OUTSIDE=3 "$QS" -c sys > "$OUT" 2>&1 & P=$!
sleep 8
ok "a configuration dated tomorrow is loaded once, and once more when asked" "$(said 'Configuration Loaded')" 2
sleep 4
ok "loop alive while programs start each other" "$(($(said 'timers run, rounds true') > 0))" 1
ok "variables of pragmas stay here" "$(grep -c 'env=,,3 own=1' "$OUT")" "$(said 'env=')"
ok "writes are told while the file is open" "$(said 'appends seen true')" "$(said 'appends seen')"
ok "json as Qt reads it" "$(($(grep -cF 'json ["a\tbd",7,[1,2]]' "$OUT") > 0))" 1
ok "and it is not replaced by defaults" "$(python3 -I -c 'import json, sys; d = json.load(open(sys.argv[1])); print(d["name"] == "a\tbd", d["size"])' "$HOME/loose.json")" "True 8"
ok "a line of 60 MB" "$(($(said 'long line 60000000 in time true') > 0))" 1
ok "the stream goes on after its limit" "$(($(said 'after the limit world') > 0))" 1
ok "the root cannot be destroyed" "$(said 'destroy: Error: Invalid attempt')" "$(said 'timers run')"
kill -TERM $P; for _ in $(seq 50); do kill -0 $P 2>/dev/null || break; sleep 0.1; done
kill -0 $P 2>/dev/null && { ok "ends when told to" no yes; kill -KILL $P; }
wait $P; ok "exit code" $? 0
ok "sanitizers" "$(said 'AddressSanitizer\|LeakSanitizer\|runtime error')" 0
[ $bad = 0 ] || sed "s/^/  | /" "$OUT" | cut -c1-200 | tail -40
echo "system: $n checks, $bad failed"
[ $bad = 0 ]
