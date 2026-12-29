import QtQuick
import QtQuick.Controls
Item { id: root; property var results: []
	component C: Control { signal pressed(int d); signal poke(int d); function go() { pressed(3); poke(4) } }
	C { id: c; onPressed: d => root.results.push("pressed " + d); onPoke: d => root.results.push("poke " + d) }
	component I: Item { signal pressed(int d); function go() { pressed(3) } }
	I { id: i; onPressed: d => root.results.push("ipressed " + d) }
	Component.onCompleted: { c.go(); i.go() } }
