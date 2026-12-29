// run: 200
import QtQuick
// cursorDelegate of TextEdit and TextInput: when it is made and destroyed, and that it follows the cursor.
Item {
	id: root
	width: 400; height: 300
	property var results: []
	property var log: []
	property alias edit: e
	property Item made
	component Cur: Rectangle { objectName: "cd"; width: 3; height: 2; Component.onCompleted: { root.log.push("new"); root.made = this } Component.onDestruction: root.log.push("gone") }
	TextEdit { id: e; cursorVisible: true; width: 200; height: 80; padding: 3; text: "ab\ncdef"; cursorDelegate: Cur {} }
	TextEdit { id: f; y: 100; width: 200; height: 80; text: "other"; cursorDelegate: Cur {} }
	TextInput { id: i; y: 200; width: 200; text: "input"; cursorDelegate: Cur {} }
	function d(n, e) {
		const c = Array.from(e.children).filter(x => x.objectName == "cd"), r = e.cursorRectangle
		results.push(n + ": " + JSON.stringify(c.map(x => [x.x == r.x, x.y == r.y, x.height == r.height, x.x > 3, x.width, x.visible]).concat([c.length, e.cursorVisible, e.cursorPosition, log.join()])))
		log = []
	}
	Timer { interval: 30; running: true; onTriggered: {
		root.d("start", e); root.d("start f", f); root.d("start i", i)
		e.cursorPosition = 3; root.d("line 2", e); e.cursorPosition = 7; root.d("end", e)
		e.cursorVisible = false; root.d("hidden", e); e.cursorVisible = true; root.d("shown", e)
		e.readOnly = true; root.d("read only", e); e.readOnly = false; root.d("writable", e)
		f.cursorVisible = true; root.d("f shown", f); i.cursorVisible = true; root.d("input", i); i.cursorPosition = 0; root.d("input 0", i); i.cursorVisible = false; root.d("input hidden", i)
		e.font.pixelSize = 30; root.d("bigger", e); e.text = "x"; root.d("text", e); e.cursorDelegate = null; next.start()
	} }
	Timer { id: next; interval: 30; onTriggered: { root.d("none", e); } }
}
