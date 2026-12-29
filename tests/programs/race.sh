#!/bin/bash
# An edit made while the configuration is still loading is not lost.
T=$(mktemp -d) || exit 2; trap 'rm -rf -- "$T"' EXIT
mkdir "$T/c"
printf 'import Quickshell\nimport QtQuick\nShellRoot { Component.onCompleted: { const t = Date.now(); while (Date.now() - t < 400); console.log("version A") } }\n' > "$T/c/shell.qml"
sed 's/"version A"/"version B"/' "$T/c/shell.qml" > "$T/b"
"$QS" -p "$T/c" > "$T/out" 2>&1 & p=$!
for _ in $(seq 100); do grep -q Launching "$T/out" && break; sleep .05; done
sleep .2; cat "$T/b" > "$T/c/shell.qml"
for _ in $(seq 60); do grep -q "version B" "$T/out" && break; sleep .1; done
kill $p; wait $p
cat "$T/out"; [ "$(grep -c "version B" "$T/out")" = 1 ] || { echo "FAIL the edit was lost"; exit 1; }
