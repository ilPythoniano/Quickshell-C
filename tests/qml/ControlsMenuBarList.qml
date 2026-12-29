import QtQuick
import QtQuick.Controls
Item {
	id: top
	width: 400; height: 300
	property var results: []
	function show(n, b) { let t = []; for (let i = 0; i < b.menus.length; i++) t.push(b.menus[i] ? b.menus[i].title : "none"); results.push(n + " " + b.count + " " + b.menus.length + " " + t.join(",") + " " + b.contentChildren.map(k => k.text).join(",")) }
	MenuBar { id: a; menus: [Menu { title: "one" }, Menu { title: "two" }] }
	MenuBar { id: b; menus: Menu { title: "single" } }
	Menu { id: extra; title: "three" }
	Component.onCompleted: { show("a", a); show("b", b); a.addMenu(extra); show("added", a); a.takeMenu(0); show("taken", a); results.push(String(a.menuAt(0).title)) }
}
