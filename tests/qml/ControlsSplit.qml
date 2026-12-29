// run: 300
import QtQuick
import QtQuick.Controls.Fusion
Item {
	id: root
	width: 800
	height: 600
	property var results: []
	property var saved
	component Box: Rectangle { implicitWidth: 40; implicitHeight: 20 }
	SplitView { id: a; width: 300; height: 100; Box { id: a1 } ListView { id: a2; implicitWidth: 60; SplitView.minimumWidth: 70 } Box { id: a3; SplitView.preferredWidth: 90; SplitView.maximumWidth: 80 } Box { id: a4 } }
	SplitView { id: b; width: 100; height: 300; orientation: Qt.Vertical; handle: Rectangle { implicitWidth: 7; implicitHeight: 9 } Box { id: b1; SplitView.preferredHeight: 50 } Box { id: b2; SplitView.fillHeight: true } Box { id: b3 } }
	SplitView { id: c; width: 200; height: 50; padding: 5; Box { id: c1 } Box { id: c2; visible: false } Box { id: c3 } Box { id: c4; visible: false } }
	SplitView { id: e }
	SplitView { id: f; width: 100; height: 50; Repeater { model: 3; Box { SplitView.preferredWidth: 10 * (index + 1) } } }
	function g(n, l) { results.push(n + " " + l.map(k => [k.x, k.y, k.width, k.height].join()).join(" | ")) }
	function all(n) { g(n + "a", [a1, a2, a3, a4]); g(n + "b", [b1, b2, b3]); g(n + "c", [c1, c3]); g(n + "f", [f.itemAt(0), f.itemAt(1), f.itemAt(2)]) }
	function bytes(v) { return Array.from(new Uint8Array(v.saveState())).join() }
	Timer {
		interval: 60; running: true
		onTriggered: {
			root.all("1")
			for (let v of [a, b, c, e, f]) root.results.push([v.count, v.currentIndex, String(v.resizing), v.orientation, v.implicitWidth, v.implicitHeight].join())
			let s = a1.SplitView
			root.results.push([s.minimumWidth, s.minimumHeight, s.preferredWidth, s.preferredHeight, s.maximumWidth, s.maximumHeight, s.fillWidth, s.fillHeight, s.view === a].join())
			root.results.push(bytes(a), bytes(b), bytes(e))
			root.saved = a.saveState()
			a1.SplitView.preferredWidth = 55; a3.SplitView.preferredWidth = 20; a2.SplitView.fillWidth = true
			b3.SplitView.minimumHeight = 100; b1.visible = false
			c2.visible = true
			f.moveItem(0, 2)
			f.addItem(late)
		}
	}
	Box { id: late; visible: true }
	Timer {
		interval: 120; running: true
		onTriggered: {
			root.all("2")
			root.results.push(String(a.restoreState(root.saved)), String(a.restoreState(new ArrayBuffer(0))))
			a1.SplitView.preferredWidth = undefined
			f.removeItem(f.itemAt(1))
			b.width = 60; b.height = 200
		}
	}
	Timer { interval: 200; running: true; onTriggered: { root.all("3"); root.results.push(f.count, String(late.SplitView.view === f)) } }
}
