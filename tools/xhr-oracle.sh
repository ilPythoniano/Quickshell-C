#!/bin/bash
# xhr-oracle.sh TEST_NET_BINARY: runs tests/net_xhr.qml.in on real Qt against the test's own server on
# loopback and prints the results; used to regenerate tests/net_xhr.expected.
cd "$(dirname "$0")/.." || exit 1
S=$(mktemp -d)
coproc SRV { exec "$1" --serve; }
P=$SRV_PID
trap 'kill "$P" 2>/dev/null; rm -rf -- "$S"' EXIT
read -r PORT <&"${SRV[0]}" || exit 1
sed "s/@PORT@/$PORT/g" tests/net_xhr.qml.in > "$S/Xhr.qml"
bash tests/qt-oracle.sh "$S/Xhr.qml" 2000
