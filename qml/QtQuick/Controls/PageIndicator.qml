import QtQuick
import QtQml.Models
import QtQuick.NativeControls

Control {
	id: control
	property int count: 0
	property int currentIndex: 0
	property bool interactive: false
	property Component delegate: Rectangle {
		implicitWidth: 6
		implicitHeight: 6
		radius: width / 2
		color: control.palette.shadow
		opacity: index === control.currentIndex ? 0.95 : pressed ? 0.75 : 0.45
		Behavior on opacity { NumberAnimation { duration: 100 } }
	}
	property ListModel __marks: ListModel { id: marks }
	property bool __full: false // the marks are made when everything is in place
	function __fill() {
		if (!__full) return
		marks.clear()
		for (let i = 0; i < count; i++) marks.append({ pressed: false, modelData: i })
	}
	onCountChanged: __fill()
	on__Finish: { __full = true; __fill() }
	padding: 4
	spacing: 4
	contentItem: Row {
		spacing: control.spacing
		Repeater { model: marks; delegate: control.delegate }
	}
	MouseArea {
		id: area
		property int at: -1
		property int was: -1
		onAtChanged: {
			if (was >= 0 && was < marks.count) marks.setProperty(was, "pressed", false)
			if (at >= 0) marks.setProperty(at, "pressed", true)
			was = at
		}
		anchors.fill: parent
		enabled: control.interactive
		function near(m) { // the page whose mark is nearest
			let best = -1, far = Infinity, n = 0
			for (let k of control.contentItem.children) {
				if (k.delegate !== undefined && k.itemAt) continue
				let d = Math.abs(m.x - control.leftPadding - k.x - k.width / 2) + Math.abs(m.y - control.topPadding - k.y - k.height / 2)
				if (d < far) { far = d; best = n }
				n++
			}
			return best
		}
		onPressed: m => at = near(m)
		onPositionChanged: m => at = near(m)
		onReleased: { if (at >= 0) Ctl.write(control, "currentIndex", at); at = -1 }
		onCanceled: at = -1
	}
}
