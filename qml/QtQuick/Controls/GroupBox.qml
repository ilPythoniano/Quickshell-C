import QtQuick
import QtQuick.NativeControls

Frame {
	id: control
	property string title
	property Item label
	property Item __part
	readonly property bool __parted: Ctl.part(control, "__part", label)
	readonly property real implicitLabelWidth: label ? label.implicitWidth : 0
	readonly property real implicitLabelHeight: label ? label.implicitHeight : 0
	spacing: 6
	padding: 9
	topPadding: padding + (implicitLabelWidth > 0 ? implicitLabelHeight + spacing : 0)
	implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, contentWidth + leftPadding + rightPadding, implicitLabelWidth + leftPadding + rightPadding)
	label: Text {
		x: control.leftPadding
		width: control.availableWidth
		text: control.title
		font: control.font
		color: control.palette.windowText
		elide: Text.ElideRight
		verticalAlignment: Text.AlignVCenter
	}
	background: Rectangle {
		y: control.topPadding - control.bottomPadding
		width: control.width
		height: control.height - control.topPadding + control.bottomPadding
		radius: 2
		color: Qt.rgba(0, 0, 0, 3 / 255)
		border.color: Qt.darker(control.palette.window, 1.3)
	}
}
