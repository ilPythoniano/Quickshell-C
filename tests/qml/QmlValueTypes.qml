import QtQuick
Item {
	id: t
	property color c: "#80336699"
	property vector3d v3: Qt.vector3d(1, 2, 3)
	function show(v) { try { const r = v(); return typeof r + " " + String(r) } catch (e) { return "ERR " + e.message } }
	property var results: {
		const m = Qt.matrix4x4(2, 0, 0, 5, 0, 3, 0, 6, 0, 0, 4, 7, 0, 0, 0, 1), k = Qt.matrix4x4(1, 2, 3, 4, 0, 1, 4, 2, 5, 6, 0, 1, 0, 0, 1, 2);
		const q = Qt.quaternion(1, 2, 3, 4), r = Qt.quaternion(0.5, 0.5, 0.5, 0.5), v4 = Qt.vector4d(1, 2, 3, 4), v2 = Qt.vector2d(3, 4), v3 = Qt.vector3d(1, 2, 3);
		const L = [];
		for (const g of [() => c.alpha(0.25), () => c.lighter(), () => c.lighter(1.2), () => c.darker(), () => c.darker(3), () => c.tint("#40ff0000"), () => c.valid, () => c.rgba, () => Qt.color("red").alpha(0.5),
			() => m, () => m.row(0), () => m.column(3), () => m.determinant(), () => k.determinant(), () => k.inverted(), () => m.inverted(), () => m.transposed(), () => m.times(k), () => m.times(2), () => m.times(v4), () => m.times(v3), () => k.times(v3), () => m.plus(k), () => m.minus(k), () => m.fuzzyEquals(k), () => m.fuzzyEquals(m), () => m.fuzzyEquals(k, 100), () => m.m11, () => m.map(Qt.point(1, 2)), () => m.map(v3), () => m.mapRect(Qt.rect(1, 2, 3, 4)),
			() => { const x = Qt.matrix4x4(); x.translate(Qt.vector3d(1, 2, 3)); return x }, () => { const x = Qt.matrix4x4(); x.translate(v3); x.scale(2); x.rotate(90, Qt.vector3d(0, 0, 1)); return x }, () => { const x = Qt.matrix4x4(); x.scale(2, 3, 4); return x }, () => { const x = Qt.matrix4x4(); x.scale(Qt.vector3d(2, 3, 4)); return x }, () => { const x = Qt.matrix4x4(); x.rotate(r); return x }, () => { const x = Qt.matrix4x4(); x.rotate(30, Qt.vector3d(1, 1, 0)); return x }, () => { const x = Qt.matrix4x4(); x.lookAt(Qt.vector3d(0, 0, 5), Qt.vector3d(0, 0, 0), Qt.vector3d(0, 1, 0)); return x }, () => { const x = Qt.matrix4x4(); return x.translate(v3) }, () => Qt.matrix4x4([1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16]),
			() => q, () => q.conjugated(), () => q.inverted(), () => q.length(), () => q.normalized(), () => q.dotProduct(r), () => q.times(r), () => q.times(2), () => q.times(v3), () => r.times(v3), () => q.plus(r), () => q.minus(r), () => r.toEulerAngles(), () => Qt.quaternion(1, 0.2, 0.3, 0.4).toEulerAngles(), () => q.toVector4d(), () => q.fuzzyEquals(r), () => q.fuzzyEquals(q), () => q.fuzzyEquals(r, 10), () => q.scalar,
			() => v2.toVector3d(), () => v2.toVector4d(), () => v3.toVector2d(), () => v3.toVector4d(), () => v4.toVector2d(), () => v4.toVector3d(), () => v2.length(), () => v3.crossProduct(v2.toVector3d()), () => v3.times(m), () => v4.times(m), () => Qt.vector3d(0, 0, 0).normalized(), () => t.v3.toVector2d(),
			() => Qt.rect(1, 2, 3, 4), () => Qt.vector3d(1, 2, 3).fuzzyEquals(Qt.vector3d(1, 2, 3.00001)), () => Qt.size(3, 4)]) L.push(L.length + " " + show(g));
		return L;
	}
}
