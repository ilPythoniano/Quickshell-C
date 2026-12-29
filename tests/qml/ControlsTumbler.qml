// run: 1700
import QtQuick
import QtQuick.Controls
import QtQuick.Templates as T
Item {
	id: root
	width: 800; height: 600
	property var results: []
	function say(...a) { results.push(a.map(String).join(" ")) }
	function r(x) { return String(Math.round(x * 100) / 100 + 0) }
	property int seen: 0
	property var bound: 2
	ListModel { id: rows; ListElement { name: "x" } ListElement { name: "y" } ListElement { name: "z" } }
	Tumbler { id: t; model: 10; onCurrentIndexChanged: root.seen++ }
	Tumbler { id: t5; model: 5 }
	Tumbler { id: t3; model: 3; currentIndex: 2 }
	Tumbler { id: t0 }
	Tumbler { id: tw; model: 3; wrap: true; visibleItemCount: 3; currentIndex: 2 }
	Tumbler { id: td; model: ["a", "b", "c", "d", "e", "f"]; currentIndex: root.bound; width: 80; height: 150; visibleItemCount: 3
		delegate: Text { property real d: Tumbler.displacement; property Item tu: Tumbler.tumbler; text: modelData + index } }
	Tumbler { id: tl; model: rows; wrap: false; height: 100; delegate: Item { property string text: name; property real d: Tumbler.displacement } }
	Tumbler { id: te; model: 10; delegate: Rectangle { width: 20; height: 10; property real d: T.Tumbler.displacement } }
	Tumbler { id: own; model: 8; delegate: Item { property real d: Tumbler.displacement }
		contentItem: PathView { model: own.model; delegate: own.delegate; pathItemCount: 4; preferredHighlightBegin: 0.5; preferredHighlightEnd: 0.5
			path: Path { startX: 30; startY: -20; PathLine { x: 30; y: 200 } } } }
	T.Tumbler { id: bare; model: 3 }
	function view(k) { let c = k.contentItem.children[0]; return c.item || c }
	function all() { return [t, t5, t3, t0, tw, td, tl] }
	Component.onCompleted: { for (let k of all()) say("at", k.count, k.currentIndex, k.wrap, k.moving, k.visibleItemCount, k.currentItem !== null) }
	Timer { interval: 200; running: true; onTriggered: {
		for (let k of root.all()) say(k.count, k.currentIndex, k.wrap, k.moving, k.implicitWidth, k.implicitHeight, k.flickDeceleration, k.currentItem ? [k.currentItem.text, r(k.currentItem.width), r(k.currentItem.height), r(k.currentItem.y), r(k.currentItem.opacity)].join() : null)
		say(t.padding, t.spacing, t.activeFocusOnTab)
		let v = view(td), p = view(t), l
		for (let i = 0; i < 6; i++) { let k = v.itemAtIndex(i); say("ring", i, k ? [k.text, r(k.y), r(k.d), k.tu === td].join() : "none") }
		l = view(tl)
		for (let i = 0; i < 3; i++) { let k = l.itemAtIndex(i); say("strip", k.text, r(k.y), r(k.height), r(k.d)) }
		say(l.contentY, l.preferredHighlightBegin, l.preferredHighlightEnd, l.snapMode, l.highlightMoveDuration, l.clip)
		say(p.pathItemCount, p.offset, p.dragMargin, p.highlightMoveDuration, p.clip, p.snapMode, r(p.path.startX), r(p.path.startY))
		say(te.currentItem.width, te.currentItem.height, te.currentItem.d)
		for (let i of [0, 1, 6, 7]) say("own", i, own.count, r(own.contentItem.itemAtIndex(i).d))
		root.seen = 0
		t.currentIndex = 20; say(t.currentIndex); t.currentIndex = -1; say(t.currentIndex, root.seen)
		t.currentIndex = 4; say(t.currentIndex, root.seen, t.moving)
		t0.currentIndex = 3; say(t0.currentIndex)
		root.bound = 3; say(td.currentIndex)
		t3.visibleItemCount = 3; say(t3.wrap); t5.visibleItemCount = 7; say(t5.wrap)
		t3.flickDeceleration = 700; say(t3.flickDeceleration); t3.flickDeceleration = undefined; say(t3.flickDeceleration)
		say(Tumbler.Beginning, Tumbler.Center, Tumbler.End, Tumbler.Visible, Tumbler.Contain, Tumbler.SnapPosition)
	} }
	Timer { interval: 1400; running: true; onTriggered: {
		say(view(t).offset, view(td).offset, r(td.currentItem.d), t.moving)
		t.model = 8; say(t.count, t.currentIndex, t.wrap)
		t.model = 3; say(t.count, t.currentIndex, t.wrap)
		t.model = 0; say(t.count, t.currentIndex, t.wrap, t.currentItem)
		t.model = 7; say(t.count, t.currentIndex, t.wrap)
		t3.wrap = true; say(t3.wrap, t3.currentIndex, t3.flickDeceleration, t3.currentItem.text); t3.wrap = undefined; say(t3.wrap)
		rows.append({ name: "w" }); rows.append({ name: "v" })
		te.positionViewAtIndex(3, Tumbler.Center)
	} }
	Timer { interval: 1550; running: true; onTriggered: say(tl.count, te.currentIndex, r(te.currentItem.d), t.currentIndex, t3.currentIndex, tl.currentIndex, tl.currentItem.text) }
}
