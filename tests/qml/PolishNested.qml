// run: 300
import QtQuick
Item { id: root; property var results: []; width: 300; height: 200
	property int calls: 0
	Row { id: a; spacing: 2; Repeater { model: 3; Rectangle { width: 10 + index; height: 5 } } onImplicitWidthChanged: { calls++; b.ensurePolished(); root.ensurePolished() } }
	Column { id: b; spacing: 1; Repeater { model: 4; Rectangle { width: 5; height: 4 + a.width / 10 } } onImplicitHeightChanged: { calls++; a.ensurePolished() } }
	Timer { interval: 40; running: true; onTriggered: { root.results.push(a.width + " " + b.height); a.spacing = 5; b.spacing = 3; root.results.push(a.width + " " + b.height); a.ensurePolished(); b.ensurePolished(); root.results.push(a.width + " " + b.height); end.start() } }
	Timer { id: end; interval: 40; onTriggered: root.results.push(a.width + " " + b.height + " " + (calls > 3)) }
}
