import QtQuick
import Qt.labs.synchronizer
Item {
	id: root
	property var results: []
	function r(...a) { results.push(a.join(" ")) }
	component Q: QtObject { property int v }
	Q { id: a1; v: 1 } Q { id: a; v: 2; Synchronizer on v { property alias source: a1.v } }
	Q { id: b1; v: 1 } Q { id: b; v: 2; Synchronizer on v { property alias target: b1.v } }
	Q { id: c1; v: 1 } Q { id: c2; v: 5 } Q { id: c; v: 2; Synchronizer on v { property alias x: c1.v; property alias source: c2.v } }
	Q { id: d1; v: 1 } Q { id: d2; v: 5 } Synchronizer { property alias target: d1.v; property alias source: d2.v }
	Q { id: e1; v: 1 } Q { id: e2; v: 5 } Synchronizer { property alias x: e1.v; property alias source: e2.v }
	Q { id: f1; v: 1 } Q { id: f2; v: 5 } Q { id: f; v: 2; Synchronizer on v { property alias source: f1.v; sourceObject: f2; sourceProperty: "v" } }
	Q { id: g1; v: 1 } Q { id: g; v: 2; Synchronizer on v { property int source: 3; property alias x: g1.v } }
	Q { id: h1; v: 1 } Q { id: h; v: 2; Synchronizer on v { property alias source: h1.v } }
	Q { id: i1; v: 1 } Q { id: i2; v: 5 } Q { id: i; v: 2; Synchronizer on v { property alias a: i1.v; property alias b: i2.v } }
	Q { id: j1; v: 1 } Q { id: j; v: 2; Synchronizer on v { sourceObject: j1; sourceProperty: "v" } }
	property int k1: 1; Q { id: k; v: 2; Synchronizer on v { property alias source: root.k1 } }
	property int l1: 1; Q { id: l; v: 2; Synchronizer on v { property alias other: root.l1 } }
	Synchronizer on m1 { property alias x: root.m2 } property int m1: 1; property int m2: 2
	Component.onCompleted: r("a", a.v, a1.v, "b", b.v, b1.v, "c", c.v, c1.v, c2.v, "d", d1.v, d2.v, "e", e1.v, e2.v, "f", f.v, f1.v, f2.v, "g", g.v, g1.v, "h", h.v, h1.v, "i", i.v, i1.v, i2.v, "j", j.v, j1.v, "k", k.v, k1, "l", l.v, l1, "m", m1, m2)
}
