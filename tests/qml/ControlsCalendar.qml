// run: 300
import QtQuick
import QtQuick.Controls

Item {
	id: root
	width: 640
	height: 480
	property var results: []
	property int live: 0
	component Grid7: MonthGrid {
		width: 246
		height: 210
		delegate: Item {
			required property var model
			readonly property string cell: model.day + (model.month === undefined ? "?" : "/" + model.month + "/" + model.year)
			readonly property string iso: model.date.toISOString()
			readonly property int week: model.weekNumber
			readonly property bool now: model.today
		}
	}
	component Names: DayOfWeekRow {
		width: 246
		height: 32
		delegate: Item { required property var model; implicitHeight: 9; readonly property string cell: [model.day, model.longName, model.shortName, model.narrowName].join(" ") }
	}
	component Weeks: WeekNumberColumn {
		width: 40
		height: 210
		delegate: Item { required property var model; implicitWidth: 9; readonly property string cell: String(model.weekNumber) }
	}
	function cells(c) { return Array.from(c.contentItem.children).filter(k => k.cell !== undefined) }
	function say(...a) { results.push(a.join(" ")) }
	function grid(n, g) {
		let k = cells(g)
		say(n, g.title, k.length, k[0].iso, k[41].iso)
		for (let r = 0; r < 6; r++) say(n, r, k.slice(r * 7, r * 7 + 7).map(c => c.cell).join(" "), "week", k[r * 7].week, k[r * 7 + 6].week)
	}
	Grid7 { id: feb; month: 1; year: 2024; locale: Qt.locale("en_US") }
	Grid7 { id: febIt; month: Calendar.February; year: 2024; locale: Qt.locale("it_IT") }
	Grid7 { id: apr; month: Calendar.April; year: 2024; locale: Qt.locale("de_DE") }
	Grid7 { id: sep; onReleased: d => root.say("released", d.getDate()); onClicked: d => root.say("clicked", d.getDate()); onPressAndHold: d => root.say("held", d.getDate()); month: Calendar.September; year: 2024; locale: Qt.locale("en_US") }
	Grid7 { id: turn; month: Calendar.December; year: 2020; locale: Qt.locale("it_IT"); onTitleChanged: root.live++ }
	Grid7 { id: now }
	MonthGrid { id: free; delegate: Item { required property var model; property int cell: 0; implicitWidth: 9; implicitHeight: 9 } }
	Names { id: us; locale: Qt.locale("en_US") }
	Names { id: it; locale: Qt.locale("it_IT") }
	Names { id: de; locale: Qt.locale("de_DE") }
	Weeks { id: wUs; month: 0; year: 2021; locale: Qt.locale("en_US") }
	Weeks { id: wIt; month: 0; year: 2021; locale: Qt.locale("it_IT") }
	Weeks { id: wDe; month: 11; year: 2024; locale: Qt.locale("de_DE") }
	CalendarModel { id: cm; from: new Date(2023, 10, 15); to: new Date(2025, 1, 3) }
	CalendarModel { id: none; from: new Date(2025, 1, 1); to: new Date(2024, 1, 1) }
	ListView {
		id: list
		width: 100; height: 60
		model: cm
		delegate: Item { required property int month; required property int year; required property int index; width: 100; height: 20; readonly property string cell: index + ":" + month + "/" + year }
	}
	Component.onCompleted: {
		live = 0
		grid("feb", feb)
		grid("febIt", febIt)
		grid("apr", apr)
		grid("sep", sep)
		grid("turn", turn)
		turn.month = Calendar.January
		turn.year = 2021
		grid("turned", turn)
		turn.month = 12
		say("month 12", turn.month)
		apr.year = 2025
		say("title", apr.title, febIt.title)
		febIt.locale = Qt.locale("de_DE")
		say("title", febIt.title)
		febIt.month = 2
		say("title", febIt.title)
		turn.locale = Qt.locale("en_US")
		grid("us", turn)
		say("today", cells(now).filter(k => k.now).length)
		for (let r of [us, it, de]) say("names", cells(r).map(c => c.cell).join(", "))
		us.locale = Qt.locale("de_DE")
		say("names", cells(us)[0].cell)
		for (let w of [wUs, wIt, wDe]) say("weeks", cells(w).map(c => c.cell).join(" "))
		wDe.month = 0
		say("weeks", cells(wDe).map(c => c.cell).join(" "))
		say("enum", Calendar.January, Calendar.June, Calendar.December)
		say("model", cm.count, cm.from.toISOString(), cm.to.toISOString())
		say("at", [0, 1, 2, 15, 16, -1].map(i => cm.monthAt(i) + "/" + cm.yearAt(i)).join(" "))
		say("of", cm.indexOf(new Date(2023, 10, 1)), cm.indexOf(new Date(2024, 1, 29)), cm.indexOf(2025, 1), cm.indexOf(2025, 2), cm.indexOf(2023, 9), cm.indexOf(new Date(2026, 1, 1)))
		say("none", none.count, none.indexOf(2024, 5))
		say("list", list.count, list.itemAtIndex(0).cell, list.itemAtIndex(2).cell)
		cm.to = new Date(2023, 11, 31)
		say("shorter", cm.count, list.count)
		say("live", live)
		for (let n of ["released", "clicked", "pressAndHold"]) sep[n](new Date(2024, 8, 5))
	}
	Timer {
		interval: 100
		running: true
		onTriggered: {
			let k = cells(feb)
			say("size", k[0].width, k[0].height, k[8].x, k[8].y)
			say("names", cells(it)[1].width, cells(it)[1].height, cells(it)[1].x)
			say("weeks", cells(wIt)[1].width, cells(wIt)[1].height, cells(wIt)[1].y)
			say("free", free.implicitWidth, free.implicitHeight, cells(free)[8].x, cells(free)[8].y)
			feb.spacing = 0
			feb.width = 280
			say("wider", k[0].width, k[0].height)
			say("role", "date" in k[0].model, k[0].model.date.getHours())
			root.results = results
		}
	}
}
