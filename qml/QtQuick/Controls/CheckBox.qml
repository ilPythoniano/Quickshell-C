import QtQuick
import QtQuick.NativeControls

AbstractButton {
	id: control
	property bool tristate: false
	property int checkState: checked ? Qt.Checked : Qt.Unchecked
	property var nextCheckState
	checkable: true
	padding: 6
	spacing: 6
	implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, __ch + topPadding + bottomPadding, implicitIndicatorHeight + topPadding + bottomPadding)
	onCheckStateChanged: Ctl.write(control, "checked", checkState === Qt.Checked)
	function __next() {
		let s = nextCheckState ? nextCheckState() : tristate ? (checkState + 1) % 3 : checked ? Qt.Unchecked : Qt.Checked
		Ctl.write(control, "checkState", s)
		Ctl.write(control, "checked", s === Qt.Checked)
	}
	contentItem: Text {
		leftPadding: control.indicator ? control.indicator.width + control.spacing : 0
		text: control.text
		font: control.font
		color: control.palette.windowText
		elide: Text.ElideRight
		verticalAlignment: Text.AlignVCenter
	}
	indicator: CheckIndicator {
		control: control
		x: control.text ? control.leftPadding : control.leftPadding + (control.availableWidth - width) / 2
		y: control.topPadding + (control.availableHeight - height) / 2
	}
}
