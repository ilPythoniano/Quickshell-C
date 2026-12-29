// run: 200
import QtQuick
import QtQuick.Controls.Fusion
Item {
	id: top
	width: 800
	height: 600
	property var results: []
	property bool want: true
	Switch { id: sw; text: "Hello"; property int n: 0; onToggled: n++ }
	Switch { id: sw0; checked: top.want }
	Switch { id: swc; indicator: Rectangle { implicitWidth: 60; implicitHeight: 30 } contentItem: Item { implicitWidth: 100; implicitHeight: 5 } background: Rectangle { implicitWidth: 10; implicitHeight: 50 } }
	ProgressBar { id: pb; from: 10; to: 20; value: 14; width: 200 }
	ProgressBar { id: pi; indeterminate: true }
	ProgressBar { id: pr; from: 1; to: 0; value: 0.25 }
	ProgressBar { id: po; value: 7; padding: 3; contentItem: Item { implicitWidth: 300; implicitHeight: 9 } background: Rectangle { implicitWidth: 20; implicitHeight: 4 } }
	Item {
		RadioButton { id: r1; text: "Hello"; checked: true; property int n: 0; onToggled: n++; onClicked: n += 10 }
		RadioButton { id: r2; property int n: 0; onToggled: n++; onClicked: n += 10 }
		RadioButton { id: r3; autoExclusive: false; checked: true }
	}
	Item { RadioButton { id: alone } }
	ButtonGroup { id: g; property int n: 0; onClicked: b => { if (b === g2) n++ } }
	Item { RadioButton { id: g1; ButtonGroup.group: g; checked: true } }
	Item { Button { id: g2; checkable: true; ButtonGroup.group: g } }
	ButtonGroup { id: h; buttons: col.children; exclusive: false }
	Column { id: col; CheckBox { id: h1; checked: true } CheckBox { id: h2 } }
	Pane { id: p; Rectangle { implicitWidth: 50; implicitHeight: 40 } }
	Pane { id: p2; padding: 5; topPadding: 20; width: 100; height: 90; Rectangle { id: pin; anchors.fill: parent } Item {} }
	Pane { id: p3; contentItem: Rectangle { implicitWidth: 33; implicitHeight: 44 } background: Rectangle { implicitWidth: 80; implicitHeight: 10 } }
	Pane { id: p4; contentWidth: 120; contentHeight: 30; Item {} }
	Frame { id: fr; Column { Rectangle { width: 30; height: 20 } Rectangle { width: 40; height: 20 } } }
	ToolButton { id: tb; text: "Hello" }
	ToolButton { id: tb0 }
	RoundButton { id: rb; text: "+" }
	RoundButton { id: rb2; width: 60; height: 40 }
	RoundButton { id: rb3; radius: 5; flat: true }
	Button { id: b0 }
	function d(n, o, a) {
		let r = n
		for (let k of a) {
			let v = o
			for (let q of k.split(".")) v = v[q]
			r += " " + k + "=" + (typeof v === "number" ? Math.round(v * 100) / 100 : v)
		}
		results.push(r)
	}
	Timer { interval: 40; running: true; onTriggered: top.report() }
	function radio(n) { results.push(n + " " + [r1, r2, r3, alone, g1, g2].map(b => b.checked) + " n " + r1.n + " " + r2.n + " " + g.n) }
	function report() {
		let size = ["implicitWidth", "implicitHeight", "padding", "spacing"]
		d("switch", sw, size.concat(["checked", "checkable", "position", "visualPosition", "indicator.x", "indicator.y", "indicator.width", "indicator.height", "contentItem.x", "contentItem.width"]))
		sw.click(); d("switch on", sw, ["checked", "position", "visualPosition", "n"]); sw.toggle(); d("switch toggle", sw, ["checked", "n"])
		d("switch bare", sw0, ["implicitWidth", "implicitHeight", "checked", "position", "indicator.x"]); want = false; d("bound", sw0, ["checked"])
		d("switch own", swc, ["implicitWidth", "implicitHeight", "indicator.width", "implicitIndicatorWidth", "contentItem.width", "background.height"])
		d("progress", pb, size.concat(["position", "visualPosition", "indeterminate", "contentItem.width", "contentItem.height", "background.width"]))
		pb.value = 50; d("progress over", pb, ["value", "position"])
		d("indeterminate", pi, ["indeterminate", "position", "from", "to", "value"]); d("reverse", pr, ["position", "value"])
		d("progress own", po, ["implicitWidth", "implicitHeight", "contentItem.x", "contentItem.width", "value", "position"])
		d("radio", r1, size.concat(["autoExclusive", "indicator.x", "indicator.y", "indicator.width", "contentItem.width"])); d("radio bare", r2, ["implicitWidth", "implicitHeight"])
		radio("start"); r2.click(); radio("r2"); r2.click(); radio("again"); r3.click(); radio("r3"); r1.checked = true; radio("set r1"); r1.toggle(); radio("toggle r1"); alone.click(); alone.click(); radio("alone")
		g2.click(); radio("g2"); results.push("group " + (g.checkedButton === g2) + " " + g.buttons.length + " " + g.checkState)
		g.checkedButton = g1; radio("g1"); g1.checked = false; results.push("group " + (g.checkedButton === g1) + g1.checked)
		results.push("free " + h.buttons.length + " " + h.checkState + " " + h1.checked); h2.click(); results.push("free " + h.checkState + " " + h1.checked + " " + h2.checked)
		d("pane", p, size.concat(["contentWidth", "contentHeight", "implicitContentWidth"])); d("pane2", p2, ["implicitWidth", "implicitHeight", "contentItem.x", "contentItem.y", "availableWidth"]); d("inner", pin, ["width", "height"])
		d("pane3", p3, ["implicitWidth", "implicitHeight", "contentItem.width", "contentWidth"]); d("pane4", p4, ["implicitWidth", "implicitHeight"]); d("frame", fr, size.concat(["contentWidth"]))
		d("tool", tb, size.concat(["flat", "background.visible", "contentItem.width"])); d("tool bare", tb0, ["implicitWidth", "implicitHeight"])
		d("round", rb, size.concat(["radius", "flat"])); d("round2", rb2, ["radius", "implicitWidth", "implicitHeight"]); d("round3", rb3, ["radius", "background.visible"]); d("button bare", b0, ["implicitWidth", "implicitHeight"])
	}
}
