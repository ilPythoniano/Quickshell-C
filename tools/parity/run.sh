#!/bin/bash
# run.sh: builds tools/dump_types.c in build-parity/ (removed at the end, KEEP=1 keeps it), then writes
# types.txt (our API) and missing.md (what the reference has and we do not) next to this script.
set -u
cd "$(dirname "$0")/../.." || exit 1
B=build-parity OUT=tools/parity
S=$(mktemp -d "$OUT/tmp.XXXXXX") || exit 1
trap 'rm -rf "$PWD/$S"; [ -n "${KEEP:-}" ] || rm -rf "$PWD/$B"' EXIT
objs() {
	local f
	for f in src/*.c; do [ "$f" = src/main.c ] || echo "$B/$(basename "$f" .c).o"; done
	for f in protocols/*.xml; do echo "$B/proto-$(basename "$f" .xml).o"; done
	echo $B/embed.o $B/qjs-{quickjs,dtoa,libregexp,libunicode}.o
}
mapfile -t OBJ < <(objs | tr ' ' '\n')
# Someone else may be half way through an edit: -k, and objects of an earlier run are good enough.
make -k -j"$(nproc)" SAN=1 B=$B "${OBJ[@]}" > "$S/make.log" 2>&1 || { echo "warning: some objects did not build:" >&2; grep -m5 'error' "$S/make.log" >&2; }
PKGS="wayland-client xkbcommon freetype2 harfbuzz fontconfig libpng libjpeg libwebp libwebpdemux libsystemd"
LINK=()
for o in "${OBJ[@]}"; do
	[ -f "$o" ] || { echo "missing object: $o" >&2; continue; }
	[ "$o" = $B/engine.o ] || LINK+=("$o")
done
objcopy --globalize-symbol=all_types $B/engine.o "$S/engine.o" || exit 1
# shellcheck disable=SC2046
gcc -D_GNU_SOURCE -Isrc -I$B/gen -Ithird_party/quickjs -Ithird_party/vulkan $(pkg-config --cflags $PKGS libpipewire-0.3) \
	-std=gnu2x -g1 -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
	-o "$S/dump_types" tools/dump_types.c "$S/engine.o" "${LINK[@]}" $(pkg-config --libs $PKGS) -lgif -lm -ldl -lpthread || exit 1
# No session, no bus, no home of the user.
mkdir -p "$S/run" && chmod 700 "$S/run"
env -i PATH=/usr/bin HOME="$PWD/$S" XDG_RUNTIME_DIR="$PWD/$S/run" DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent \
	QT_QPA_PLATFORM=offscreen ASAN_OPTIONS=detect_leaks=0 "$S/dump_types" > "$S/types.txt" || { echo "dump_types failed" >&2; exit 1; }
n=$(grep -c '^type' "$S/types.txt")
[ "$n" -gt 100 ] || { echo "only $n types in the dump" >&2; exit 1; }
mv "$S/types.txt" $OUT/types.txt
echo "$n types in $OUT/types.txt"
python3 -I tools/parity.py $OUT/types.txt -o $OUT/missing.md
