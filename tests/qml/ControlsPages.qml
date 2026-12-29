// run: 700
import QtQuick
import QtQuick.Controls.Fusion
Item {
	id: root
	width: 800
	height: 600
	property var results: []
	property string log
	property int page: 1
	TabBar { id: t; width: 300; TabButton { id: t1; text: "One" } TabButton { id: t2; text: "Another" } TabButton { id: t3; text: "x"; width: 50 } }
	TabBar { id: tr; currentIndex: 2; Repeater { model: 3; TabButton { text: "Tab" + index } } }
	TabBar { id: te }
	SwipeView { id: s; width: 100; height: 80; currentIndex: root.page; Item { id: s1; implicitWidth: 20; implicitHeight: 30 } Item { id: s2 } Item { id: s3 } }
	SwipeView { id: sv; orientation: Qt.Vertical; interactive: false; spacing: 5; padding: 4; width: 100; height: 80; Repeater { model: 2; Item {} } }
	Component { id: red; Rectangle { property string name: "red"; StackView.onRemoved: root.log += "-" + name; StackView.onActivated: root.log += "+" + name; StackView.onDeactivated: root.log += "." + name } }
	Item { id: loose; Item { id: mine; property string name: "mine"; width: 33 } }
	StackView { id: st; width: 100; height: 80; initialItem: red }
	StackView { id: se }
	StackView { id: sa; width: 100; height: 80; initialItem: red; pushEnter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 100 } } pushExit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 100 } } }
	SpinBox { id: sp; property int n: 0; onValueModified: n++ }
	SpinBox { id: sw; from: -5; to: 5; value: 50; stepSize: 3; wrap: true; editable: true }
	SpinBox { id: sr; from: 10; to: 0; value: 4; textFromValue: v => v + "%" }
	SpinBox { id: so; up.indicator: Rectangle { implicitWidth: 30; implicitHeight: 25 } down.indicator: Rectangle { implicitWidth: 30; implicitHeight: 20 } contentItem: Item { implicitWidth: 40; implicitHeight: 8 } background: Item {} }
	function d(n, o, a) {
		let r = n
		for (let k of a) {
			let v = o
			for (let q of k.split(".")) v = v[q]
			r += " " + k + "=" + (typeof v === "number" ? Math.round(v * 100) / 100 : v)
		}
		results.push(r)
	}
	Timer { interval: 40; running: true; onTriggered: root.report() }
	Timer { interval: 70; running: true; onTriggered: { d("moving", sa, ["busy", "depth"]); results.push("both " + sa.get(0).visible + " " + sa.currentItem.visible) } }
	Timer { interval: 600; running: true; onTriggered: { d("moved", sa, ["busy", "depth"]); results.push("both " + sa.get(0).visible + " " + sa.currentItem.visible + " " + sa.currentItem.opacity); results.push("log " + root.log); results.push("slid " + s.contentItem.contentX + " " + sv.contentItem.contentY) } }
	function stack(n) { results.push(n + " " + st.depth + " " + (st.currentItem ? st.currentItem.name : "none") + " " + st.empty + " " + st.busy) }
	function report() {
		let size = ["implicitWidth", "implicitHeight", "padding", "spacing", "count", "currentIndex"], box = ["x", "y", "width", "height"]
		d("bar", t, size.concat(["position", "contentWidth", "contentHeight"]))
		d("t1", t1, box.concat(["implicitWidth", "implicitHeight", "leftPadding", "topPadding", "checked", "checkable", "autoExclusive", "TabBar.index"])); d("t2", t2, box.concat(["checked"])); d("t3", t3, box)
		t2.click(); d("clicked", t, ["currentIndex"]); t.currentIndex = 2; results.push("checked " + [t1, t2, t3].map(b => b.checked)); t.decrementCurrentIndex(); d("back", t, ["currentIndex"]); results.push("current " + (t.currentItem === t2))
		d("made", tr, size); results.push("checked " + tr.itemAt(2).checked + tr.itemAt(0).checked + " " + tr.itemAt(5)); d("empty", te, size)
		d("swipe", s, size.concat(["interactive", "orientation", "horizontal", "contentWidth"])); d("s1", s1, ["width", "height", "SwipeView.index", "SwipeView.isCurrentItem", "SwipeView.isPreviousItem"]); d("s2", s2, ["x", "width", "SwipeView.isCurrentItem"])
		page = 2; d("bound", s, ["currentIndex"]); s.incrementCurrentIndex(); d("end", s, ["currentIndex"]); s.decrementCurrentIndex(); d("less", s, ["currentIndex"]); page = 0; d("still bound", s, ["currentIndex"])
		d("vertical", sv, size); d("second", sv.itemAt(1), box); sv.currentIndex = 1
		s.addItem(red.createObject(root)); d("added", s, ["count"]); s.removeItem(s.itemAt(3)); d("removed", s, ["count"])
		log = ""
		d("stack", st, ["implicitWidth", "implicitHeight", "depth", "busy", "empty"]); d("page", st.currentItem, box.concat(["visible", "StackView.index", "StackView.status"]))
		let r = st.push(red, {name: "two"}, StackView.Immediate); stack("push"); results.push("returned " + (r === st.currentItem) + " " + st.get(0).visible)
		st.push(mine, StackView.Immediate); stack("item"); d("mine", mine, ["width", "height", "visible"]); results.push("pop " + st.pop(StackView.Immediate).name + " " + (mine.parent === loose) + " " + mine.visible); stack("popped")
		st.push([red, mine], StackView.Immediate); stack("many"); st.pop(null, StackView.Immediate); stack("first"); results.push("last " + st.pop(StackView.Immediate)); stack("same")
		st.replace(red, {name: "new"}, StackView.Immediate); stack("replace"); st.push(red, {name: "c"}, StackView.Immediate); results.push("find " + st.find(i => i.name === "new").StackView.index); st.replace(null, mine, StackView.Immediate); stack("all"); st.clear(); stack("clear")
		d("stack empty", se, ["depth", "empty", "currentItem"]); sa.push(red); d("start", sa, ["busy", "depth"])
		let spin = ["implicitWidth", "implicitHeight", "value", "from", "to", "stepSize", "editable", "wrap", "displayText"]
		d("spin", sp, spin.concat(["leftPadding", "rightPadding", "topPadding", "contentItem.width", "up.indicator.x", "up.indicator.y", "up.indicator.height", "down.indicator.y", "up.pressed", "up.implicitIndicatorWidth"])); sp.decrease(); d("low", sp, ["value"]); sp.increase(); d("up", sp, ["value", "displayText", "contentItem.text", "n"]); sp.value = 1500; d("much", sp, ["value"])
		d("wrap", sw, spin); sw.increase(); d("wrapped", sw, ["value", "displayText"]); d("reverse", sr, spin); sr.increase(); d("reverse up", sr, ["value"]); d("own", so, spin.concat(["rightPadding"]))
	}
}
