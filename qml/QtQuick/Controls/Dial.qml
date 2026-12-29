import QtQuick
import QtQuick.NativeControls

Control {
	id: control
	enum SnapMode { NoSnap, SnapAlways, SnapOnRelease }
	enum InputMode { Circular, Horizontal, Vertical }
	enum WrapDirection { Clockwise, CounterClockwise }
	property real from: 0
	property real to: 1
	property real value: 0
	property real stepSize: 0
	property real startAngle: -140
	property real endAngle: 140
	property int snapMode: Dial.NoSnap
	property int inputMode: Dial.Circular
	property bool wrap: false
	property bool live: true
	property Item handle
	property Item __part
	readonly property bool __parted: Ctl.part(control, "__part", handle)
	property real __drag: -1
	readonly property bool pressed: area.pressed
	readonly property real position: __drag >= 0 ? __drag : to === from ? 0 : Math.max(0, Math.min(1, (value - from) / (to - from)))
	readonly property real angle: startAngle + position * (endAngle - startAngle)
	signal moved()
	signal wrapped(int direction)
	focusPolicy: Qt.StrongFocus
	activeFocusOnTab: true
	function __snap(p) {
		let n = Math.abs(to - from) / stepSize
		return stepSize > 0 && n > 0 ? Math.min(1, Math.round(p * n) / n) : p
	}
	function __move(v) {
		let was = value, lo = Math.min(from, to), hi = Math.max(from, to)
		Ctl.write(control, "value", Math.max(lo, Math.min(hi, v)))
		return was !== value
	}
	onValueChanged: __bound()
	Component.onCompleted: { __done = true; __bound() }
	function __bound() { // the range may come after the value
		if (!isNaN(value) && (value < Math.min(from, to) || value > Math.max(from, to)) && __done) __move(value)
	}
	property bool __done: false
	function increase() { __move(value + (stepSize || 0.1) * (to < from ? -1 : 1)) }
	function decrease() { __move(value - (stepSize || 0.1) * (to < from ? -1 : 1)) }
	function __key(up) {
		let was = value
		up ? increase() : decrease()
		if (was !== value) moved()
	}
	Keys.onPressed: e => {
		let was = value
		if (e.key === Qt.Key_Right || e.key === Qt.Key_Up) __key(true)
		else if (e.key === Qt.Key_Left || e.key === Qt.Key_Down) __key(false)
		else if (e.key === Qt.Key_Home || e.key === Qt.Key_End) {
			__move(e.key === Qt.Key_Home ? from : to)
			if (was !== value) moved()
		} else return
		e.accepted = true
	}
	MouseArea {
		id: area
		property real fromX
		property real fromY
		property real fromP
		anchors.fill: parent
		preventStealing: true
		function where(m) {
			if (control.inputMode !== Dial.Circular) {
				let d = control.inputMode === Dial.Horizontal ? m.x - fromX : fromY - m.y
				return Math.max(0, Math.min(1, fromP + d / 200))
			}
			let a = Math.atan2(m.x - control.width / 2, control.height / 2 - m.y) * 180 / Math.PI
			let mid = (control.startAngle + control.endAngle) / 2, span = control.endAngle - control.startAngle
			while (a < mid - 180) a += 360
			while (a > mid + 180) a -= 360
			return span ? Math.max(0, Math.min(1, (a - control.startAngle) / span)) : 0
		}
		function track(m, done) {
			let p = where(m), was = control.position
			if (control.snapMode === Dial.SnapAlways || done && control.snapMode === Dial.SnapOnRelease) p = control.__snap(p)
			if (control.inputMode === Dial.Circular && !control.wrap && pressed && Math.abs(p - was) > 0.5 && control.__drag >= 0) p = was // not across the gap
			else if (control.wrap && control.__drag >= 0 && Math.abs(p - was) > 0.5) control.wrapped(p < was ? Dial.Clockwise : Dial.CounterClockwise)
			control.__drag = p
			if (control.live || done) Ctl.write(control, "value", control.from + (control.to - control.from) * p)
			if (was !== p) control.moved()
		}
		onPressed: m => {
			fromX = m.x
			fromY = m.y
			fromP = control.position
			control.forceActiveFocus()
			track(m, false)
		}
		onPositionChanged: m => track(m, false)
		onReleased: m => { track(m, true); control.__drag = -1 }
		onCanceled: control.__drag = -1
	}
	background: Rectangle {
		implicitWidth: 100
		implicitHeight: 100
		color: "transparent"
		Rectangle {
			anchors.centerIn: parent
			width: Math.min(parent.width, parent.height)
			height: width
			radius: width / 2
			border.color: control.activeFocus ? Qt.darker(control.palette.highlight, 1.25) : Qt.darker(control.palette.window, 1.4)
			gradient: Gradient {
				GradientStop { position: 0; color: Qt.lighter(control.palette.button, 1.08) }
				GradientStop { position: 1; color: control.palette.button }
			}
		}
	}
	handle: Rectangle {
		readonly property Item face: control.background
		readonly property real reach: face ? Math.min(face.width, face.height) * 0.35 : 0
		x: (face ? face.x + face.width / 2 : 0) - width / 2 + Math.sin(control.angle * Math.PI / 180) * (reach - height / 2)
		y: (face ? face.y + face.height / 2 : 0) - height / 2 - Math.cos(control.angle * Math.PI / 180) * (reach - height / 2)
		width: control.width / 7
		height: control.height / 7
		radius: Math.min(width, height) / 2
		rotation: control.angle
		color: control.pressed ? Qt.darker(control.palette.button, 1.13) : Qt.darker(control.palette.button, 1.05)
		border.color: Qt.darker(control.palette.window, 1.4)
	}
}
