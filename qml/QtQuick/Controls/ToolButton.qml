import QtQuick

Button {
	id: control
	padding: 6
	contentItem: IconLabel {
		control: control
	}
	background: FusionPanel {
		control: control
		sunken: control.down || control.checked
		highlighted: control.highlighted
		implicitWidth: 20
		implicitHeight: 20
		visible: control.down || control.checked || control.highlighted || control.visualFocus || control.enabled && control.hovered
	}
}
