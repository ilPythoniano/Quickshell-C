// run: 200
import QtQuick
import QtQuick.Controls.Fusion
Item {
	id: top
	width: 800
	height: 600
	property var results: []
	TextField { id: f }
	TextField { id: g; text: "hello"; width: 200; leftPadding: 20; font.pixelSize: 20; placeholderText: "type"
		background: Rectangle { implicitWidth: 60; implicitHeight: 50; color: "red" } }
	TextField { id: h; background: null; text: "abc"; placeholderText: "wider placeholder"; padding: 7 }
	TextField { id: k; width: 100; height: 40; topInset: 3; leftInset: 2; background: Rectangle { width: 30; height: 4 } palette.base: "blue"; enabled: false }
	TextField { id: own; implicitWidth: 210; implicitHeight: f.implicitHeight + 9; text: "o" }
	Label { id: a; text: "x" }
	Label { id: b; text: "label"; padding: 5; leftInset: 1; background: Rectangle { color: "red" } color: "green" }
	Label { id: c; width: 50; text: "a <b>b</b>"; wrapMode: Text.Wrap; palette.windowText: "blue" }
	TextArea { id: e }
	TextArea { id: e2; width: 200; text: "one\ntwo"; placeholderText: "p"; wrapMode: TextEdit.Wrap }
	function box(i) { return i ? [i.x, i.y, i.width, i.height, i.z, i.parent !== null] + "" : "none" }
	function near(v) { return Math.round(v) }
	Timer { interval: 60; running: true; onTriggered: {
		results.push("field " + [f.implicitWidth, f.implicitHeight, f.width, f.height, f.padding, f.leftPadding, f.topPadding, f.leftInset, f.color, f.selectionColor, f.selectedTextColor, f.placeholderTextColor, f.selectByMouse, f.activeFocusOnTab, f.verticalAlignment, f.placeholderText === "", f.focusPolicy, f.hovered])
		results.push("styled " + [g.implicitWidth, g.implicitHeight, g.height, g.leftPadding, g.rightPadding, g.length] + " " + box(g.background))
		results.push("bare " + [near(h.implicitWidth) > 100, h.implicitHeight, near(h.implicitWidth) === near(h.width)] + " " + box(h.background))
		results.push("line " + [k.implicitWidth, k.implicitHeight, k.palette.base, k.enabled] + " " + box(k.background))
		results.push("label " + [a.implicitHeight, a.color, a.linkColor, a.padding, b.implicitHeight, b.color, c.color, c.lineCount, c.width, box(a.background)])
		results.push("behind " + (box(b.background) === [1, 0, b.width - 1, b.height, -1, true] + ""))
		results.push("area " + [e.implicitWidth, e.implicitHeight, e.padding, e.leftPadding, e.rightPadding, e.color, e.selectByMouse, e.wrapMode, e2.implicitHeight, e2.lineCount] + " " + box(e.background) + " " + box(e2.background))
		f.text = "typed"; g.text = ""; g.font.pixelSize = 30
		results.push("later " + [f.implicitWidth, f.implicitHeight, g.implicitHeight, near(h.implicitHeight)])
		h.text = "x"; h.placeholderText = ""; own.text = "longer"; results.push("own " + [own.width, own.height])
		results.push("shrunk " + [h.implicitWidth < 40, h.implicitHeight])
	} }
}
