// run: 3000
// A current item far outside the view: how the view gets there.
import QtQuick
Item {
	id: root
	property var results: []
	width: 200; height: 100
	component L: ListView {
		width: 200; height: 100; model: 50; cacheBuffer: 0
		highlight: Rectangle { color: "red" }
		delegate: Item { width: 100; height: 40 }
	}
	L { id: a }
	L { id: b; highlightMoveDuration: 400; highlightMoveVelocity: -1 }
	L { id: c }
	L { id: d; highlightMoveVelocity: 2000 }
	GridView { id: g; width: 200; height: 100; cellWidth: 100; cellHeight: 40; model: 50; highlight: Rectangle { } delegate: Item { } }
	// coarse, so that a few milliseconds do not matter: 0 near the start ... 9 at row 30
	function s(n) { results.push(n + " " + [a, b, c, d, g].map(l => { const y = l.contentY; return y < 60 ? 0 : y < 300 ? 1 : y > 1090 ? 9 : y > 480 ? 8 : 5 }).join(" ")) }
	Component.onCompleted: { t.start(); a.currentIndex = b.currentIndex = c.currentIndex = d.currentIndex = 30; g.currentIndex = 40 }
	Timer { id: t; interval: 250; repeat: true; property int k: 0; onTriggered: { if ([1, 3, 4, 8].includes(++k)) s(k); if (k === 2) { a.currentIndex = 5; c.currentIndex = 45 } if (k === 11) stop() } }
}
