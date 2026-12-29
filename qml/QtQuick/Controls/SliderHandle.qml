import QtQuick

Rectangle {
	property Item control
	property bool pressed: false
	property bool hovered: false
	implicitWidth: 13
	implicitHeight: 13
	radius: 2
	color: pressed ? Qt.darker(control.palette.button, 1.13) : Qt.lighter(control.palette.button, hovered ? 1.1 : 1.05)
	border.color: activeFocus ? Qt.darker(control.palette.highlight, 1.25) : Qt.darker(control.palette.window, 1.4)
}
