// Synchronizer: two or more properties kept the same.
import QtQuick
import Qt.labs.synchronizer
Item {
	id: root
	property var results: []
	function r(...a) { results.push(a.join(" ")) }
	property string txt: "init"
	property int num: 3
	QtObject { id: a; property string v: "a0"; Synchronizer on v { id: sa; property alias source: root.txt } }
	QtObject { id: b; property string v: "b0"; Synchronizer on v { id: sb; sourceObject: a; sourceProperty: "v" } }
	QtObject { id: c; property int v: 1 }
	QtObject { id: d; property int v: 2 }
	QtObject { id: e; property int v: 5 }
	Synchronizer { id: sc; sourceObject: c; sourceProperty: "v"; targetObject: d; targetProperty: "v" }
	Synchronizer { id: multi; property alias p: root.num; property alias q: e.v }
	QtObject { id: clamp; property int raw: 0; property int v: raw; onVChanged: if (v > 10) v = 10 }
	QtObject { id: f; property int v: 7 }
	Synchronizer { id: sf; sourceObject: f; sourceProperty: "v"; targetObject: clamp; targetProperty: "v"
		onValueBounced: (o, p) => root.r("bounced", o === f, o === clamp, p); onValueIgnored: (o, p) => root.r("ignored", o === f, o === clamp, p) }
	QtObject { id: g; property int src: 1; property int v: src * 2 }
	QtObject { id: h; property int v: 0 }
	Synchronizer { sourceObject: g; sourceProperty: "v"; targetObject: h; targetProperty: "v" }
	property bool on: true
	QtObject { id: w; property bool v: false; Synchronizer on v { property alias source: root.on } }
	function all(t) { r(t, root.txt, a.v, b.v, "|", c.v, d.v, "|", root.num, e.v, "|", f.v, clamp.v, "|", g.v, h.v, "|", root.on, w.v) }
	Component.onCompleted: {
		all("start");
		r("props", sa.sourceObject, sa.sourceProperty, sa.targetObject === a, sa.targetProperty, sc.sourceObject === c, multi.targetObject);
		root.txt = "one"; all("1");
		a.v = "two"; all("2");
		b.v = "three"; all("3");
		c.v = 9; all("4"); d.v = 8; all("5");
		root.num = 40; all("6"); e.v = 41; all("7");
		f.v = 9; all("8"); f.v = 50; all("9"); clamp.v = 4; all("10");
		h.v = 100; all("11"); g.src = 5; all("12"); g.v = 6; all("13"); g.src = 7; all("14");
		w.v = false; all("15"); root.on = true; all("16");
		sc.targetObject = e; all("17"); c.v = 77; all("18");
		sc.sourceProperty = "nope"; c.v = 1; all("19");
	}
}
