import QtQuick
import QtQuick.NativeControls

Control {
	id: control
	property real from: 0
	property real to: 1
	property real value: 0
	property bool indeterminate: false
	readonly property real position: to === from ? 0 : Math.max(0, Math.min(1, (value - from) / (to - from)))
	readonly property real visualPosition: mirrored ? 1 - position : position
	property bool __ready: false
	function __clamp() { if (__ready) Ctl.write(control, "value", Math.max(Math.min(from, to), Math.min(Math.max(from, to), value))) }
	onValueChanged: __clamp()
	onFromChanged: __clamp()
	onToChanged: __clamp()
	Component.onCompleted: { __ready = true; __clamp() }
	contentItem: Item {
		implicitWidth: 120
		implicitHeight: 24
		scale: control.mirrored ? -1 : 1
		clip: control.indeterminate
		Rectangle {
			property real run: 0
			x: control.indeterminate ? (run * 1.3 - 0.3) * parent.width : 0
			width: (control.indeterminate ? 0.3 : control.position) * parent.width
			height: parent.height
			radius: 2
			border.color: Qt.darker(control.palette.highlight, 1.4)
			gradient: Gradient {
				GradientStop { position: 0; color: Qt.lighter(control.palette.highlight, 1.2) }
				GradientStop { position: 1; color: control.palette.highlight }
			}
			NumberAnimation on run { running: control.indeterminate && control.visible; from: 0; to: 1; loops: Animation.Infinite; duration: 1500 }
		}
	}
	background: Rectangle {
		implicitWidth: 120
		implicitHeight: 24
		radius: 2
		color: control.palette.base
		border.color: Qt.darker(control.palette.window, 1.4)
	}
}
