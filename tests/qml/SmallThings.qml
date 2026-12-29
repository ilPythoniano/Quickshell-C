import QtQuick
Item {
	id: root
	property var results: []
	Item { id: a; Rectangle { x: -5; y: 7; width: 30; height: 20 } Rectangle { id: r; x: 50; y: -3; width: 4; height: 90 } }
	property real edge: a.childrenRect.right
	Path { id: p; startX: 10; startY: 20; PathLine { x: 110; y: 20 } PathLine { x: 110; y: 220 } }
	PathView { id: v; width: 200; height: 50; model: 4; delegate: Item { width: 10; height: 10 } path: Path { startX: 0; startY: 5; PathLine { x: 200; y: 5 } } }
	Component.onCompleted: {
		const c = a.childrenRect
		results.push([c.left, c.top, c.right, c.bottom, edge].join())
		r.x = 70
		results.push([a.childrenRect.right, edge].join())
		for (const t of [0, .25, .5, 1, 2, -1]) { const q = p.pointAtPercent(t); results.push(t + ": " + q.x.toFixed(1) + " " + q.y.toFixed(1)) }
		results.push(String(v.itemAtIndex(2).x === v.itemAtIndex(1).x), String(v.itemAtIndex(9)))
		a.update()
	}
}
