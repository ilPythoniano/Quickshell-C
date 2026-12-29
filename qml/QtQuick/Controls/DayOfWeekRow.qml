import QtQuick

Control {
	id: control
	property var locale: Qt.locale()
	property var source: ListModel {
		id: names
		readonly property string key: control.locale.name
		function fill() {
			let l = control.locale
			for (let i = 0; i < 7; i++) {
				let d = (l.firstDayOfWeek + i) % 7
				let row = { day: d, longName: l.standaloneDayName(d, Locale.LongFormat), shortName: l.standaloneDayName(d, Locale.ShortFormat), narrowName: l.standaloneDayName(d, Locale.NarrowFormat) }
				i < count ? set(i, row) : append(row)
			}
		}
		onKeyChanged: fill()
	}
	property Component delegate: Text {
		required property string shortName
		text: shortName
		font: control.font
		color: control.palette.text
		horizontalAlignment: Text.AlignHCenter
		verticalAlignment: Text.AlignVCenter
	}
	spacing: 6
	topPadding: 6
	bottomPadding: 6
	Component.onCompleted: cells.fit()
	contentItem: Row {
		spacing: control.spacing
		onWidthChanged: cells.fit()
		onHeightChanged: cells.fit()
		Repeater {
			id: cells
			model: control.source
			delegate: control.delegate
			function fit() { for (let i = 0; i < count; i++) size(itemAt(i)) }
			function size(k) {
				let w = (control.availableWidth - 6 * control.spacing) / 7
				if (k && w > 0) k.width = w
				if (k && control.availableHeight > 0) k.height = control.availableHeight
			}
			onItemAdded: (i, k) => size(k)
		}
	}
	background: Item {}
}
