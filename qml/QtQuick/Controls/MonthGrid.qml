import QtQuick
import QtQuick.NativeControls

Control {
	id: control
	__scope: true
	property int month: new Date().getMonth()
	property int year: new Date().getFullYear()
	property var locale: Qt.locale()
	property string title: __title
	property var source: MonthDays { month: control.__month; year: control.year; locale: control.locale }
	property Component delegate: Text {
		required property var model
		text: model.day
		font: control.font
		color: control.palette.text
		opacity: model.month === control.month ? 1 : 0.5
		horizontalAlignment: Text.AlignHCenter
		verticalAlignment: Text.AlignVCenter
	}
	readonly property int __month: month >= 0 && month <= 11 ? month : __kept
	property int __kept: 0
	property string __title // as in Qt a locale with the same first day of the week leaves it until the month changes
	readonly property string __key: __month + "/" + year + "/" + locale.firstDayOfWeek
	property var __date: null
	signal pressed(date date)
	signal released(date date)
	signal clicked(date date)
	signal pressAndHold(date date)
	focusPolicy: Qt.TabFocus
	activeFocusOnTab: true
	spacing: 6
	onMonthChanged: { // one out of range is refused
		if (month >= 0 && month <= 11) { __kept = month; return }
		console.warn("month " + month + " is out of range [0...11]")
		Ctl.write(control, "month", __kept)
	}
	on__KeyChanged: {
		let l = Qt.locale()
		if (__title || l.firstDayOfWeek !== locale.firstDayOfWeek) l = locale
		__title = l.standaloneMonthName(__month) + " " + year
	}
	Component.onCompleted: cells.fit()
	function __at(x, y) {
		for (let i = 0; i < cells.count; i++) {
			let k = cells.itemAt(i)
			if (k && x >= k.x + leftPadding && y >= k.y + topPadding && x < k.x + leftPadding + k.width && y < k.y + topPadding + k.height) return source.get(i).date
		}
		return null
	}
	function __press(d) { // every move lets go and presses again, as in Qt
		__drop(false)
		__date = d
		if (d) pressed(d)
	}
	function __drop(click) {
		let d = __date
		__date = null
		if (!d) return
		released(d)
		if (click) clicked(d)
	}
	MouseArea {
		anchors.fill: parent
		onPressed: m => control.__press(control.__at(m.x, m.y))
		onPositionChanged: m => control.__press(control.__at(m.x, m.y))
		onPressAndHold: if (control.__date) control.pressAndHold(control.__date)
		onReleased: control.__drop(true)
		onCanceled: control.__drop(false)
	}
	contentItem: Grid {
		z: 1
		rows: 6
		columns: 7
		rowSpacing: control.spacing
		columnSpacing: control.spacing
		onWidthChanged: cells.fit()
		onHeightChanged: cells.fit()
		Repeater {
			id: cells
			model: control.source
			delegate: control.delegate
			function fit() { for (let i = 0; i < count; i++) size(itemAt(i)) }
			function size(k) {
				let w = (control.availableWidth - 6 * control.spacing) / 7, h = (control.availableHeight - 5 * control.spacing) / 6
				if (k && w > 0) k.width = w
				if (k && h > 0) k.height = h
			}
			onItemAdded: (i, k) => size(k)
		}
	}
	background: Item {}
}
