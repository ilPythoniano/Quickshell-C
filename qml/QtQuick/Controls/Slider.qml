import QtQuick
import QtQuick.NativeControls

Control {
	id: control
	enum SnapMode { NoSnap, SnapAlways, SnapOnRelease }
	property real from: 0
	property real to: 1
	property real value: 0
	property real stepSize: 0
	property int snapMode: Slider.NoSnap
	property bool live: true
	property int orientation: Qt.Horizontal
	property real touchDragThreshold: -1
	property Item handle
	property Item __part
	readonly property bool __parted: Ctl.part(control, "__part", handle)
	property real __drag: -1
	readonly property bool pressed: area.pressed
	readonly property bool horizontal: orientation === Qt.Horizontal
	readonly property bool vertical: !horizontal
	readonly property real position: __drag >= 0 ? __drag : to === from ? 0 : Math.max(0, Math.min(1, (value - from) / (to - from)))
	readonly property real visualPosition: horizontal ? position : 1 - position
	readonly property real implicitHandleWidth: handle ? handle.implicitWidth : 0
	readonly property real implicitHandleHeight: handle ? handle.implicitHeight : 0
	signal moved()
	focusPolicy: Qt.StrongFocus
	activeFocusOnTab: true
	implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, implicitHandleWidth + leftPadding + rightPadding)
	implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitHandleHeight + topPadding + bottomPadding)
	function valueAt(p) { return from + (to - from) * p }
	function __snap(p) {
		let n = Math.abs(to - from) / stepSize
		return stepSize > 0 && n > 0 ? Math.min(1, Math.round(p * n) / n) : p
	}
	function __move(v) {
		let was = value
		Ctl.write(control, "value", Math.max(Math.min(from, to), Math.min(Math.max(from, to), v)))
		return was !== value
	}
	function increase() { __move(value + (stepSize || 0.1) * (to < from ? -1 : 1)) }
	function decrease() { __move(value - (stepSize || 0.1) * (to < from ? -1 : 1)) }
	function __key(up) {
		let was = value
		up ? increase() : decrease()
		if (was !== value) moved()
	}
	Keys.onRightPressed: __key(true)
	Keys.onUpPressed: __key(true)
	Keys.onLeftPressed: __key(false)
	Keys.onDownPressed: __key(false)
	MouseArea {
		id: area
		anchors.fill: parent
		preventStealing: true
		function track(m, done) {
			let hs = control.handle ? (control.horizontal ? control.handle.width : control.handle.height) : 0
			let p = control.horizontal ? (m.x - control.leftPadding - hs / 2) / Math.max(1, control.availableWidth - hs)
				: 1 - (m.y - control.topPadding - hs / 2) / Math.max(1, control.availableHeight - hs)
			p = Math.max(0, Math.min(1, p))
			if (control.snapMode === Slider.SnapAlways || done && control.snapMode === Slider.SnapOnRelease) p = control.__snap(p)
			let was = control.position
			control.__drag = p
			if (control.live || done) control.__move(control.valueAt(p))
			if (was !== p) control.moved()
		}
		onPressed: m => { control.forceActiveFocus(); track(m, false) }
		onPositionChanged: m => track(m, false)
		onReleased: m => { track(m, true); control.__drag = -1 }
		onCanceled: control.__drag = -1
	}
	background: Rectangle {
		x: control.horizontal ? 0 : (control.availableWidth - width) / 2
		y: control.horizontal ? (control.availableHeight - height) / 2 : 0
		implicitWidth: control.horizontal ? 160 : 5
		implicitHeight: control.horizontal ? 5 : 160
		width: control.horizontal ? control.availableWidth : implicitWidth
		height: control.horizontal ? implicitHeight : control.availableHeight
		radius: 2
		color: Qt.darker(control.palette.button, 1.1)
		border.color: Qt.darker(control.palette.window, 1.4)
		Rectangle {
			y: control.horizontal ? 0 : control.visualPosition * parent.height
			width: control.horizontal ? control.position * parent.width : 5
			height: control.horizontal ? 5 : control.position * parent.height
			radius: 2
			color: control.palette.highlight
			border.color: Qt.darker(control.palette.highlight, 1.4)
		}
	}
	handle: Rectangle {
		x: control.leftPadding + Math.round(control.horizontal ? control.visualPosition * (control.availableWidth - width) : (control.availableWidth - width) / 2)
		y: control.topPadding + Math.round(control.horizontal ? (control.availableHeight - height) / 2 : control.visualPosition * (control.availableHeight - height))
		implicitWidth: 13
		implicitHeight: 13
		radius: 2
		color: control.pressed ? Qt.darker(control.palette.button, 1.13) : Qt.lighter(control.palette.button, 1.05)
		border.color: control.activeFocus ? Qt.darker(control.palette.highlight, 1.25) : Qt.darker(control.palette.window, 1.4)
	}
}
