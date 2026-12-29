import QtQuick

AbstractButton {
	id: control
	property bool highlighted: false
	property bool flat: false
	padding: 4
	spacing: 6
	contentItem: IconLabel {
		control: control
		color: control.checked || control.highlighted ? control.palette.brightText : control.palette.buttonText
	}
	background: FusionPanel {
		control: control
		sunken: control.down || control.checked
		highlighted: control.highlighted
		implicitWidth: 80
		implicitHeight: 24
		visible: !control.flat || control.down || control.checked || control.highlighted || control.hovered
	}
}
