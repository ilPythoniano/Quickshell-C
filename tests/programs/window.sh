#!/bin/bash
# Windows, Screen and Shear in a real compositor; window/expected is what the original prints (ORIGINAL=/usr/bin/qs shows it).
d=tests/programs/window; o=$HOME/out
timeout 60 "${ORIGINAL:-$QS}" -p $d/shell.qml > "$o" 2>&1; st=$?
cat "$o"
[ -n "$ORIGINAL" ] && { sed 's/\x1b\[[0-9;]*m//g' "$o" | sed -n 's/^ *DEBUG qml: //p' > $d/expected; exit; }
[ $st = 0 ] || { echo "FAIL exit $st"; exit 1; }
sed 's/\x1b\[[0-9;]*m//g' "$o" | sed -n 's/^ *DEBUG qml: //p' | diff - $d/expected || { echo "FAIL differs from the original"; exit 1; }
