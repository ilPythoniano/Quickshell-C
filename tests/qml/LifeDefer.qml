// run: 300
import QtQuick
import QtQml.Models
// Deferred work of an object that is cancelled does not cancel its deferred destruction.
Item {
	id: root
	property var results: []
	property var one: null
	property bool all: true
	function log(s) { results.push(String(s)) }
	Component { id: c; Loader { sourceComponent: Item { } Component.onDestruction: root.log("loader destroyed") } }
	Component { id: plain; Loader { sourceComponent: Item { } } }
	Component { id: slow; Loader { asynchronous: true; sourceComponent: Item { } Component.onDestruction: root.log("async loader destroyed") } }
	Component { id: held; Item { property alias b: b; property int v: 0; Binding on v { id: b; delayed: true; value: 3 } Component.onDestruction: root.log("binding destroyed") } }
	property var late: null
	Item { id: box; property bool armed: false; onChildrenChanged: if (armed && root.late) root.late.active = false }
	ListModel { id: m; ListElement { on: true } ListElement { on: true } }
	Item { Repeater { model: m; delegate: Loader { active: root.all; sourceComponent: Item { } Component.onDestruction: root.log("delegate destroyed") } } }
	Timer {
		interval: 40; running: true
		onTriggered: {
			root.one = c.createObject(root)
			root.one.destroy()
			root.one.active = false
			root.late = plain.createObject(box)
			box.armed = true
			root.late.destroy()
			const s = slow.createObject(root)
			s.destroy()
			s.active = false
			s.active = true
			const h = held.createObject(root)
			h.destroy()
			h.b.destroy()
		}
	}
	Timer { interval: 100; running: true; onTriggered: { root.log(root.one === null); m.remove(0); root.all = false } }
	Timer { interval: 200; running: true; onTriggered: root.log("done") }
}
