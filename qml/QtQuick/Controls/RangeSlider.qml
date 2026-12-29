import QtQuick
import QtQuick.NativeControls

Control {
	id: control
	enum SnapMode { NoSnap, SnapAlways, SnapOnRelease }
	property real from: 0
	property real to: 1
	property real stepSize: 0
	property int snapMode: RangeSlider.NoSnap
	property bool live: true
	property int orientation: Qt.Horizontal
	property real touchDragThreshold: -1
	property RangeNode first: RangeNode { control: control }
	property RangeNode second: RangeNode { control: control; upper: true; value: 1 }
	property Item __part1
	property Item __part2
	property bool __ready: false
	readonly property bool horizontal: orientation === Qt.Horizontal
	readonly property bool vertical: !horizontal
	activeFocusOnTab: false
	focusPolicy: Qt.StrongFocus
	implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, Math.max(first.implicitHandleWidth, second.implicitHandleWidth) + leftPadding + rightPadding)
	implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, Math.max(first.implicitHandleHeight, second.implicitHandleHeight) + topPadding + bottomPadding)
	function setValues(a, b) {
		let lo = Math.min(from, to), hi = Math.max(from, to)
		a = Math.max(lo, Math.min(hi, a))
		b = Math.max(lo, Math.min(hi, b))
		__ready = false // one at a time they could be in each other's way
		Ctl.write(first, "value", from <= to ? Math.min(a, b) : Math.max(a, b))
		Ctl.write(second, "value", b)
		__ready = true
	}
	onFromChanged: if (__ready) setValues(first.value, second.value)
	onToChanged: if (__ready) setValues(first.value, second.value)
	Component.onCompleted: setValues(first.value, second.value)
	function __snap(p) {
		let n = Math.abs(to - from) / stepSize
		return stepSize > 0 && n > 0 ? Math.min(1, Math.round(p * n) / n) : p
	}
	function __key(up) {
		let n = second.handle && second.handle.activeFocus ? second : first, was = n.value
		up ? n.increase() : n.decrease()
		if (was !== n.value) n.moved()
	}
	Keys.onRightPressed: __key(true)
	Keys.onUpPressed: __key(true)
	Keys.onLeftPressed: __key(false)
	Keys.onDownPressed: __key(false)
	MouseArea {
		id: area
		property var node: null
		anchors.fill: parent
		hoverEnabled: true
		preventStealing: true
		function where(m, n) {
			let hs = n.handle ? (control.horizontal ? n.handle.width : n.handle.height) : 0
			let p = control.horizontal ? (m.x - control.leftPadding - hs / 2) / Math.max(1, control.availableWidth - hs)
				: 1 - (m.y - control.topPadding - hs / 2) / Math.max(1, control.availableHeight - hs)
			return Math.max(0, Math.min(1, p))
		}
		function over(m, n) {
			let h = n.handle
			return !!h && m.x >= h.x && m.y >= h.y && m.x < h.x + h.width && m.y < h.y + h.height
		}
		function pick(m) { // the one under the pointer, the upper one first, else the nearest
			let a = control.first, b = control.second, ia = over(m, a), ib = over(m, b)
			if (ia !== ib) return ia ? a : b
			let da = Math.abs(where(m, a) - a.position), db = Math.abs(where(m, b) - b.position)
			if (da !== db) return da < db ? a : b
			return where(m, a) < a.position || a.position >= 1 ? a : b
		}
		function track(m, done) {
			let n = node, p = where(m, n), lower = n === control.first
			if (control.snapMode === RangeSlider.SnapAlways || done && control.snapMode === RangeSlider.SnapOnRelease) p = control.__snap(p)
			p = lower ? Math.min(p, control.second.position) : Math.max(p, control.first.position)
			let was = n.position
			n.__drag = p
			if (control.live || done) n.__set(control.from + (control.to - control.from) * p)
			if (was !== p) n.moved()
		}
		function drop() { if (node) { node.__drag = -1; node.pressed = false; node = null } }
		onPressed: m => {
			node = pick(m)
			node.pressed = true
			if (node.handle) node.handle.forceActiveFocus()
			track(m, false)
		}
		onPositionChanged: m => {
			control.first.hovered = over(m, control.first)
			control.second.hovered = over(m, control.second)
			if (node) track(m, false)
		}
		onExited: control.first.hovered = control.second.hovered = false
		onReleased: m => { track(m, true); drop() }
		onCanceled: drop()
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
			x: control.horizontal ? control.first.position * parent.width : 0
			y: control.horizontal ? 0 : control.second.visualPosition * parent.height
			width: control.horizontal ? (control.second.position - control.first.position) * parent.width : 5
			height: control.horizontal ? 5 : (control.second.position - control.first.position) * parent.height
			radius: 2
			color: control.palette.highlight
			border.color: Qt.darker(control.palette.highlight, 1.4)
		}
	}
	first.handle: SliderHandle {
		control: control
		pressed: control.first.pressed
		hovered: control.first.hovered
		activeFocusOnTab: true
		x: control.leftPadding + Math.round(control.horizontal ? control.first.visualPosition * (control.availableWidth - width) : (control.availableWidth - width) / 2)
		y: control.topPadding + Math.round(control.horizontal ? (control.availableHeight - height) / 2 : control.first.visualPosition * (control.availableHeight - height))
	}
	second.handle: SliderHandle {
		control: control
		pressed: control.second.pressed
		hovered: control.second.hovered
		activeFocusOnTab: true
		x: control.leftPadding + Math.round(control.horizontal ? control.second.visualPosition * (control.availableWidth - width) : (control.availableWidth - width) / 2)
		y: control.topPadding + Math.round(control.horizontal ? (control.availableHeight - height) / 2 : control.second.visualPosition * (control.availableHeight - height))
	}
}
