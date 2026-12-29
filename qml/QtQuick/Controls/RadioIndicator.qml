import QtQuick

Rectangle { // the circle of a RadioButton or RadioDelegate
	property Item control
	implicitWidth: 14
	implicitHeight: 14
	radius: width / 2
	color: control.down ? Qt.darker(control.palette.base, 1.5) : control.palette.base
	border.color: control.activeFocus ? Qt.darker(control.palette.highlight, 1.25) : Qt.darker(control.palette.window, 1.5)
	Rectangle {
		anchors.centerIn: parent
		width: parent.width / 2.32
		height: parent.height / 2.32
		radius: width / 2
		visible: control.checked
		color: Qt.alpha(control.palette.text, 0.75)
	}
}
