// run: 200
import QtQuick
// Each one that goes makes others in parts of the dying tree that are still there.
// Expectation by hand, not from Qt: destroying a tree ends, what is made in it meanwhile goes in the next turn.
Item {
	id: root
	property var results: []
	function log(s) { results.push(String(s)) }
	Component { id: c; Item { Item { id: a } Item { Component.onDestruction: { c.createObject(a); c.createObject(b) } } Item { id: b } } }
	Item { id: box }
	Component.onCompleted: { var k = c.createObject(null); c.createObject(k); log(k.destroy() === undefined) }
	Timer { interval: 40; running: true; onTriggered: root.log("done") }
}
