import QtQuick
import "sub" as S
import "lib.js" as Lib
import "sub"

QtObject {
	id: root
	property int a: 2
	property int b: a * 3
	readonly property int c: a + b
	property string s: `v=${b}`
	property color col: "#80ff0000"
	property var obj: ({ k: 1, list: [1, 2, 3] })
	property alias inner: child.value
	property alias deep: child.sub
	property list<QtObject> things: [ Counter { id: child; value: root.a + 100 }, Counter { value: 5 } ]
	property Component comp: Counter { value: root.a }
	property int changes: 0
	property var log: []
	signal pinged(string who, int n)
	onBChanged: changes++
	onPinged: (who, n) => log.push(who + n)
	enum Mode { First, Second = 7, Third }
	component Local: QtObject { property int z: root.a * 10; required property string name }
	property Local loc: Local { name: "loc" }
	function add(x: int, y: int): int { return x + y + a }
	function fail() { return undefinedThing.foo }
	property var results: []
	function check(name, got, want) {
		const g = JSON.stringify(got), w = JSON.stringify(want)
		if (g !== w) results.push(`${name}: got ${g}, want ${w}`)
		checks++
	}
	property int checks: 0
	property Timer timer: Timer { interval: 5; running: true; repeat: true; onTriggered: root.ticks++ }
	property int ticks: 0
	property Connections con: Connections { target: child; function onValueChanged() { root.seen = child.value } }
	property int seen: -1
	property Binding bnd: Binding { target: root; property: "bound"; value: root.a * 2; when: root.useBinding }
	property bool useBinding: false
	property int bound: a + 1000
	property int gone: child ? 1 : 0
	Component.onCompleted: {
		check("binding", b, 6); check("readonly", c, 8); check("string", s, "v=6")
		a = 4
		check("rebind", [b, c, s], [12, 16, "v=12"])
		check("changes", changes, 2)
		check("color", [col.a.toFixed(2), col.r, String(col)], ["0.50", 1, "#80ff0000"])
		check("color eq", Qt.rgba(1, 0, 0, 1) == Qt.color("red"), true)
		check("color str eq", Qt.rgba(1, 0, 0, 1) == "#ff0000", true)
		check("alias", inner, 104)
		inner = 9
		check("alias write", [child.value, inner], [9, 9])
		check("seen", seen, 9)
		check("deep", deep.x, 1)
		check("list", [things.length, things[1].value], [2, 5])
		check("list iterate", things.map(t => t.value), [9, 5])
		check("lib", [Lib.twice(4), Lib.counter()], [8, 1])
		check("lib state", Lib.counter(), 2)
		check("singleton", [Glob.hello, S.Glob.hello], ["hi", "hi"])
		Glob.n = 5
		check("singleton binding", Glob.m, 6)
		check("enum", [Engine.First, Engine.Second, Engine.Mode.Third], [0, 7, 8])
		check("function", add(1, 2), 7)
		pinged("x", 3)
		check("signal", log, ["x3"])
		check("inline", [loc.z, loc.name], [40, "loc"])
		const o = comp.createObject(root, { extra: 3 })
		check("component", [o.value, o.extra], [4, 3])
		a = 5
		check("component live", o.value, 5)
		o.value = Qt.binding(() => a * 7)
		check("Qt.binding", o.value, 35)
		a = 6
		check("Qt.binding live", o.value, 42)
		o.destroy()
		check("arg", "%1-%2".arg("a").arg(2), "a-2")
		check("format", Qt.formatDateTime(new Date(2026, 0, 5, 7, 8, 9), "yyyy-MM-dd ddd hh:mm:ss 'at' h AP"), "2026-01-05 Mon 07:08:09 at 7 AM".replace("07:08", "07:08"))
		check("instanceof", [child instanceof Counter, child instanceof QtObject, loc instanceof Counter], [true, true, false])
		check("as", [(child as Counter) === child, loc as Counter], [true, null])
		check("bound", bound, 1006)
		useBinding = true
		check("Binding on", bound, 12)
		a = 7
		check("Binding live", bound, 14)
		useBinding = false
		check("Binding restore", bound, 1007)
		check("list concat", [...log, "y"], ["x3", "y"])
		check("optional", obj?.nothing?.x ?? "d", "d")
		check("json", JSON.stringify(obj), '{"k":1,"list":[1,2,3]}')
		check("tint", String(Qt.tint("#000000", "#80ffffff")), "#808080")
		let thrown = ""
		try { c = 4 } catch (e) { thrown = String(e) }
		check("readonly write", thrown.includes("read-only"), true)
		child.poked.connect(function(v) { root.seen = v })
		child.poked(77)
		check("connect", seen, 77)
		Qt.callLater(root.later, 1); Qt.callLater(root.later, 2)
	}
	property var laters: []
	function later(n) { laters.push(n) }
}
