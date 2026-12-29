import QtQuick

Button {
	id: control
	property real radius: Math.max(0, Math.min(width, height) / 2)
	padding: 6
	background: FusionPanel {
		control: control
		sunken: control.down || control.checked
		highlighted: control.highlighted
		implicitWidth: 32
		implicitHeight: 32
		radius: control.radius
		visible: !control.flat || control.down || control.checked
	}
}
