// run: 200
import QtQuick
// Children that make another child of the dying parent when they go: the end is reached all the same.
Item {
	id: root
	property var results: []
	function log(s) { results.push(String(s)) }
	Component { id: c; Item { Component.onDestruction: c.createObject(box) } }
	Component { id: o; QtObject { Component.onDestruction: o.createObject(box) } }
	Item { id: box }
	Component.onCompleted: { c.createObject(box); o.createObject(box); box.destroy(); log("start") }
	Timer { interval: 100; running: true; onTriggered: root.log("done") }
}
