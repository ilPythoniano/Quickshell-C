// run: 250
import QtQuick
// Objects made without a parent end with the program, or before it when somebody says so.
Item {
	id: root
	property var results: []
	property var kept: null
	property var shown: null
	function log(s) { results.push(String(s)) }
	Component { id: c; Item { id: it; property int n: 0; property bool say: false; Timer { interval: 10; repeat: true; running: true; onTriggered: it.n++ } Component.onDestruction: if (say) root.log("destroyed") } }
	Component { id: again; QtObject { Component.onDestruction: again.createObject(null) } }
	Item { id: box }
	Component.onCompleted: {
		c.createObject(null)
		again.createObject(null)
		kept = c.createObject(null, {say: true})
		shown = c.createObject(null)
		shown.parent = box
		log("made " + (kept !== null) + " " + box.children.length)
	}
	Timer { interval: 100; running: true; onTriggered: { root.log(root.kept.n > 0); root.kept.destroy() } }
	Timer { interval: 150; running: true; onTriggered: { root.log(root.kept === null); root.log(root.shown.parent === box); root.log("done") } }
}
