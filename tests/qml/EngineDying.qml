import QtQuick
// Handlers that interfere while an object is moved or destroyed; loaded by test_engine (the first two crash Qt).
Item {
	id: root
	property var results: []
	property int checks: 0
	property int tries: 0
	property var dying: null
	property var it: null
	function eq(got, want, what) { checks++; if (got !== want) results.push(what + ": " + got + ", not " + want) }
	Component { id: c; Item { } }
	Component { id: tap; TapHandler { } }
	Item { id: p }
	Item { id: ch; property bool armed: false; onParentChanged: if (armed && !parent && root.tries < 100) { root.tries++; parent = root.dying } }
	Item { id: x1 }
	Item { id: p2 }
	Item { id: old; property bool armed: false; onChildrenChanged: if (armed) { armed = false; root.it.parent = x1 } }
	Item { id: p3 }
	Item { id: old3; property bool armed: false; onChildrenChanged: if (armed) { armed = false; p3.parent = root.it } }
	Item { id: box; property bool armed: false; onChildrenChanged: if (armed) { armed = false; root.dying.data = [tap.createObject(null)]; root.tries = -1 } }
	function back() { // under the dying parent again
		dying = p
		ch.parent = p
		ch.armed = true
		p.destroy()
	}
	function moved() { // elsewhere while it changes parents
		eq(tries, 1, "tries to go back")
		eq(ch.parent, null, "parent after the old one died")
		ch.armed = false
		it = c.createObject(old)
		old.armed = true
		it.parent = p2
		eq(x1.children.length, 1, "children of the parent the handler chose")
		eq(p2.children.length, 0, "children of the other one")
		eq(it.parent, x1, "parent")
		it.destroy()
	}
	function given() {
		eq(x1.children.length, 0, "children after destruction")
		dying = c.createObject(box)
		box.armed = true
		dying.destroy()
	}
	function below() { // the new parent goes below the item
		eq(tries, -1, "handler of the box")
		it = c.createObject(old3)
		old3.armed = true
		it.parent = p3
		eq(it.parent, null, "parent that is a child")
		eq(p3.parent, it, "parent of the wanted parent")
		eq(p3.children.length, 0, "children of the wanted parent")
		it.destroy()
	}
	Timer { interval: 10; running: true; onTriggered: root.back() }
	Timer { interval: 20; running: true; onTriggered: root.moved() }
	Timer { interval: 30; running: true; onTriggered: root.given() }
	Timer { interval: 40; running: true; onTriggered: root.below() }
}
