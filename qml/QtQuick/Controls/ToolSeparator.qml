import QtQuick

Control {
	id: control
	property int orientation: Qt.Vertical
	readonly property bool horizontal: orientation === Qt.Horizontal
	readonly property bool vertical: !horizontal
	padding: vertical ? 6 : 2
	verticalPadding: vertical ? 2 : 6
	contentItem: Rectangle {
		implicitWidth: control.vertical ? 2 : 8
		implicitHeight: control.vertical ? 8 : 2
		color: Qt.darker(control.palette.window, 1.1)
		Rectangle { x: 1; width: 1; height: parent.height; color: Qt.lighter(control.palette.window, 1.1) }
	}
}
