import QtQuick
import QtQuick.NativeControls

ListModel {
	id: months
	property date from: new Date(-62135596800000)
	property date to: new Date(8640000000000000)
	readonly property string __key: from.getTime() + "/" + to.getTime()
	readonly property int __first: from.getUTCFullYear() * 12 + from.getUTCMonth()
	function __utc(d) { // the day of a date, at midnight UTC
		if (d.getTime() % 864e5 === 0) return d
		let t = new Date(0)
		t.setUTCFullYear(d.getFullYear(), d.getMonth(), d.getDate())
		return t
	}
	function __index(d) { let t = __utc(d); return t.getUTCFullYear() * 12 + t.getUTCMonth() - __first }
	function monthAt(i) { return ((__first + i) % 12 + 12) % 12 }
	function yearAt(i) { return Math.floor((__first + i) / 12) }
	function indexOf(a, b) { return Math.max(-1, b === undefined ? __index(a) : a * 12 + b - __first) }
	function __fill() {
		clear()
		for (let i = 0, n = Math.min(__index(to) + 1, 12000); i < n; i++) append({ month: monthAt(i), year: yearAt(i) }) // a thousand years at most
	}
	function __take(name) { let t = __utc(months[name]); if (t.getTime() !== months[name].getTime()) Ctl.write(months, name, t) }
	onFromChanged: __take("from")
	onToChanged: __take("to")
	on__KeyChanged: __fill()
}
