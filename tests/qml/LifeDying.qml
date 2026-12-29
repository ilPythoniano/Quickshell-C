// run: 350
import QtQuick
// What is given to an object while it is being destroyed goes away with it.
Item {
	id: root
	property var results: []
	property var dying: null
	property var kid: null
	property var item: null
	function log(s) { results.push(String(s)) }
	Component { id: c; Item { } }
	Component { id: q; QtObject { } }
	Component { id: d; Item { id: me; Component.onDestruction: { root.kid = q.createObject(me); root.item = c.createObject(me); root.log("in destruction " + (root.kid !== null) + " " + (root.item !== null)) } } }
	Item { id: loose }
	Item { id: p; width: 10 }
	Item { id: ch; property bool armed: false; onParentChanged: if (armed) { armed = false; anchors.left = root.dying.right; root.log("anchored") } }
	Item {
		id: box
		property int step: 0
		onChildrenChanged: {
			if (step === 1) { step = 0; root.kid = q.createObject(root.dying); root.log("made " + (root.kid !== null)) }
			if (step === 2) { step = 0; loose.parent = root.dying; root.log("moved") }
		}
	}
	function kill(step) { root.dying = c.createObject(box); box.step = step; root.dying.destroy() }
	Timer { interval: 30; running: true; onTriggered: d.createObject(root).destroy() }
	Timer { interval: 60; running: true; onTriggered: { root.log((root.kid === null) + " " + (root.item === null)); root.kill(1) } }
	Timer { interval: 100; running: true; onTriggered: { root.log(root.kid === null); root.kill(2) } }
	Timer { interval: 140; running: true; onTriggered: { root.log(loose.parent); loose.x = 5; loose.parent = root } }
	Timer { interval: 180; running: true; onTriggered: { root.dying = p; ch.parent = p; ch.armed = true; p.destroy() } }
	Timer { interval: 230; running: true; onTriggered: { ch.anchors.left = undefined; root.log(ch.parent); root.log("done") } }
}
