import QtQuick
Item {
	id: root
	property var results: []
	property point p; property size s; property rect r; property vector2d v2; property vector3d v3; property vector4d v4; property quaternion q; property matrix4x4 m; property date d; property font f
	property point ps: "3,4"; property size ss: "5x6"; property rect rs: "1,2,3x4"; property vector3d vs: "1,2,3"; property vector2d v2s: "1,2"; property vector4d v4s: "1,2,3,4"; property quaternion qs: "1,2,3,4"
	property point c: p
	property var w: ps
	property real px: p.x
	property real rr: r.right
	property int hits: 0
	onPChanged: hits++
	Component.onCompleted: {
		const t = (...v) => results.push(v.map(String).join(" | "))
		t(p, s, r, v2, v3, v4, q); t(m); t(d, f.family === Qt.application.font.family, f.bold)
		t(ps, ss, rs, vs, v2s, v4s, qs)
		p.x = 5; t(p, px, c, hits); p = Qt.point(7, 8); t(p, px, c, hits); p = Qt.point(7, 8); t(hits)
		let k = p; k.y = 9; t(p, c, hits)
		w.x = 100; t(w, ps)
		r.width = 50; t(r, rr); r = Qt.rect(1, 1, 1, 1); t(rr)
		t(JSON.stringify(rs)); t(JSON.stringify(ps)); t(JSON.stringify(ss)); t(JSON.stringify(vs)); t(Object.keys(rs), "x" in rs, "left" in rs, typeof rs, rs.nothing)
		p = { x: 1, y: 2 }; t(p)
		const g = (name, fn) => { try { fn(); t(name, "ok") } catch (e) { t(name, "throws") } }
		g("undefined", () => { p = undefined }); g("null", () => { p = null }); g("number", () => { p = 3 }); g("bad text", () => { p = "x" }); g("size", () => { p = Qt.size(1, 2) }); g("text", () => { p = "8,9" }); t(p)
		g("unknown", () => { p.foo = 1 }); g("left", () => { r.left = 1 }); t(r)
		f.bold = true; t(f.bold); d = new Date(0); t(d.getTime())
		p.x = 2.5; t(p.x); v2.x = .1; t(v2.x === .1, v2.x === Math.fround(.1))
	}
}
