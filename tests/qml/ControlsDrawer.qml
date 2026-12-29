// run: 1500
import QtQuick
import QtQuick.Controls
import QtQuick.Templates as T
Item {
	id: top
	width: 800; height: 600
	property var results: []
	function log(...a) { results.push(a.map(v => typeof v === "number" ? Math.round(v * 1000) / 1000 : String(v)).join(" ")) }
	Drawer { id: l; width: 100; height: 300; Item { implicitWidth: 30; implicitHeight: 20 }
		onAboutToShow: top.log("aboutToShow", visible); onOpened: top.log("opened", position, x); onAboutToHide: top.log("aboutToHide", visible, opened); onClosed: top.log("closed", position, x) }
	Drawer { id: r; edge: Qt.RightEdge; width: 100; height: 200; y: 20; enter: null; exit: null }
	Drawer { id: t; edge: Qt.TopEdge; width: 100; height: 80; x: 30; modal: false; enter: null; exit: null }
	Drawer { id: b; edge: Qt.BottomEdge; enter: null; exit: null; Item { implicitWidth: 30; implicitHeight: 20 } }
	Drawer { id: n; width: 50; height: 50; enter: Transition { NumberAnimation { duration: 60 } } exit: Transition { NumberAnimation { property: "position"; duration: 60 } } }
	T.Drawer { id: bare; objectName: "bare" }
	function show(d) { log(d.edge, d.position, d.visible, d.opened, d.x, d.y) }
	Component.onCompleted: {
		for (let d of [l, r, t, b]) {
			log(d.edge, d.position, d.dragMargin, d.interactive, d.modal, d.dim, d.focus, d.closePolicy, d.visible, d.opened, d.width, d.height, d.implicitWidth, d.margins)
			log("pad", d.leftPadding, d.topPadding, d.rightPadding, d.bottomPadding, d.background.color)
			for (let k of d.background.children) log("line", k.x, k.y, k.width, k.height, k.color, k.opacity)
		}
		log(bare.edge, bare.position, bare.interactive)
		l.position = 3; log("clamped", l.position); l.position = 0
	}
	function run(steps) { for (let [at, f] of steps) timer.createObject(top, { interval: at, act: f }) }
	Component { id: timer; Timer { property var act; running: true; onTriggered: act() } }
	Timer { interval: 50; running: true; onTriggered: {
		l.position = 1; top.show(l); l.position = 0
		for (let d of [r, t, b]) {
			d.open(); top.show(d)
			d.position = 0.5; top.show(d)
			d.position = 1; d.close(); top.show(d)
		}
		n.open(); top.show(n)
		l.open(); top.show(l)
		top.run([[100, () => top.log("moving", l.position > 0.2, l.position < 0.95, l.opened, Math.abs(l.x - 100 * (l.position - 1)) < 0.01)],
			[400, () => { top.show(l); top.show(n); l.position = 0.5; top.show(l); l.position = 1; l.close(); top.show(l); n.close() }],
			[900, () => { top.show(l); top.show(n) }]])
	} }
}
