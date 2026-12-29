// run: 700
import QtQuick
import QtQuick.Controls.Fusion
Item {
	id: top
	width: 800
	height: 600
	property var results: []
	property bool tip: false
	ScrollView { id: a; width: 100; height: 80; Rectangle { id: ar; implicitWidth: 300; implicitHeight: 400 } }
	ScrollView { id: b; width: 100; height: 80; ListView { id: bl; model: 20; delegate: Item { width: 50; height: 10 } } }
	ScrollView { id: c; padding: 7; Flickable { id: cf; contentWidth: 210; contentHeight: 220 } }
	ScrollView { id: e; width: 100; height: 80; Column { id: col; Repeater { model: 10; Rectangle { width: 40; height: 30 } } } }
	ScrollView { id: f; width: 100; height: 80; contentWidth: 500; contentHeight: 600; ScrollBar.vertical.policy: ScrollBar.AlwaysOff; ScrollBar.horizontal.policy: ScrollBar.AlwaysOn; Item {} Item {} }
	ScrollView { id: g; width: 100; height: 80; background: Rectangle { implicitWidth: 10; implicitHeight: 500 } TextArea { id: ta; text: "a\nb\nc\nd\ne\nf\ng\nh\ni\nj" } }
	ScrollView { id: w; width: 100; height: 200; TextArea { id: tw; text: "some words that need more than a line"; wrapMode: TextArea.Wrap } }
	ScrollView { id: u; width: 100; height: 80; ScrollBar.vertical: ScrollBar { policy: ScrollBar.AlwaysOn } ListView { id: ul; model: 30; delegate: Item { width: 20; height: 10 } } }
	Item { id: host; x: 200; y: 200; width: 100; height: 40; ToolTip.text: "Hello"; ToolTip.visible: top.tip; ToolTip.delay: 50 }
	Item { id: slow; x: 200; y: 300; width: 100; height: 40; ToolTip.delay: 100; ToolTip.timeout: 150 }
	Item { x: 400; y: 200; width: 100; height: 40; ToolTip { id: own; text: "Hello"; delay: 100; timeout: 150; property string log; onOpened: log += "o"; onClosed: log += "c" } }
	ToolTip { id: big; contentItem: Item { implicitWidth: 70; implicitHeight: 20 } background: Rectangle { implicitWidth: 10; implicitHeight: 50 } }
	ToolButton { id: ic; text: "Hello"; icon.width: 30; icon.height: 40; icon.color: "red"; display: AbstractButton.TextOnly }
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
	Timer { interval: 180; running: true; onTriggered: { results.push("host late " + host.ToolTip.visible); d("shown", host.ToolTip.toolTip, ["x", "y", "implicitWidth", "implicitHeight"]); d("own late", own, ["x", "y", "visible", "opened", "log"]); results.push("slow late " + slow.ToolTip.visible) } }
	Timer { interval: 470; running: true; onTriggered: results.push("slow on " + slow.ToolTip.visible + " " + slow.ToolTip.text) }
	Timer { interval: 600; running: true; onTriggered: { d("own end", own, ["visible", "log"]); results.push("slow end " + slow.ToolTip.visible); results.push("host " + host.ToolTip.visible); top.tip = false; results.push("host off " + host.ToolTip.visible) } }
	function bars(n, v) {
		for (let s of ["vertical", "horizontal"]) d(n + " " + s, v.ScrollBar[s], ["orientation", "x", "y", "width", "height", "size", "position", "policy", "visible"])
	}
	function report() {
		let size = ["implicitWidth", "implicitHeight", "padding", "contentWidth", "contentHeight", "availableWidth", "contentItem.width", "contentItem.height"]
		d("one", a, size); d("inner", ar, ["x", "width", "height"]); a.contentItem.contentY = 100; bars("one", a)
		d("list", b, size); results.push("list used " + (b.contentItem === bl)); bl.contentY = 50; bars("list", b)
		d("flick", c, size); bars("flick", c)
		d("column", e, size); bars("column", e)
		d("sized", f, size.concat(["contentItem.contentWidth"])); bars("sized", f)
		ul.contentY = 110; bars("user bar", u)
		d("text", ta, ["width", "height"]); d("text view", g, ["implicitHeight", "contentWidth", "contentHeight"]); d("wrapped", tw, ["width", "height"])
		tip = true; results.push("defaults " + top.ToolTip.delay + " " + top.ToolTip.timeout + " " + top.ToolTip.visible); results.push("tip " + host.ToolTip.visible + " " + host.ToolTip.text + " " + host.ToolTip.delay + " " + host.ToolTip.timeout)
		d("shared", host.ToolTip.toolTip, ["text", "visible"]); results.push("parent " + (host.ToolTip.toolTip.parent === host))
		d("own", own, ["implicitWidth", "implicitHeight", "padding", "margins", "closePolicy", "delay", "timeout", "visible", "modal"]); own.open(); d("own soon", own, ["visible"])
		d("big", big, ["implicitWidth", "implicitHeight"])
		d("icon", ic, ["implicitWidth", "implicitHeight", "icon.width", "icon.color", "display"])
	}
	Timer { interval: 300; running: true; onTriggered: { top.tip = false; slow.ToolTip.show("later"); results.push("slow soon " + slow.ToolTip.visible) } }
}
