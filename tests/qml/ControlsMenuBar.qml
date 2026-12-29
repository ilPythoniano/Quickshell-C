// run: 500
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Fusion as F
import QtQuick.Controls.Basic as B
import QtQuick.Templates as T
Item {
	id: root
	width: 800; height: 600
	property var results: []
	property int hits: 0
	function say(...a) { results.push(a.map(String).join(" ")) }
	MenuBar {
		id: b; width: 300
		Menu { id: f; title: "&File"; Action { text: "x" } }
		Menu { id: e; title: "Edit"; Action { text: "y" } }
		MenuBarItem { id: own; text: "own"; onTriggered: root.hits++ }
	}
	MenuBar { id: em }
	MenuBarItem { id: lone; text: "Lone" }
	MenuBar { id: given; delegate: MenuBarItem { padding: 10; property bool mine: true } Menu { title: "one" } }
	F.MenuBar { id: fu; F.Menu { title: "f" } }
	T.MenuBar { id: te }
	T.MenuBarItem { id: ti }
	Menu { id: g; title: "Go" }
	Component { id: h0; Menu { title: "Zero" } }
	Component.onCompleted: { say("at", b.count, b.menus.length, f.visible) }
	Timer { interval: 40; running: true; onTriggered: {
		say(b.implicitWidth, b.implicitHeight, b.height, b.padding, b.spacing, b.focusPolicy, b.hoverEnabled, b.activeFocusOnTab, b.implicitContentWidth, b.implicitContentHeight, b.implicitBackgroundWidth, b.implicitBackgroundHeight, b.currentIndex, b.currentItem === b.itemAt(0))
		say("empty", em.implicitWidth, em.implicitHeight, em.count, em.currentIndex, em.currentItem)
		for (let k of [b.itemAt(0), b.itemAt(1), b.itemAt(2), lone]) say(k.text, k.x, k.y, k.width, k.height, k.implicitHeight, k.padding, k.topPadding, k.focusPolicy, k.hoverEnabled, k.enabled, k.menu !== null, k.menuBar === b, k.highlighted, k.implicitBackgroundWidth, k.implicitBackgroundHeight, k.activeFocusOnTab)
		say(f.parent === b.itemAt(0), f.x, f.closePolicy, f.margins, f.focus, f.modal, f.width)
		say(b.menuAt(0) === f, b.menuAt(1) === e, b.menuAt(2), b.menuAt(9), b.contentChildren.length)
		say("given", given.itemAt(0).mine, given.itemAt(0).text, given.height, fu.count, fu.itemAt(0).text, te.count, ti.padding >= 0)
		b.addMenu(g); say("add", b.count, b.menus.length, b.menuAt(3) === g, g.parent === b.itemAt(3))
		b.insertMenu(0, h0.createObject(root)); say("insert", b.count, b.menuAt(0).title, b.itemAt(0).text, b.currentIndex)
		let k = b.takeMenu(0); say("take", b.count, k.title, b.currentIndex); b.removeMenu(g); say("remove", b.count, b.menus.length)
		say(b.takeMenu(2), b.count)
		e.title = "Other"; say(b.itemAt(1).text)
		f.open(); say("open", f.visible, f.opened, b.currentIndex, b.itemAt(0).highlighted, b.itemAt(0).down, f.x, f.y, f.currentIndex)
	} }
	Timer { interval: 120; running: true; onTriggered: { f.close(); b.itemAt(0).triggered(); say("triggered", f.visible, b.currentIndex, b.itemAt(0).highlighted, f.y) } }
	Timer { interval: 180; running: true; onTriggered: { b.itemAt(1).triggered(); say("other", f.visible, e.visible, b.itemAt(0).highlighted, b.itemAt(1).highlighted) } }
	Timer { interval: 240; running: true; onTriggered: { b.itemAt(1).triggered(); say("again", f.visible, e.visible, b.itemAt(1).highlighted) } }
	Timer { interval: 300; running: true; onTriggered: { b.itemAt(1).triggered(); say("third", e.visible, b.itemAt(1).highlighted); e.dismiss() } }
	Timer { interval: 360; running: true; onTriggered: { say("end", e.visible, b.currentIndex, b.itemAt(1).highlighted); own.triggered(); say(own.highlighted, root.hits); own.click(); say(own.highlighted, root.hits) } }
}
