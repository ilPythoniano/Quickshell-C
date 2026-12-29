// run: 1200
// Everything that is stored, by property and by setValue(); SettingsFile.ini is the file real Qt leaves.
import QtQuick
import QtCore
Item { id: root; property var results: []
	property string dir: StandardPaths.writableLocation(StandardPaths.GenericConfigLocation)
	function show(v) { return v instanceof Date ? "date " + [v.getFullYear(), v.getMonth(), v.getDate(), v.getHours(), v.getMinutes(), v.getSeconds(), v.getMilliseconds()].join() : v && v.width !== undefined && v.x !== undefined ? "rect " + [v.x, v.y, v.width, v.height].join() : typeof v + " " + JSON.stringify(v && v.length === 6 && typeof v !== "string" ? Array.from(v).map(x => x instanceof Date ? show(x) : x) : v) }
	Settings { id: w; location: root.dir + "/w.ini"
		property int n: 5; property bool yes: true; property string s: "héllo, \"w\"; =\\ x\n\tend "; property string at: "@home"; property string empty: ""; property color c: "#80123456"; property url u: "file:///a%20b"
		property var list: ["a", "b,c", ""]; property var one: ["only"]; property var nums: [1, 2.5, true]; property var none: []; property var undef; property var nul: null
		property var obj: ({k: 1, z: {q: "x"}, l: [1, "é"]}); property point pt: Qt.point(1.5, -2); property size sz: Qt.size(3, 4); property rect rc: Qt.rect(1, 2, 3.25, 4); property date dt: new Date(2024, 1, 29, 12, 30, 15, 250)
		property var two: [[1, 2], {a: 1}, "@z", new Date(2024, 1, 29), 1e10, -0.5]
		property var nest: ({d: new Date(2024, 1, 29, 12), c: Qt.rgba(1, 0, 0, 1), p: Qt.point(1, 2), u: undefined, n: null, b: true, r: 0.5, big: 1e10, e: "", el: [], eo: {}})
		property real a1: 100000; property real a2: 10000; property real a3: 12345678; property real a4: 0.00015; property real a5: 0.001; property real a6: 0.0123; property real a7: 1234567; property real a8: 0.000012; property real a9: 1500000; property real b1: 1.5e10; property real b3: 123456
		property real r1: 1e10; property real r3: 1e17; property real r4: 0.00001; property real r5: 0.0001; property real r6: 123456789.5; property real r7: 1e300; property real r8: NaN; property real r9: Infinity; property real r10: 1 / 3; property real r12: 123456789012345680000; property real r13: 1.5e-7
		property var i1: 4294967296; property list<string> ls: ["a"]; property string emo: "€😀\x01f"; property vector3d v3: Qt.vector3d(1, 2, 3); property string sp: " x"; property var strs: ["", ""]
		property string x1: "@Variant(é4)"; property string x2: "tab\tq"; property var vk: Qt.vector2d(1, 2); property var vq: Qt.quaternion(1, 2, 3, 4); property var arr0: [[], "é"]; property int _z: 1; property int z_é: 2; property int aB: 1; property int ab: 1 }
	Settings { location: w.location; category: "a-b"; property int q: 1 }
	Settings { location: w.location; category: "a"; property int q: 1 }
	Settings { location: w.location; category: "Zed"; property int q: 1 }
	Settings { location: w.location; category: "General"; property int q: 1 }
	Settings { location: w.location; category: "😀 ~x/süb"; property int q: 1 }
	Component.onCompleted: {
		results.push("early " + show(w.value("n")) + show(w.value("n", "def")))
		w.setValue("b//c/", 1); w.setValue("direct key/with%odd/more", "v 1"); w.setValue("Üñ", 3); w.setValue("gone", undefined); w.setValue("num", 1.5); w.setValue("day", new Date(2024, 1, 29)); w.setValue("co", Qt.rgba(0, 0, 1, 1)); w.setValue("nix", null); w.setValue("nulz", "a\u0000b")
		results.push("now " + show(w.value("b/c")) + show(w.value("/b//c")) + show(w.value("Üñ")) + show(w.value("gone", "D")) + show(w.value("day")) + show(w.value("nix", "D")) + String(w.value("co")))
		w.sync(); results.push("sync " + show(w.value("n")))
	}
	Timer { interval: 900; running: true; onTriggered: { for (const k of ["n", "yes", "s", "list", "one", "nums", "none", "obj", "undef", "nul", "pt", "sz", "dt", "two", "i1", "ls", "nulz", "emo", "r6", "r12"]) root.results.push(k + " " + root.show(w.value(k))) } }
}
