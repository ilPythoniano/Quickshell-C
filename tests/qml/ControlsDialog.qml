// run: 500
import QtQuick
import QtQuick.Controls.Fusion
Item {
	id: top
	width: 800
	height: 600
	property var results: []
	property var log: []
	property int none: 0
	property int all: 0xffffc00
	Dialog { id: d0 }
	Dialog {
		id: d1; title: "Title"; standardButtons: Dialog.Ok | Dialog.Cancel; x: 10; y: 20; Rectangle { id: r1; implicitWidth: 150; implicitHeight: 60 }
		onAccepted: top.log.push("accepted " + result + visible); onRejected: top.log.push("rejected " + result); onClosed: top.log.push("closed"); onAboutToHide: top.log.push("hide")
	}
	Dialog { id: d2; standardButtons: Dialog.Yes | Dialog.No | Dialog.Apply | Dialog.Reset | Dialog.Discard | Dialog.Help; onApplied: top.log.push("applied"); onReset: top.log.push("reset"); onDiscarded: top.log.push("discarded"); onHelpRequested: top.log.push("help"); onAccepted: top.log.push("yes"); onRejected: top.log.push("no") }
	Dialog { id: d3; width: 300; height: 200; spacing: 4; header: Rectangle { implicitWidth: 50; implicitHeight: 30 } footer: Rectangle { implicitWidth: 50; implicitHeight: 20 } contentItem: Rectangle { implicitWidth: 10; implicitHeight: 10 } }
	DialogButtonBox { id: b0 }
	DialogButtonBox {
		id: b1; width: 400; standardButtons: DialogButtonBox.Save | DialogButtonBox.Close | DialogButtonBox.RestoreDefaults
		Button { id: own; text: "Own"; DialogButtonBox.buttonRole: DialogButtonBox.ActionRole }
		onAccepted: top.log.push("accepted"); onRejected: top.log.push("rejected"); onClicked: b => top.log.push("clicked " + b.text); onReset: top.log.push("reset")
	}
	DialogButtonBox { id: b2; width: 400; alignment: top.none; standardButtons: DialogButtonBox.Ok | DialogButtonBox.Cancel }
	DialogButtonBox { id: b3; width: 400; alignment: Qt.AlignLeft; standardButtons: top.all }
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
	function row(b) { let r = []; for (let i = 0; i < b.count; i++) r.push(b.itemAt(i)); return r.sort((p, q) => p.x - q.x).map(k => k.text + " " + Math.round(k.x) + "," + Math.round(k.y) + " " + Math.round(k.width) + "x" + Math.round(k.height)).join("; ") }
	Timer { interval: 40; running: true; onTriggered: { top.first(); two.start() } }
	Timer { id: two; interval: 100; onTriggered: { top.second(); three.start() } }
	Timer { id: three; interval: 100; onTriggered: top.third() }
	property var size: ["implicitWidth", "implicitHeight", "width", "height", "padding", "spacing"]
	function first() {
		d("b0", b0, size.concat("count", "position", "alignment", "standardButtons", "buttonLayout"))
		d("b1", b1, size.concat("count")); results.push(row(b1))
		d("b2", b2, size.concat("count")); results.push(row(b2))
		d("b3", b3, size.concat("count")); results.push(row(b3))
		b1.standardButton(DialogButtonBox.Save).click(); said("save")
		b1.standardButton(DialogButtonBox.RestoreDefaults).click(); own.click(); said("own")
		results.push("" + b1.standardButton(DialogButtonBox.Ok), "" + (own.DialogButtonBox.buttonBox === b1), own.DialogButtonBox.buttonRole)
		b1.standardButtons = DialogButtonBox.Ok; results.push(b1.count)
		d1.open(); d2.open(); d3.open()
	}
	function second() {
		let dia = size.concat("title", "standardButtons", "result", "visible", "modal", "focus", "closePolicy", "implicitHeaderWidth", "implicitHeaderHeight", "implicitFooterWidth", "implicitFooterHeight", "contentWidth", "contentHeight", "contentItem.x", "contentItem.y", "contentItem.width", "contentItem.height", "header.width", "footer.width", "footer.y")
		d("d0", d0, dia.slice(0, 11)); d("d1", d1, dia); d("d2", d2, dia); d("d3", d3, dia); d("r1", r1, ["width", "height"])
		for (let f of [Dialog.Apply, Dialog.Reset, Dialog.Discard, Dialog.Help]) d2.standardButton(f).click()
		said("d2"); d("d2", d2, ["visible"])
		d2.standardButton(Dialog.Yes).click(); d("d2", d2, ["visible", "result"])
		d1.standardButton(Dialog.Ok).click(); said("ok")
	}
	function third() {
		said("closed"); d("d1", d1, ["visible", "result"])
		d1.open(); d1.reject(); said("reject"); d1.open(); d1.done(7); d("d1", d1, ["result"]); said("seven")
		results.push([Dialog.Accepted, Dialog.Rejected, DialogButtonBox.Header, DialogButtonBox.Footer, DialogButtonBox.ApplyRole, DialogButtonBox.InvalidRole].join())
	}
}
