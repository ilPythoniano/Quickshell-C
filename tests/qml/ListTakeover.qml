// run: 6500
// A script, a flick or a resize while the view is on its way to the current item.
import QtQuick
Item {
	id: root
	property var results: []
	width: 400; height: 400
	function r(...a) { results.push(a.join(" ")) }
	component L: ListView {
		width: 200; height: 100; model: 200; cacheBuffer: 0
		highlight: Item { }
		delegate: Item { required property int index; width: 100; height: 40 }
	}
	L { id: a } L { id: b } L { id: c } L { id: d; highlightRangeMode: ListView.StrictlyEnforceRange } L { id: e } L { id: f; highlightRangeMode: ListView.StrictlyEnforceRange } 
	GridView { id: g; width: 200; height: 100; cellWidth: 100; cellHeight: 40; model: 200; highlightMoveDuration: 3000; highlight: Item {} delegate: Item {} }
	function s(n, l) { r(n, l.currentIndex, "y", (() => { const y = l.contentY; return y < 60 ? "start" : y < 90 ? 80 : y > 1900 && y < 2200 ? "flicked" : y })()) }
	Component.onCompleted: t.start()
	Timer { id: t; interval: 100; onTriggered: { a.currentIndex = b.currentIndex = c.currentIndex = d.currentIndex = e.currentIndex = f.currentIndex = 30; g.currentIndex = 60; t1.start() } }
	Timer { id: t1; interval: 500; onTriggered: { a.contentY = 0; b.flick(0, -2500); c.flick(0, 800); d.height = 120; e.positionViewAtIndex(100, ListView.Beginning); f.contentY += 1; g.flick(0, -2500); t2.start() } }
	Timer { id: t2; interval: 5000; onTriggered: { s("contentY=0", a); s("flick-", b); s("flick+", c); s("strict resize", d); s("posAt", e); s("strict cY+1", f); s("grid flick", g) } }
}
