import QtQuick
import QtQuick.Shapes
Item {
	id: r
	width: 300; height: 300
	property var results: []
	Shape { id: a; ShapePath { strokeWidth: 4; startX: 20; startY: 10; PathLine { x: 100; y: 10 } PathLine { relativeX: 0; relativeY: 50 } } }
	Shape { id: b; ShapePath { strokeColor: "transparent"; startX: 20; startY: 10; PathLine { x: 100; y: 10 } PathLine { relativeX: 0; relativeY: 50 } } }
	Shape { id: c; ShapePath { id: cp; strokeWidth: 2; PathSvg { path: "M 10 10 L 30 10 L 30 40 z" } } }
	Shape { id: d; ShapePath { strokeWidth: -1; PathAngleArc { centerX: 50; centerY: 50; radiusX: 40; radiusY: 30; startAngle: 0; sweepAngle: 90 } } }
	Shape { id: e }
	Shape { id: f; ShapePath { strokeWidth: 0; PathRectangle { x: 5; y: 6; width: 50; height: 20; radius: 4 } } }
	ShapePath { id: sp }
	function br(s) { let q = s.boundingRect; return [q.x, q.y, q.width, q.height].map(v => Math.round(v * 100) / 100).join(" ") }
	Timer { interval: 60; running: true; onTriggered: {
		let o = []
		for (let [n, s] of [["a", a], ["b", b], ["c", c], ["d", d], ["e", e], ["f", f]]) o.push(n + " " + s.implicitWidth.toFixed(2) + " " + s.implicitHeight.toFixed(2) + " | " + br(s) + " | " + s.width.toFixed(2))
		o.push([sp.strokeColor, sp.fillColor, sp.strokeWidth, sp.capStyle, sp.joinStyle, sp.fillRule, sp.miterLimit, sp.strokeStyle, sp.dashPattern, sp.dashOffset, sp.startX, sp.scale, sp.pathElements.length].join(" "))
		o.push([a.fillMode, a.preferredRendererType, a.rendererType, a.containsMode, a.status, a.asynchronous, a.vendorExtensionsEnabled, a.data.length, a.horizontalAlignment].join(" "))
		o.push([ShapePath.RoundCap, ShapePath.SquareCap, ShapePath.FlatCap, ShapePath.MiterJoin, ShapePath.BevelJoin, ShapePath.RoundJoin, ShapePath.WindingFill, ShapePath.DashLine, PathArc.Counterclockwise, Shape.CurveRenderer, Shape.Stretch, Shape.FillContains].join(" "))
		results = o
	} }
	Timer { interval: 300; running: true; onTriggered: r.grabToImage(g => results.push("saved " + g.saveToFile("out.png"))) }
}
