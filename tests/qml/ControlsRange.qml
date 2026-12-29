// run: 400
import QtQuick
import QtQuick.Controls.Fusion
Item {
	id: top
	width: 800
	height: 600
	property var results: []
	BusyIndicator { id: busy }
	BusyIndicator { id: busy2; running: false; contentItem: Rectangle { implicitWidth: 11; implicitHeight: 12 } }
	RangeSlider { id: rs; property int n: 0; first.onMoved: n++; second.onValueChanged: n += 10 }
	RangeSlider { id: rs2; from: 10; to: 20; first.value: 12; second.value: 17; stepSize: 2; width: 213; height: 40 }
	RangeSlider { id: rs3; orientation: Qt.Vertical; from: 0; to: 10; first.value: 8; second.value: 5 }
	RangeSlider { id: rs4; from: 10; to: 0; first.value: 9; second.value: 3 }
	RangeSlider { id: rs5; width: 100; padding: 3; first.handle: Rectangle { id: h5; implicitWidth: 20; implicitHeight: 30 } second.handle: Rectangle { implicitWidth: 10; implicitHeight: 12 } background: Rectangle { implicitWidth: 50; implicitHeight: 4 } }
	RangeSlider { id: rs6; to: 100; first.value: -5; second.value: 200 }
	Dial { id: di }
	Dial { id: di2; from: 10; to: 20; value: 15; stepSize: 3; property int n: 0; onMoved: n++ }
	Dial { id: di3; from: 0; to: 1; value: 1; wrap: true; stepSize: 0.25; property int n: 0; onWrapped: d => n += 10 + d }
	Dial { id: di4; value: 4; startAngle: 0; endAngle: 90; handle: Rectangle { implicitWidth: 7; implicitHeight: 9 } background: Rectangle { implicitWidth: 44; implicitHeight: 33 } }
	DelayButton { id: de; text: "Hello"; delay: 100; property int n: 0; onActivated: n++ }
	DelayButton { id: de2 }
	DelayButton { id: de3; checked: true; delay: 100; property int n: 0; onActivated: n++ }
	CheckDelegate { id: cd; text: "Hello" }
	CheckDelegate { id: cd1; tristate: true; checkState: Qt.PartiallyChecked; width: 200 }
	CheckDelegate { id: cd2; text: "Hello"; indicator: Rectangle { implicitWidth: 60; implicitHeight: 30 } }
	RadioDelegate { id: rd; text: "Hello"; checked: true }
	RadioDelegate { id: rd2; text: "Hello"; highlighted: true; width: 150 }
	SwitchDelegate { id: sd; text: "Hello"; checked: true }
	SwitchDelegate { id: sd2; width: 200 }
	PageIndicator { id: pi; count: 3; currentIndex: 1 }
	PageIndicator { id: pi2; count: 2; spacing: 10; delegate: Rectangle { implicitWidth: 20; implicitHeight: 8 } }
	PageIndicator { id: pi0 }
	Flickable { id: fl; width: 100; height: 50; contentWidth: 200; contentHeight: 500; contentY: 100; ScrollIndicator.vertical: ScrollIndicator { id: si } ScrollIndicator.horizontal: ScrollIndicator { id: sh } }
	ScrollIndicator { id: s0 }
	ComboBox { id: c0; model: ["a", "a rather long entry in this box", "b"] }
	ComboBox { id: c1; model: ["a", "a rather long entry in this box", "b"]; implicitContentWidthPolicy: ComboBox.WidestText }
	ComboBox { id: c2; model: ["a", "a rather long entry in this box", "b"]; implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted }
	ComboBox { id: c3; model: ["a", "b"]; implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted }
	function d(n, o, a) {
		let r = n
		for (let k of a) {
			let v = o
			for (let q of k.split(".")) v = v[q]
			r += " " + k + "=" + (typeof v === "number" ? Math.round(v * 100) / 100 : v)
		}
		results.push(r)
	}
	Component.onCompleted: { de3.click(); later.start() }
	Timer { id: later; interval: 200; onTriggered: top.report() }
	function report() {
		let size = ["implicitWidth", "implicitHeight", "width", "height", "padding"]
		d("busy", busy, size.concat("running", "contentItem.opacity", "contentItem.width"))
		d("busy2", busy2, size.concat("running", "contentItem.width"))
		let rng = size.concat("from", "to", "stepSize", "snapMode", "live", "horizontal", "vertical", "first.value", "second.value", "first.position", "second.position", "first.visualPosition", "second.visualPosition", "first.handle.x", "first.handle.y", "second.handle.x", "second.handle.y", "first.implicitHandleWidth", "first.pressed", "availableWidth", "background.x", "background.y", "background.width", "background.height")
		d("rs", rs, rng.concat("n")); d("rs2", rs2, rng); d("rs3", rs3, rng); d("rs4", rs4, rng); d("rs5", rs5, rng); d("rs6", rs6, rng)
		rs2.first.increase(); d("rs2+", rs2, rng.slice(11))
		rs2.first.increase(); rs2.first.increase(); rs2.second.decrease(); d("rs2++", rs2, ["first.value", "second.value"])
		rs2.setValues(19, 11); d("rs2 set", rs2, ["first.value", "second.value"])
		rs.first.value = 0.4; rs.second.value = 0.2; d("rs set", rs, ["first.value", "second.value"])
		rs.to = 0.3; d("rs to", rs, ["first.value", "second.value"])
		let dia = size.concat("from", "to", "value", "position", "angle", "startAngle", "endAngle", "stepSize", "snapMode", "inputMode", "wrap", "live", "pressed")
		d("di", di, dia.concat("handle.width")); d("di2", di2, dia); d("di3", di3, dia); d("di4", di4, dia.concat("handle.width", "handle.height"))
		di2.increase(); di2.increase(); di3.increase(); di.decrease(); di4.decrease()
		d("di2+", di2, ["value", "angle", "n"]); d("di3+", di3, ["value", "n"]); d("di-", di, ["value"]); d("di4-", di4, ["value"])
		di3.decrease(); d("di3-", di3, ["value", "n"])
		di2.value = 50; d("di2 set", di2, ["value"])
		let but = size.concat("checked", "checkable", "text", "spacing", "implicitIndicatorWidth", "implicitContentWidth", "implicitContentHeight")
		let del = but.concat("highlighted", "indicator.x", "indicator.y", "autoExclusive")
		d("de", de, size.concat("checked", "checkable", "progress", "delay", "n", "implicitContentWidth"))
		d("de2", de2, size.concat("delay", "progress", "implicitContentHeight"))
		d("de3", de3, ["checked", "progress", "n"])
		de.click(); d("de click", de, ["checked"])
		d("cd", cd, del.concat("tristate", "checkState")); d("cd1", cd1, del.concat("tristate", "checkState")); d("cd2", cd2, del)
		cd1.click(); d("cd1 click", cd1, ["checked", "checkState"])
		d("rd", rd, del); d("rd2", rd2, del)
		rd2.click(); d("rd click", rd, ["checked"])
		d("sd", sd, del.concat("position", "visualPosition")); d("sd2", sd2, del.concat("position"))
		d("pi", pi, size.concat("spacing", "count", "currentIndex", "interactive")); d("pi2", pi2, size); d("pi0", pi0, size.concat("currentIndex"))
		let sc = size.concat("x", "y", "size", "position", "active", "orientation", "horizontal", "vertical", "minimumSize", "visualSize", "visualPosition")
		d("si", si, sc); d("sh", sh, sc); d("s0", s0, sc)
		d("c0", c0, ["implicitWidth", "implicitContentWidthPolicy"]); d("c1", c1, ["implicitWidth", "implicitContentWidthPolicy"]); d("c2", c2, ["implicitWidth", "implicitContentWidthPolicy"]); d("c3", c3, ["implicitWidth"])
		c1.model = ["short"]; c2.model = ["short"]
		d("c1 short", c1, ["implicitWidth"]); d("c2 short", c2, ["implicitWidth"])
		results.push([ComboBox.ContentItemImplicitWidth, ComboBox.WidestText, ComboBox.WidestTextWhenCompleted, Dial.Circular, Dial.Horizontal, Dial.Vertical, RangeSlider.SnapAlways, Dial.SnapOnRelease].join())
	}
}
