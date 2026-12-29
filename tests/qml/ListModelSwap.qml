// run: 6000
// Another model, or more rows, right before or after the current index is set.
import QtQuick
Item {
	id: root
	property var results: []
	width: 400; height: 400
	function r(...a) { results.push(a.join(" ")) }
	component L: ListView {
		width: 200; height: 100; model: 50; cacheBuffer: 0
		highlight: Item { }
		delegate: Item { required property int index; width: 100; height: 40 }
	}
	L { id: a } L { id: b; highlightMoveDuration: 0 } L { id: c } L { id: d; model: 0 }
	function s(n, l) { r(n, l.currentIndex, "y", l.contentY, "items", [0,1,2,29,30].filter(i => l.itemAtIndex(i)).join(), "at", l.indexAt(5, l.contentY + 5), l.indexAt(5, l.contentY + 90)) }
	ListModel { id: m }
	L { id: e; model: m; highlightMoveDuration: 0 } L { id: f; model: m }
	Component.onCompleted: t.start()
	Timer { id: t; interval: 100; onTriggered: { a.currentIndex = 30; a.model = 60; b.currentIndex = 30; b.model = 60; c.currentIndex = 45; c.model = 10; d.model = 50; d.currentIndex = 30;
		for (let i = 0; i < 20; i++) m.append({v: i}); e.currentIndex = 19; f.currentIndex = 19; t2.start() } }
	Timer { id: t2; interval: 5000; onTriggered: { s("a", a); s("b", b); s("c", c); s("d", d); s("e", e); s("f", f) } }
}
