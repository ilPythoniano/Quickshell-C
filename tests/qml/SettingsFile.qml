// run: 1000
// Reads SettingsFile.ini, written by real Qt from SettingsWrite.qml. Nothing here may change that file.
import QtQuick
import QtCore
Item { id: root; property var results: []; property string other: ""
	function show(v) { return v instanceof Date ? "date " + [v.getFullYear(), v.getMonth(), v.getDate(), v.getHours(), v.getMinutes(), v.getSeconds(), v.getMilliseconds()].join() : v && v.width !== undefined && v.x !== undefined ? "rect " + [v.x, v.y, v.width, v.height].join() : typeof v + " " + JSON.stringify(v && v.length === 6 && typeof v !== "string" ? Array.from(v).map(x => x instanceof Date ? show(x) : x) : v) }
	Settings { id: a; location: Qt.resolvedUrl("SettingsFile.ini")
		property int n: 1; property bool yes; property string s; property string at; property string empty: "e"; property color c; property var list; property var one; property var nums: [0]; property var none: 5; property var undef: 4; property var nul: 3; property var obj
		property point pt; property size sz; property rect rc; property date dt; property var two; property real a1; property real a4; property real r7; property real r9; property int r6: 7; property var i1; property list<string> ls; property string nulz; property string emo; property vector3d v3
		property var strs; property string x1; property var vk; property var arr0; property int z_é
		property alias sp: root.other }
	Settings { id: b; location: Qt.resolvedUrl("SettingsFile.ini"); category: "General"; property int q: 0 }
	Settings { id: d; location: Qt.resolvedUrl("SettingsFile.ini"); category: "/😀 ~x//süb/"; property int q: 0 }
	Settings { id: e; location: Qt.resolvedUrl("SettingsFile.ini"); property int yes: 3; property bool n; property string r6; property real x2: 2; property bool s; property var a2: 0; property var c: 1; property var pt: "p"; property color dt: "blue"; property var list: "l"; property var obj: "o"; property var num: false }
	Component.onCompleted: { const r = root.results
		for (const k of ["n", "yes", "s", "at", "empty", "list", "one", "nums", "none", "undef", "nul", "obj", "pt", "sz", "rc", "dt", "two", "a1", "a4", "r7", "r9", "r6", "i1", "ls", "nulz", "emo", "strs", "x1", "arr0", "z_é"]) r.push(k + " " + show(a[k]) + " <- " + show(a.value(k)))
		r.push("c " + a.c + " " + a.value("c") + " sp " + show(root.other) + " v3 " + a.v3 + " vk " + a.vk + " " + a.value("vq"))
		for (const k of ["yes", "n", "r6", "x2", "s", "a2", "list", "obj", "num", "pt"]) r.push("e." + k + " " + show(e[k]))
		r.push("e " + e.c + " " + e.dt)
		r.push("groups " + b.q + d.q + show(a.value("b/c")) + show(a.value("a-b/q")) + show(a.value("General/q")) + show(a.value("direct key/with%odd/more")) + show(a.value("Üñ")) + show(b.value("n", [1])) + show(a.value("ab")) + show(a.value("AB")))
	}
}
