import QtQuick

Switch {
	id: control
	property bool highlighted: false
	contentItem: IconLabel {
		control: control
		leading: true
		padLeft: control.mirrored && control.indicator ? control.indicator.width + control.spacing : 0
		padRight: !control.mirrored && control.indicator ? control.indicator.width + control.spacing : 0
		color: control.highlighted ? control.palette.highlightedText : control.palette.text
	}
	indicator: SwitchIndicator {
		control: control
		x: !control.text ? control.leftPadding + (control.availableWidth - width) / 2 : control.mirrored ? control.leftPadding : control.width - width - control.rightPadding
		y: control.topPadding + (control.availableHeight - height) / 2
	}
	background: Rectangle {
		implicitWidth: 100
		implicitHeight: 20
		color: control.down ? Qt.darker(control.palette.button, 1.1) : control.highlighted ? control.palette.highlight : control.palette.base
	}
}
