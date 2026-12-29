#!/bin/bash
# qt-oracle.sh FILE.qml [ms]: runs a self-describing test file on a real Qt, offscreen and isolated, and
# prints its `results` array, one entry per line. Used only to (re)generate tests/qml/*.expected.
S=$(mktemp -d); trap 'rm -rf -- "$S"' EXIT
mkdir -p "$S/home" "$S/run"; chmod 700 "$S/run"
D=$(dirname "$(realpath "$1")"); N=$(basename "$1" .qml)
cat > "$S/main.qml" <<Q
import QtQuick
import "file://$D"
Item { width: 800; height: 600
	$N { id: t }
	Timer { interval: ${2:-80}; running: true; onTriggered: { console.log("RESULTS " + JSON.stringify(t.results)); Qt.quit() } } }
Q
env -i HOME="$S/home" XDG_RUNTIME_DIR="$S/run" PATH=/usr/bin LC_ALL=C.UTF-8 QT_QPA_PLATFORM=offscreen QT_FORCE_STDERR_LOGGING=1 \
	timeout 30 /usr/lib/qt6/bin/qml "$S/main.qml" > "$S/out" 2>&1
sed -n 's/^qml: RESULTS //p' "$S/out" | python3 -I -c 'import json,sys
for x in json.load(sys.stdin): print(x)' || { cat "$S/out" >&2; exit 1; }
