#!/bin/bash
# run.sh BUILD [NAME...]: every C test and every QML scene that has an .expected file (written by real Qt), or only the named ones.
# Nothing touches the user's session: each test gets a private compositor, session bus, runtime directory and home.
cd "$(dirname "$0")/.." || exit 2
B=$1; shift
W=" $* "; pass=0 failed=() skip=0
mkdir -p "$B/log"
export LC_ALL=C.UTF-8 ASAN_OPTIONS=handle_abort=1 UBSAN_OPTIONS=print_stacktrace=1 LSAN_OPTIONS=suppressions=$PWD/tests/lsan.supp:print_suppressions=0
D=$(mktemp -d) || exit 2
trap 'chmod -R u+w "$D"; rm -rf -- "$D"' EXIT
want() { [ "$W" = "  " ] || [[ $W == *" $1 "* ]]; }
verdict() { # name exit-status log
	local bad; bad=$(grep -aE -m1 'Sanitizer|runtime error' "$3")
	if [ "$2" = 0 ] && [ -z "$bad" ]; then
		if grep -aq '^SKIP' "$3"; then skip=$((skip + 1)); echo "ok    $1 ($(grep -am1 '^SKIP' "$3"))"; else echo "ok    $1"; fi
		pass=$((pass + 1))
	else echo "FAIL  $1 (exit $2${bad:+, $bad}) $3"; grep -aE '^FAIL|failed$' "$3" | head -5; failed+=("$1"); fi
}
c_test() { # name program args...: with a compositor
	local n=$1; shift
	want "$n" || return
	timeout "${LIMIT:-240}" bash tests/private.sh "$@" > "$B/log/$n" 2>&1; verdict "$n" $? "$B/log/$n"
}
bare() { # name program args...: with nothing but a throwaway home and runtime directory
	local n=$1 h=$D/$1; shift
	want "$n" || return
	mkdir -p "$h/run"; chmod 700 "$h/run"
	env -i PATH="$PATH" LC_ALL=$LC_ALL HOME="$h" XDG_RUNTIME_DIR="$h/run" SETTINGS_TEST_HOME="$h" QS_PRIVATE_DIR="$h/run" ASAN_OPTIONS=$ASAN_OPTIONS UBSAN_OPTIONS=$UBSAN_OPTIONS LSAN_OPTIONS="$LSAN_OPTIONS" \
		timeout "${LIMIT:-240}" "$@" > "$B/log/$n" 2>&1; verdict "$n" $? "$B/log/$n"
}
for f in tests/test_*.c; do
	n=$(basename "$f" .c); n=${n#test_}; p=$PWD/$B/tests/test_$n
	case $n in
	scene) ;;
	hyprland | settings) bare $n "$p" ;;
	i3) c_test i3 "$p" fake; c_test i3-sway "$p" sway ;;
	vk_surface) GPU=1 c_test $n "$p" ;;
	*) c_test $n "$p" ;;
	esac
done
# The whole program with small configurations
for f in tests/programs/*.sh; do
	n=$(basename "$f" .sh); QS=$PWD/$B/quickshell POINTER=$PWD/$B/tests/pointer c_test "$n" bash "$f"
done
cp -r tests/qml "$D/qml" # scenes may write next to themselves
for f in tests/qml/*.expected; do
	n=$(basename "$f" .expected); [ -f "tests/qml/$n.qml" ] && [ "$n" != Core ] || continue # Core: test_core
	want "$n" || continue
	h=$D/h-$n; mkdir -p "$h/run"; chmod 700 "$h/run"
	ms=$(sed -n 's:^// run\: ::p' "tests/qml/$n.qml" | head -1)
	env -i PATH="$PATH" LC_ALL=$LC_ALL HOME="$h" XDG_RUNTIME_DIR="$h/run" ASAN_OPTIONS=$ASAN_OPTIONS UBSAN_OPTIONS=$UBSAN_OPTIONS LSAN_OPTIONS="$LSAN_OPTIONS" \
		timeout 120 "$B/tests/test_scene" "$D/qml/$n.qml" ${ms:-100} > "$D/$n.out" 2> "$B/log/$n"
	st=$?
	[ $st = 0 ] && { diff "$D/$n.out" "$f" >> "$B/log/$n" || st=differs; }
	verdict "$n" $st "$B/log/$n"
done
# Pictures drawn by real Qt (qt-picture.sh) against ours: at most .2% of the pixels may differ by more than 10%, or what a first line `// up to: N%, reason` says
for f in tests/pictures/*.qml; do
	n=$(basename "$f" .qml); want "$n" || continue
	command -v magick > /dev/null || { echo "ok    $n (SKIP: no ImageMagick)"; skip=$((skip + 1)); pass=$((pass + 1)); continue; }
	cp "$f" "$D/$n.qml"; rm -f "$D/out.png"; l=$B/log/$n; q=$PWD/$B/quickshell
	bash tests/private.sh bash -c "cd '$D' && { '$q' -p $n.qml & p=\$!; for i in {1..60}; do sleep .1; [ -s out.png ] && break; done; sleep .2; kill \$p; wait \$p; }" > "$l" 2>&1
	st=$?
	if [ -s "$D/out.png" ]; then
		size=$(identify -format %wx%h "$D/out.png")
		d=$(magick "tests/pictures/$n.png" -crop "$size+0+0" +repage png:- | compare -metric AE -fuzz 10% - "$D/out.png" null: 2>&1); d=${d#*(}; d=${d%)*}
		echo "differs from Qt: $d" >> "$l"
		m=$(sed -n '1s:^// up to\: \([0-9.]*\)%.*:\1:p' "$f")
		awk -v d="$d" -v m="${m:-.2}" 'BEGIN{exit !(d * 100 <= m + 0)}' || st="picture differs: $d"
	else st="no picture"; fi
	verdict "$n" "$st" "$l"
done
echo "$pass passed ($skip of them partly skipped), ${#failed[@]} failed: ${failed[*]}"
[ ${#failed[@]} = 0 ] && [ $pass -gt 0 ]
