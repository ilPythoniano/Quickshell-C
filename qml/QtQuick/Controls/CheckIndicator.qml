import QtQuick

Rectangle { // the box of a CheckBox or CheckDelegate
	property Item control
	implicitWidth: 14
	implicitHeight: 14
	color: control.down ? Qt.darker(control.palette.base, 1.5) : control.palette.base
	border.color: control.activeFocus ? Qt.darker(control.palette.highlight, 1.25) : Qt.darker(control.palette.window, 1.3)
	Item {
		anchors.fill: parent
		visible: control.checkState === Qt.Checked
		Rectangle { x: 2; y: 7; width: 5; height: 2; rotation: 45; color: control.palette.text }
		Rectangle { x: 4; y: 6; width: 8; height: 2; rotation: -50; color: control.palette.text }
	}
	Rectangle {
		anchors.fill: parent
		anchors.margins: 3
		visible: control.checkState === Qt.PartiallyChecked
		color: Qt.alpha(control.palette.text, 0.45)
	}
}
