import QtQuick

Rectangle { // the raised surface of buttons and boxes
	id: panel
	property Item control
	property bool sunken: control.down
	property bool highlighted: false
	readonly property color face: sunken ? Qt.darker(control.palette.button, 1.13)
		: highlighted ? Qt.tint(control.palette.button, Qt.alpha(control.palette.highlight, 0.15)) : control.palette.button
	radius: 2
	border.color: control.activeFocus ? Qt.darker(control.palette.highlight, 1.25) : Qt.darker(control.palette.window, 1.4)
	gradient: Gradient {
		GradientStop { position: 0; color: panel.sunken ? panel.face : Qt.lighter(panel.face, panel.control.hovered ? 1.12 : 1.08) }
		GradientStop { position: 1; color: panel.face }
	}
}
