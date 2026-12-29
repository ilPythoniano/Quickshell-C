// run: 1500
// A grid highlight glides on both axes; the highlight after a while without a current item.
import QtQuick
Item {
	id: root
	property var results: []
	width: 400; height: 400
	function r(...a) { results.push(a.join(" ")) }
	GridView { id: g; width: 400; height: 100; cellWidth: 100; cellHeight: 40; model: 50; highlightMoveDuration: 1000; highlight: Item {} delegate: Item {} }
	ListView { id: v; width: 200; height: 400; model: 50; highlightMoveVelocity: 100; highlight: Item {} delegate: Item { width: 100; height: 40 } }
	Component.onCompleted: t.start()
	Timer { id: t; interval: 100; onTriggered: { v.currentIndex = -1; g.currentIndex = 3; t2.start() } }
	Timer { id: t2; interval: 400; onTriggered: { const x = g.highlightItem.x; r("grid x", x === 0 ? "start" : x === 300 ? "there" : "between"); v.currentIndex = 8; t3.start() } }
	Timer { id: t3; interval: 400; onTriggered: { const x = v.highlightItem.y; r("after -1", x === 0 ? "start" : x === 320 ? "there" : "between") } }
}
