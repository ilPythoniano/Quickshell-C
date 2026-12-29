import QtQuick
Item {
	id: root
	property var results: []
	property color a: "red"
	property color b: "#ff0000"
	property point p: Qt.point(1, 2)
	property point p2: "1,2"
	property font f; property font f2
	property date d: new Date(5)
	property date d2: new Date(5)
	property url u: "file:///a"
	property url u2: "file:///a"
	Rectangle { id: r; color: "red" }
	Component.onCompleted: {
		const t = (...v) => results.push(v.map(String).join())
		t(a == b, a === b, a != b, a !== b, r.color == a, a == "red", a == "#ff0000", a === "#ff0000", a == Qt.rgba(1, 0, 0, 1), a == "blue", a == null)
		t(p == p2, p === p2, Qt.point(1, 2) == Qt.point(1, 2), Qt.point(1, 2) === Qt.point(1, 3), Qt.size(1, 2) == Qt.size(1, 2), Qt.point(1, 2) == Qt.size(1, 2))
		t(Qt.rect(1, 2, 3, 4) == Qt.rect(1, 2, 3, 4), Qt.vector3d(1, 2, 3) == Qt.vector3d(1, 2, 3), Qt.vector2d(1, 2) === Qt.vector2d(1, 2), Qt.quaternion(1, 0, 0, 0) == Qt.quaternion(1, 0, 0, 0), Qt.matrix4x4() == Qt.matrix4x4())
		t(f == f2, f === f2, Qt.font({ family: "a" }) == Qt.font({ family: "a" }), Qt.font({ family: "a" }) == Qt.font({ family: "b" }))
		t(d == d2, u == u2, u === u2, u == "file:///a", u == Qt.resolvedUrl("file:///a"))
		t([a].indexOf(b), [a].includes(b), [p].indexOf(p2), Object.is(a, b), [1, a].findIndex(x => x == b))
		f.bold = true; t(f == f2)
		switch (a) { case b: t("switch"); break; default: t("no switch") }
		const m = new Map(); m.set(a, 1); t(m.has(b), new Set([a, b]).size)
		t({} == {}, [] == [], root == root, root === r)
	}
}
