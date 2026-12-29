#!/bin/bash
# qt-picture.sh NAME: draws tests/pictures/NAME.qml with real Qt (OpenGL in software, private compositor) and writes NAME.png, what ours is compared with
cd "$(dirname "$0")/.." || exit 2
D=$(mktemp -d); trap 'rm -rf -- "$D"' EXIT; cp "tests/pictures/$1.qml" "$D/"
bash tests/private.sh bash -c "cd '$D' && QT_QPA_PLATFORM=wayland LIBGL_ALWAYS_SOFTWARE=1 timeout ${T:-4} /usr/lib/qt6/bin/qml $1.qml" > /dev/null 2>&1
[ -s "$D/out.png" ] && cp "$D/out.png" "tests/pictures/$1.png" && ls -l "tests/pictures/$1.png"
