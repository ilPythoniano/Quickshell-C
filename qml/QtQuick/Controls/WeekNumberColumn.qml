import QtQuick
import QtQuick.NativeControls

Control {
	id: control
	property int month: new Date().getMonth()
	property int year: new Date().getFullYear()
	property var locale: Qt.locale()
	property var source: MonthDays { month: control.__month; year: control.year; locale: control.locale; rows: 6; step: 7 }
	property Component delegate: Text {
		required property int weekNumber
		text: weekNumber
		font: control.font
		color: control.palette.text
		horizontalAlignment: Text.AlignHCenter
		verticalAlignment: Text.AlignVCenter
	}
	readonly property int __month: month >= 0 && month <= 11 ? month : __kept
	property int __kept: 0
	spacing: 6
	leftPadding: 6
	rightPadding: 6
	onMonthChanged: { // one out of range is refused
		if (month >= 0 && month <= 11) { __kept = month; return }
		console.warn("month " + month + " is out of range [0...11]")
		Ctl.write(control, "month", __kept)
	}
	Component.onCompleted: cells.fit()
	contentItem: Column {
		spacing: control.spacing
		onWidthChanged: cells.fit()
		onHeightChanged: cells.fit()
		Repeater {
			id: cells
			model: control.source
			delegate: control.delegate
			function fit() { for (let i = 0; i < count; i++) size(itemAt(i)) }
			function size(k) {
				let h = (control.availableHeight - 5 * control.spacing) / 6
				if (k && control.availableWidth > 0) k.width = control.availableWidth
				if (k && h > 0) k.height = h
			}
			onItemAdded: (i, k) => size(k)
		}
	}
	background: Item {}
}
