// run: 1300
// The highlight glides to the current item: 400 pixels a second unless told otherwise.
import QtQuick
Item {
	property var results: []
	width: 200; height: 400
	ListView {
		id: v; width: 200; height: 400; model: 6
		highlight: Rectangle { color: "red" }
		delegate: Item { required property int index; width: 100; height: 40 + index * 10 }
	}
	ListView {
		id: d; width: 200; height: 400; model: 6
		highlightMoveDuration: 300; highlightResizeDuration: 300; highlightMoveVelocity: -1; highlightResizeVelocity: -1
		highlight: Rectangle { color: "red" }
		delegate: Item { required property int index; width: 100; height: 40 + index * 10 }
	}
	function state(x, a, b) { return x === a ? "at start" : x === b ? "there" : "between" }
	function s(n) { results.push(n + " " + [v, d].map(l => state(l.highlightItem.y, 0, 220) + "," + state(l.highlightItem.height, 40, 80)).join(" ")) }
	ListView { id: w; width: 200; height: 400; model: 6; highlight: Item { } delegate: Item { width: 100; height: 60 } }
	Component.onCompleted: { w.currentIndex = 4; Qt.callLater(() => w.currentIndex = -1); results.push([v.highlightMoveDuration, v.highlightMoveVelocity, v.highlightResizeDuration, v.highlightResizeVelocity].join()); s("start"); v.currentIndex = 4; d.currentIndex = 4; t.start() }
	Timer { id: t; interval: 200; repeat: true; property int k: 0; onTriggered: { if (++k === 1 || k === 5) s(k); if (k === 5) stop() } }
}
