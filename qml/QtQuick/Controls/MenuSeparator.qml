import QtQuick

Control {
	id: control
	padding: 5
	verticalPadding: 1
	contentItem: Rectangle {
		implicitWidth: 188
		implicitHeight: 1
		color: Qt.darker(control.palette.window, 1.4)
	}
}
