import QtQuick

AbstractButton {
	id: control
	checkable: true
	autoExclusive: true
	padding: 6
	spacing: 6
	implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, __ch + topPadding + bottomPadding, implicitIndicatorHeight + topPadding + bottomPadding)
	contentItem: Text {
		leftPadding: control.indicator && !control.mirrored ? control.indicator.width + control.spacing : 0
		rightPadding: control.indicator && control.mirrored ? control.indicator.width + control.spacing : 0
		text: control.text
		font: control.font
		color: control.palette.windowText
		elide: Text.ElideRight
		verticalAlignment: Text.AlignVCenter
	}
	indicator: RadioIndicator {
		control: control
		x: !control.text ? control.leftPadding + (control.availableWidth - width) / 2 : control.mirrored ? control.width - width - control.rightPadding : control.leftPadding
		y: control.topPadding + (control.availableHeight - height) / 2
	}
}
