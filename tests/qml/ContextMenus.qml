// Right presses, driven by tests/test_controls.c. What it says was recorded from Qt.
import QtQuick
import QtQuick.Controls
Item {
	id: root
	width: 400; height: 400
	property string log
	function say(s) { log += s + " " }
	Menu { id: shared; objectName: "shared"; MenuItem { text: "a" } onAboutToShow: root.say("show " + (parent ? parent.objectName : "none") + " " + Math.round(x) + "," + Math.round(y)) }
	Item { objectName: "a"; width: 100; height: 40; ContextMenu.menu: shared }
	Item { objectName: "b"; y: 40; width: 100; height: 40; ContextMenu.menu: shared; ContextMenu.onRequested: p => root.say("req " + p.x + "," + p.y) }
	Item { objectName: "c"; y: 80; width: 100; height: 40; ContextMenu.onRequested: p => root.say("creq " + p.x + "," + p.y) ; Rectangle { width: 50; height: 40 } }
	Item { objectName: "d"; y: 120; width: 100; height: 40; ContextMenu.menu: shared; MouseArea { anchors.fill: parent; acceptedButtons: Qt.RightButton; onPressed: root.say("ma") } }
	Item { objectName: "e"; y: 160; width: 100; height: 40; ContextMenu.menu: shared; TapHandler { acceptedButtons: Qt.RightButton; onTapped: root.say("tap") } }
	Item { objectName: "f"; y: 200; width: 100; height: 40; ContextMenu.menu: shared; Item { objectName: "g"; width: 50; height: 40; ContextMenu.onRequested: root.say("inner") } }
	Button { objectName: "h"; y: 240; width: 100; height: 40; ContextMenu.menu: shared; onPressed: root.say("bp") }
	TextField { id: tf; objectName: "i"; y: 280; width: 100; height: 40; text: "hello" }
	TextField { id: tg; objectName: "j"; y: 320; width: 100; height: 40; text: "hello"; ContextMenu.menu: null }
	Item { id: k; objectName: "k"; y: 360; width: 100; height: 40; enabled: false; ContextMenu.menu: shared }
	function slash() { say("/") }
	function shown(i) { const m = i == 7 ? tf.ContextMenu.menu : i == 8 ? tg.ContextMenu.menu : shared; const r = m ? m.visible + " " + m.count : "null"; if (m) m.close(); log += "| " + r }
	function entries() { const m = tf.ContextMenu.menu; let t = []; for (let q = 0; q < m.count; q++) t.push((m.itemAt(q).text ?? "-") + (m.itemAt(q).enabled ? "+" : "")); log = t.join() }
}
