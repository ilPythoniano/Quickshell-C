import QtQuick

AbstractButton {
	id: control
	checkable: true
	autoExclusive: true
	padding: 2
	horizontalPadding: 4
	spacing: 6
	z: checked ? 1 : 0
	contentItem: IconLabel { control: control }
	background: Rectangle {
		y: control.checked || control.TabBar.position !== TabBar.Header ? 0 : 2
		implicitHeight: 21
		height: control.height - (control.checked ? 0 : 2)
		color: control.checked ? Qt.lighter(control.palette.button, 1.04) : Qt.darker(control.palette.button, control.hovered ? 1.04 : 1.08)
		border.color: Qt.darker(control.palette.window, 1.3)
	}
}
