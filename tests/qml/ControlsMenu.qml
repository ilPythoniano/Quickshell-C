// run: 500
import QtQuick
import QtQuick.Controls.Fusion
Item {
	id: top
	width: 800
	height: 600
	property var results: []
	property var log: []
	Action { id: a1; text: "One"; icon.name: "none"; onTriggered: s => top.log.push("a1 " + (s ? s.text : s)) }
	Action { id: a2; text: "Two"; checkable: true; onToggled: top.log.push("a2 toggled " + checked); onTriggered: top.log.push("a2") }
	ActionGroup { id: ag; onTriggered: a => top.log.push("group " + a.text); Action { id: g1; text: "G1"; checkable: true; checked: true } Action { id: g2; text: "G2"; checkable: true } }
	Action { id: g3; text: "G3"; checkable: true; ActionGroup.group: ag }
	Button { id: b1; action: a1; onClicked: top.log.push("b1") }
	Button { id: b2; action: a2; text: "Own" }
	ToolButton { id: b3; action: a2 }
	Button { id: b4; action: g2 }
	Item {
		x: 100; y: 100; width: 300; height: 200
		Menu {
			id: menu
			title: "M"
			MenuItem { id: m1; text: "Hello"; onTriggered: top.log.push("m1") }
			Action { text: "Act"; onTriggered: top.log.push("act") }
			MenuSeparator { id: sep }
			MenuItem { id: m2; text: "Check"; checkable: true }
			Menu { id: sub; title: "Sub"; MenuItem { id: s1; text: "Deep"; onTriggered: top.log.push("s1") } Action { text: "Deeper" } }
			MenuItem { action: a2 }
			onOpened: top.log.push("opened")
			onClosed: top.log.push("closed")
		}
		Menu { id: m0 }
		Menu { id: wide; MenuItem { text: "a very long entry that is certainly wider than two hundred pixels" } }
		Menu { id: rep; Repeater { model: 3; MenuItem { required property int index; text: "r" + index } } MenuItem { text: "last" } }
	}
	MenuItem { id: lone; text: "Hello" }
	MenuItem { id: lone2; text: "Hello"; indicator: Rectangle { implicitWidth: 10; implicitHeight: 40 } contentItem: Item { implicitWidth: 20; implicitHeight: 5 } }
	Component { id: more; MenuItem { text: "more" } }
	Popup { id: pop; contentWidth: 120; contentHeight: 30 }
	Popup { id: pop2; Rectangle { implicitWidth: 40; implicitHeight: 30 } }
	Popup { id: pop3; parent: Overlay.overlay; anchors.centerIn: Overlay.overlay; width: 100; height: 50; modal: true; Overlay.modal: Rectangle { objectName: "shade" } }
	Button { id: ab }
	function d(n, o, a) {
		let r = n
		for (let k of a) {
			let v = o
			for (let q of k.split(".")) v = v[q]
			r += " " + k + "=" + (typeof v === "number" ? Math.round(v * 100) / 100 : v)
		}
		results.push(r)
	}
	function said(n) { results.push(n + ": " + log.join(", ")); log = [] }
	function names(m) { let r = []; for (let i = 0; i < m.count; i++) { let k = m.itemAt(i); r.push(k.text === undefined ? "-" : k.text) } return r.join() }
	Timer { interval: 40; running: true; onTriggered: { top.first(); two.start() } }
	Timer { id: two; interval: 100; onTriggered: { top.second(); three.start(); wide.popup(Qt.point(5, 6)) } }
	Timer { id: three; interval: 100; onTriggered: top.third() }
	function first() {
		let but = ["text", "checkable", "checked", "enabled", "icon.name"]
		d("a1", a1, but); d("b1", b1, but); d("b2", b2, but); d("b3", b3, but); d("b4", b4, but)
		b1.click(); said("b1 click")
		a1.trigger(); said("a1 trigger")
		b2.click(); said("b2 click"); d("a2", a2, ["checked"]); d("b3", b3, ["checked"])
		a2.trigger(b1); said("a2 trigger"); d("b2", b2, ["checked"])
		a2.toggle(); said("a2 toggle"); d("b2", b2, ["checked"])
		a2.enabled = false; d("b2", b2, ["enabled"]); a2.trigger(); said("disabled"); a2.enabled = true
		a2.text = "Zwei"; d("b2", b2, ["text"]); d("b3", b3, ["text"])
		b3.action = null; d("b3 none", b3, ["text"])
		d("ag", ag, ["exclusive", "enabled", "checkedAction.text"]); results.push(ag.actions.length)
		g2.trigger(); said("g2"); d("ag", ag, ["checkedAction.text"]); d("g1", g1, ["checked"]); d("b4", b4, ["checked"])
		g3.checked = true; d("ag", ag, ["checkedAction.text"]); d("g2", g2, ["checked"])
		g3.trigger(); said("g3 again"); d("g3", g3, ["checked"])
		ag.enabled = false; d("b4", b4, ["enabled"])
		results.push(names(menu), names(m0), names(rep))
		d("menu", menu, ["count", "title", "currentIndex", "cascade", "overlap", "margins", "padding", "visible", "implicitWidth", "focus", "modal", "dim"])
		d("m0", m0, ["count", "implicitWidth", "implicitHeight"])
		results.push([menu.actionAt(1).text, menu.menuAt(4) === sub, menu.menuAt(0) === null, menu.itemAt(9) === null, menu.itemAt(4).subMenu === sub, m1.menu === menu].join())
		let item = ["implicitWidth", "implicitHeight", "padding", "spacing", "highlighted", "checkable", "indicator.x", "indicator.y", "contentItem.implicitWidth", "subMenu", "menu"]
		d("lone", lone, item); d("lone2", lone2, item)
		d("pop", pop, ["implicitWidth", "implicitHeight", "contentWidth", "contentHeight"]); d("pop2", pop2, ["implicitWidth", "implicitHeight", "contentWidth", "contentHeight"])
		d("ab", ab, ["autoRepeat", "autoRepeatDelay", "autoRepeatInterval", "pressX", "pressY", "action"])
		menu.popup(20, 30); said("popup")
	}
	function second() {
		said("later")
		d("menu", menu, ["visible", "opened", "x", "y", "width", "height", "currentIndex", "contentItem.width"])
		d("m1", m1, ["x", "y", "width", "height", "highlighted"]); d("sep", sep, ["y", "width", "height"]); d("m2", m2, ["y", "width", "height", "implicitHeight"])
		menu.currentIndex = 0; d("m1", m1, ["highlighted"])
		results.push([Overlay.overlay.width, Overlay.overlay.height, pop3.parent === Overlay.overlay].join())
		menu.addItem(more.createObject(top)); menu.insertItem(1, more.createObject(top)); results.push(names(menu))
		menu.removeItem(menu.itemAt(0)); results.push(names(menu)); let t = menu.takeItem(0); results.push(names(menu), t.text)
		menu.addAction(a1); menu.removeMenu(sub); results.push(names(menu))
		menu.popup(more.createObject === undefined ? null : top, 7, 8); d("menu", menu, ["x", "y"])
		m2.click(); said("m2"); d("m2", m2, ["checked"])
	}
	function third() {
		said("end"); d("wide", wide, ["x", "y", "width", "height"]); rep.open(); d("rep", rep, ["count", "height"]); d("menu", menu, ["visible", "currentIndex"])
		menu.dismiss(); said("dismiss")
	}
}
