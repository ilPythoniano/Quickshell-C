// run: 200
import QtQuick
import QtQuick.Controls.Fusion
Item {
	id: top
	width: 800
	height: 600
	property var results: []
	property real vol: 0.25
	Button { id: b; text: "Hello"; onClicked: n++; property int n: 0 }
	Button { id: b2; text: "x"; checkable: true; leftPadding: 20; font.pixelSize: 20; width: 200; height: 50 }
	Button { id: own; contentItem: Item { implicitWidth: 200; implicitHeight: 40 } background: Rectangle { implicitWidth: 10; implicitHeight: 10 } }
	CheckBox { id: c; text: "Hello" }
	CheckBox { id: c0; tristate: true; checkState: Qt.PartiallyChecked }
	Slider { id: s; from: 0; to: 10; value: 4; width: 213 }
	Slider { id: sv; orientation: Qt.Vertical }
	Slider { id: st; value: top.vol; stepSize: 0.25 }
	Flickable { id: f; width: 100; height: 100; contentHeight: 400; contentWidth: 100; ScrollBar.vertical: ScrollBar { id: bar } }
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
	function report() {
		d("button", b, ["implicitWidth", "implicitHeight", "padding", "leftPadding", "spacing", "checked", "down", "flat", "highlighted", "contentItem.x", "contentItem.width", "background.width", "background.height"])
		d("button2", b2, ["leftPadding", "topPadding", "availableWidth", "availableHeight", "contentItem.x", "contentItem.width", "contentItem.height", "contentItem.font.pixelSize", "background.width"])
		d("custom", own, ["implicitWidth", "implicitHeight", "contentItem.width", "background.width", "background.height"])
		b.click(); b2.click(); d("click", b, ["n"]); d("click2", b2, ["checked"]); b2.toggle(); d("toggle", b2, ["checked"])
		d("check", c, ["implicitWidth", "implicitHeight", "checked", "checkState", "tristate", "indicator.width", "indicator.x", "indicator.y"])
		c.click(); d("check on", c, ["checked", "checkState"])
		d("tri", c0, ["implicitWidth", "checked", "checkState"]); c0.click(); d("tri next", c0, ["checked", "checkState"]); c0.click(); d("tri next", c0, ["checked", "checkState"])
		d("slider", s, ["implicitWidth", "implicitHeight", "position", "visualPosition", "handle.x", "handle.y", "background.width", "background.height", "background.y", "horizontal"])
		d("vertical", sv, ["implicitWidth", "implicitHeight", "visualPosition", "handle.y", "background.x"])
		st.increase(); d("increase", st, ["value"]); vol = 0; d("still bound", st, ["value"]); st.decrease(); d("decrease", st, ["value"])
		f.contentY = 150
		d("bar", bar, ["orientation", "size", "position", "x", "width", "height", "implicitWidth", "visualSize", "visualPosition", "policy"])
		results.push("enums " + ScrollBar.AlwaysOn + " " + Slider.SnapOnRelease + " " + (f.ScrollBar.vertical === bar))
	}
}
