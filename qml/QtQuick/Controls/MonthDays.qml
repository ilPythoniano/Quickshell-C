import QtQuick

ListModel { // the days a month shows, `step` days apart
	id: days
	property int month: new Date().getMonth()
	property int year: new Date().getFullYear()
	property var locale: Qt.locale()
	property int rows: 42
	property int step: 1
	readonly property string __key: month + "/" + year + "/" + locale.firstDayOfWeek + "/" + rows + "/" + step
	function __day(y, m, d) { let t = new Date(2000, m, d); t.setFullYear(y, m, d); return t }
	function __week(y, m, d) { // ISO: the week belongs to the year of its Thursday
		let t = new Date(0)
		t.setUTCFullYear(y, m, d)
		t.setUTCDate(t.getUTCDate() + 3 - (t.getUTCDay() + 6) % 7)
		return 1 + Math.floor((t.getTime() - new Date(t).setUTCMonth(0, 1)) / 6048e5)
	}
	function __fill() {
		let now = new Date().toDateString()
		let lead = (__day(year, month, 1).getDay() - locale.firstDayOfWeek + 7) % 7 || 7 // never the 1st in the first cell
		for (let i = 0; i < rows; i++) {
			let t = __day(year, month, 1 - lead + i * step), d = t.getDate(), m = t.getMonth(), y = t.getFullYear()
			let row = { date: t, day: d, today: t.toDateString() === now, weekNumber: __week(y, m, d), month: m, year: y }
			i < count ? set(i, row) : append(row)
		}
	}
	on__KeyChanged: __fill()
}
