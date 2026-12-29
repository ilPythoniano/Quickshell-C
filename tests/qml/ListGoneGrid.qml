// run: 1200
// The view is destroyed by a handler of its own highlight.
import QtQuick
Item {
	id: root
	property var results: []
	width: 400; height: 400
	function r(...a) { results.push(a.join(" ")) }
	Loader { id: lo; sourceComponent: GridView { width: 200; height: 100; cellWidth: 100; cellHeight: 40; model: 50
		highlight: Item { onYChanged: if (y > 50) lo.active = false } delegate: Item { width: 100; height: 40 } } }
	Timer { id: t; interval: 50; running: true; onTriggered: lo.item.currentIndex = 30 }
	Timer { interval: 700; running: true; onTriggered: r("alive", !!lo.item) }
}
