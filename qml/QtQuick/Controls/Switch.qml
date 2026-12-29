import QtQuick
import QtQuick.NativeControls

AbstractButton {
	id: control
	property real __drag: -1
	property real __from
	readonly property real position: __drag >= 0 ? __drag : checked ? 1 : 0
	readonly property real visualPosition: mirrored ? 1 - position : position
	checkable: true
	padding: 6
	spacing: 6
	implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, __ch + topPadding + bottomPadding, implicitIndicatorHeight + topPadding + bottomPadding)
	function __next() {
		let on = __drag >= 0 ? __drag > 0.5 : !checked
		__drag = -1
		Ctl.write(control, "checked", on)
	}
	Connections { // the handle follows the pointer
		target: control.__area
		function onPressed(m) { control.__drag = -1; control.__from = m.x }
		function onPositionChanged(m) {
			let i = control.indicator
			if (!i || !control.pressed || control.__drag < 0 && Math.abs(m.x - control.__from) < 10) return
			let p = Math.max(0, Math.min(1, (m.x - i.x) / Math.max(1, i.width)))
			control.__drag = control.mirrored ? 1 - p : p
		}
		function onReleased() { if (control.__drag >= 0 && !control.__area.containsMouse) control.click() }
		function onCanceled() { control.__drag = -1 }
	}
	contentItem: Text {
		leftPadding: control.indicator && !control.mirrored ? control.indicator.width + control.spacing : 0
		rightPadding: control.indicator && control.mirrored ? control.indicator.width + control.spacing : 0
		text: control.text
		font: control.font
		color: control.palette.text
		elide: Text.ElideRight
		verticalAlignment: Text.AlignVCenter
	}
	indicator: SwitchIndicator {
		control: control
		x: !control.text ? control.leftPadding + (control.availableWidth - width) / 2 : control.mirrored ? control.width - width - control.rightPadding : control.leftPadding
		y: control.topPadding + (control.availableHeight - height) / 2
	}
}
