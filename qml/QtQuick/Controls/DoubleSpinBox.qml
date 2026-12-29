import QtQuick
import QtQuick.NativeControls

Control {
	id: control
	__scope: true
	property real from: 0
	property real to: 99.99
	property real value: 0
	property real stepSize: 1
	property int decimals: 2
	property bool editable: false
	property bool wrap: false
	property int inputMethodHints: Qt.ImhDigitsOnly
	property var validator: DoubleValidator { decimals: control.decimals; bottom: Math.min(control.from, control.to); top: Math.max(control.from, control.to) }
	property var locale: Qt.locale()
	property var textFromValue: (v, l, d) => Number(Number(v).toFixed(d ?? decimals)).toLocaleString(l, "f", d ?? decimals)
	property var valueFromText: (t, l) => Number.fromLocaleString(l, t)
	readonly property string displayText: textFromValue(value, locale, decimals)
	property SpinButton up: SpinButton { pressed: area.side > 0; hovered: area.containsMouse && control.__side(area.mouseX, area.mouseY) > 0 }
	property SpinButton down: SpinButton { pressed: area.side < 0; hovered: area.containsMouse && control.__side(area.mouseX, area.mouseY) < 0 }
	property Item __upPart
	property Item __downPart
	readonly property bool __parted: Ctl.part(control, "__upPart", up.indicator) | Ctl.part(control, "__downPart", down.indicator)
	signal valueModified()
	padding: 4
	leftPadding: padding + (mirrored && up.indicator ? up.indicator.width : 0)
	rightPadding: padding + (!mirrored && up.indicator ? up.indicator.width : 0)
	implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, __ch + topPadding + bottomPadding, up.implicitIndicatorHeight + down.implicitIndicatorHeight)
	function __set(v) {
		let low = Math.min(from, to), high = Math.max(from, to)
		if (wrap && v < low) v = high
		else if (wrap && v > high) v = low
		__stepping = true
		Ctl.write(control, "value", Math.max(low, Math.min(high, v)))
		__stepping = false
	}
	property bool __stepping: false
	property bool __ready: false
	readonly property string __limits: from + "/" + to + "/" + decimals // first known when all three are
	function __clamp() { // a value that is set is rounded, a step is not
		let v = Math.max(Math.min(from, to), Math.min(Math.max(from, to), __stepping ? value : Number(value.toFixed(decimals))))
		if (v !== value) Ctl.write(control, "value", v)
	}
	onValueChanged: { if (__ready) __clamp(); __retext() }
	on__LimitsChanged: { // the limits are rounded for good too
		__ready = true
		for (let k of ["from", "to"]) {
			let v = Number(control[k].toFixed(decimals))
			if (v !== control[k]) Ctl.write(control, k, v)
		}
		__clamp()
	}
	function increase() { __set(value + (from > to ? -stepSize : stepSize)) }
	function decrease() { __set(value - (from > to ? -stepSize : stepSize)) }
	function __step(way) { // by the user
		__commit()
		let was = value
		way > 0 ? increase() : decrease()
		if (was !== value) valueModified()
	}
	function __retext() { if (contentItem && contentItem.text !== undefined && contentItem.text !== displayText) Ctl.write(contentItem, "text", displayText) }
	function __commit() { // what was typed
		if (!editable || !contentItem || contentItem.text === undefined || contentItem.text === displayText) return
		let was = value, v = NaN
		try { v = valueFromText(contentItem.text, locale) } catch (e) {} // not a number
		if (!isNaN(v)) __set(Number(v.toFixed(decimals)))
		__retext()
		if (was !== value) valueModified()
	}
	function __side(x, y) {
		for (let s of [1, -1]) {
			let i = (s > 0 ? up : down).indicator
			if (i && x >= i.x && y >= i.y && x < i.x + i.width && y < i.y + i.height) return s
		}
		return 0
	}
	Keys.onUpPressed: __step(1)
	Keys.onDownPressed: __step(-1)
	Keys.onReturnPressed: __commit()
	Keys.onEnterPressed: __commit()
	onActiveFocusChanged: if (!activeFocus) __commit()
	MouseArea {
		id: area
		property int side: 0
		z: 3
		anchors.fill: parent
		hoverEnabled: true
		onPressed: m => {
			side = control.__side(m.x, m.y)
			if (!side) { m.accepted = false; return }
			control.forceActiveFocus()
			repeat.interval = 300
			repeat.restart()
		}
		onReleased: m => {
			let s = side
			side = 0
			if (s && !repeat.ran && control.__side(m.x, m.y) === s) control.__step(s)
			repeat.stop()
			repeat.ran = false
		}
		onCanceled: { side = 0; repeat.stop(); repeat.ran = false }
		onWheel: w => {
			w.accepted = control.wheelEnabled
			if (control.wheelEnabled && w.angleDelta.y) control.__step(w.angleDelta.y)
		}
		Timer { id: repeat; property bool ran: false; repeat: true; onTriggered: { ran = true; interval = 100; control.__step(area.side) } }
	}
	contentItem: TextInput {
		z: 2
		text: control.displayText
		font: control.font
		color: control.palette.text
		selectionColor: control.palette.highlight
		selectedTextColor: control.palette.highlightedText
		horizontalAlignment: Qt.AlignHCenter
		verticalAlignment: Qt.AlignVCenter
		readOnly: !control.editable
		validator: control.validator
		clip: width < implicitWidth
	}
	component Arrow: Rectangle {
		property bool head
		x: control.mirrored ? 1 : control.width - width - 1
		height: control.height / 2 - 1
		implicitWidth: 16
		implicitHeight: 10
		Rectangle { x: parent.width / 2 - 4; y: parent.height / 2 - 1; width: 5; height: 1.5; rotation: parent.head ? -45 : 45; color: control.palette.buttonText }
		Rectangle { x: parent.width / 2 - 1; y: parent.height / 2 - 1; width: 5; height: 1.5; rotation: parent.head ? 45 : -45; color: control.palette.buttonText }
	}
	up.indicator: Arrow { y: 1; head: true; color: control.up.pressed ? Qt.darker(control.palette.button, 1.13) : "transparent" }
	down.indicator: Arrow { y: control.height - height - 1; head: false; color: control.down.pressed ? Qt.darker(control.palette.button, 1.13) : "transparent" }
	background: Rectangle {
		implicitWidth: 120
		implicitHeight: 24
		radius: 2
		color: control.palette.base
		border.color: control.activeFocus ? Qt.darker(control.palette.highlight, 1.25) : Qt.darker(control.palette.window, 1.4)
		Rectangle {
			x: control.mirrored ? 1 : parent.width - width - 1
			y: 1
			width: Math.max(control.up.indicator ? control.up.indicator.width : 0, control.down.indicator ? control.down.indicator.width : 0) + 1
			height: parent.height - 2
			radius: 2
			color: control.palette.button
		}
	}
}
