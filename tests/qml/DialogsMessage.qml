// run: 500
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs

Item {
	id: root
	width: 640; height: 480
	property var results: []
	property var log: []
	function step(n) { results.push(n + ": " + log.join(" | ")); log = [] }
	component Spy: Connections {
		property string n
		function onVisibleChanged() { root.log.push(n + " visible " + target.visible) }
		function onResultChanged() { root.log.push(n + " result " + target.result) }
		function onAccepted() { root.log.push(n + " accepted " + target.visible + " " + target.result) }
		function onRejected() { root.log.push(n + " rejected " + target.visible + " " + target.result) }
	}
	function find(text) {
		let top = root
		while (top.parent) top = top.parent
		let seen = [top]
		for (let i = 0; i < seen.length; i++) {
			if (seen[i].text === text && seen[i].click && seen[i].visible) return seen[i]
			for (let k of seen[i].children) seen.push(k)
		}
		return null
	}
	function press(d, text) {
		d.open()
		let b = find(text)
		if (b) b.click()
		else log.push("no button " + text)
		step(text)
		if (d.visible) d.close(), step(text + " closed")
	}
	MessageDialog { id: m; popupType: Popup.Item; title: "Title"; text: "Text"; informativeText: "More"; onButtonClicked: (b, r) => root.log.push("clicked " + b + " " + r + " " + visible) }
	Spy { target: m; n: "m" }
	ColorDialog { id: c; popupType: Popup.Item; onSelectedColorChanged: root.log.push("color " + selectedColor) }
	Spy { target: c; n: "c" }
	function go() {
		m.open(); step("open"); m.open(); step("again"); m.accept(); step("accept")
		m.visible = true; step("shown"); m.reject(); step("reject")
		m.open(); m.close(); step("close"); m.open(); m.visible = false; step("hide")
		m.open(); m.done(7); step("done"); m.close(); step("not open")
		press(m, "OK")
		m.buttons = MessageDialog.Yes | MessageDialog.No | MessageDialog.Help | MessageDialog.Discard | MessageDialog.Apply | MessageDialog.Reset | MessageDialog.Retry | MessageDialog.Abort
		for (let t of ["Yes", "No", "Help", "Discard", "Apply", "Reset", "Retry", "Abort"]) press(m, t)
		m.open(); m.accept(); step("accept after")
		c.open(); step("open"); c.selectedColor = "blue"; step("blue"); c.accept(); step("accept")
		c.open(); c.selectedColor = "#00ff00"; c.close(); step("close " + c.selectedColor)
		press(c, "Cancel"); press(c, "OK"); results.push(String(c.selectedColor))
	}
	Timer { interval: 100; running: true; onTriggered: { try { root.go() } catch (e) { root.results.push(String(e)) } } }
}
