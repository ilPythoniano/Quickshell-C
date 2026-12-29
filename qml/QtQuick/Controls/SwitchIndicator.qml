import QtQuick

Rectangle { // the groove and knob of a Switch or SwitchDelegate
	property Item control
	id: groove
	implicitWidth: 40
	implicitHeight: 16
	radius: 2
	color: Qt.darker(control.palette.button, 1.1)
	border.color: Qt.darker(control.palette.window, 1.4)
	Rectangle {
		x: control.mirrored ? knob.x : 0
		width: control.mirrored ? parent.width - knob.x : knob.x + knob.width
		height: parent.height
		radius: 2
		opacity: control.checked ? 1 : 0
		color: control.palette.highlight
		border.color: Qt.darker(control.palette.highlight, 1.4)
		Behavior on opacity { enabled: !control.down; NumberAnimation { duration: 80 } }
	}
	FusionPanel {
		id: knob
		x: Math.max(0, Math.min(groove.width - width, control.visualPosition * groove.width - width / 2))
		y: (groove.height - height) / 2
		width: 20
		height: 16
		control: groove.control
		Behavior on x { enabled: !control.down; SmoothedAnimation { velocity: 200 } }
	}
}
