// run: 7500
// Without a current item, and with a highlight that does not follow.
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
	ListModel { id: m }
	L { id: a; highlightFollowsCurrentItem: false } L { id: b; highlightRangeMode: ListView.StrictlyEnforceRange } L { id: c } L { id: d; model: m }
	function s(n, l) { r(n, l.currentIndex, "y", l.contentY, l.highlightItem ? l.highlightItem.y : "none") }
	Component.onCompleted: { for (let i = 0; i < 40; i++) m.append({v: i}); t.start() }
	Timer { id: t; interval: 100; onTriggered: { a.currentIndex = 3; b.currentIndex = -1; c.currentIndex = -1; d.currentIndex = -1; t1.start() } }
	Timer { id: t1; interval: 300; onTriggered: { s("a0", a); s("b0", b); s("c0", c); a.contentY = 1000; b.flick(0, -1500); c.contentY = 800; d.contentY = 600; t2.start() } }
	Timer { id: t2; interval: 3000; onTriggered: { s("a1", a); s("b1", b); s("c1", c); a.highlightFollowsCurrentItem = true; m.clear(); m.append({v:1}); t3.start() } }
	Timer { id: t3; interval: 3000; onTriggered: { s("a2", a); s("b2", b); s("c2", c); } }
}
