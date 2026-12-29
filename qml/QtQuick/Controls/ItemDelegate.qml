import QtQuick

AbstractButton {
	id: control
	property bool highlighted: false
	padding: 6
	spacing: 6
	contentItem: Text {
		text: control.text
		font: control.font
		color: control.highlighted ? control.palette.highlightedText : control.palette.text
		elide: Text.ElideRight
		verticalAlignment: Text.AlignVCenter
	}
	background: Rectangle {
		implicitWidth: 100
		implicitHeight: 20
		color: control.down ? Qt.darker(control.palette.button, 1.1) : control.highlighted ? control.palette.highlight : "transparent"
	}
}
