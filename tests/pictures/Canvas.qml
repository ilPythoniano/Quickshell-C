// up to: .3%, Qt draws the Shapes without antialiasing on this software renderer, ours are smooth
import QtQuick
import QtQuick.Shapes
Rectangle {
	id: r
	width: 420; height: 300; color: "#ffffff"
	property var results: []
	property string who: ""
	Canvas {
		id: c; width: 420; height: 180
		onPaint: {
			let x = getContext("2d")
			x.reset()
			x.fillStyle = "steelblue"; x.fillRect(10, 10, 50, 30)
			x.strokeStyle = "#c0392b"; x.lineWidth = 4; x.strokeRect(70, 10, 50, 30)
			x.clearRect(20, 20, 20, 10)
			x.beginPath(); x.moveTo(140, 40); x.lineTo(160, 10); x.lineTo(180, 40); x.closePath(); x.fillStyle = "rgba(0,128,0,0.5)"; x.fill(); x.stroke()
			x.beginPath(); x.arc(220, 25, 18, 0, Math.PI * 1.5, false); x.lineWidth = 6; x.lineCap = "round"; x.stroke()
			x.beginPath(); x.arc(270, 25, 18, 0, Math.PI * 0.5, true); x.stroke()
			let g = x.createLinearGradient(300, 0, 400, 0); g.addColorStop(0, "red"); g.addColorStop(1, "blue")
			x.fillStyle = g; x.fillRect(300, 10, 100, 30)
			let q = x.createRadialGradient(40, 90, 5, 40, 90, 30); q.addColorStop(0, "yellow"); q.addColorStop(1, "purple")
			x.fillStyle = q; x.fillRect(10, 60, 60, 60)
			x.save(); x.translate(110, 90); x.rotate(0.5); x.scale(1.5, 1); x.fillStyle = "orange"; x.fillRect(-15, -15, 30, 30); x.restore()
			x.save(); x.beginPath(); x.arc(180, 90, 25, 0, 7, false); x.clip(); x.fillStyle = "teal"; x.fillRect(150, 60, 40, 60); x.restore()
			x.fillStyle = "black"; x.font = "bold 16px sans-serif"; x.fillText("Ciao", 220, 90); x.textAlign = "center"; x.fillText("mid", 300, 90)
			x.beginPath(); x.moveTo(340, 70); x.quadraticCurveTo(360, 120, 380, 70); x.bezierCurveTo(390, 40, 400, 120, 410, 80); x.lineWidth = 2; x.stroke()
			x.globalCompositeOperation = "destination-out"; x.beginPath(); x.arc(60, 25, 12, 0, 7, false); x.fill()
			x.globalCompositeOperation = "destination-over"; x.fillStyle = "#ffeeaa"; x.fillRect(0, 0, 90, 50); x.globalCompositeOperation = "source-over"
			x.beginPath(); x.moveTo(10, 140); x.arcTo(60, 140, 60, 170, 15); x.lineTo(60, 175); x.stroke()
			x.beginPath(); x.ellipse(80, 135, 60, 30); x.fillStyle = "pink"; x.fill(); x.stroke()
			x.beginPath(); x.roundedRect(160, 135, 60, 30, 8, 8); x.stroke()
			x.globalAlpha = 0.4; x.fillStyle = "navy"; x.fillRect(240, 130, 40, 40); x.globalAlpha = 1
			let d = x.getImageData(15, 45, 1, 1).data
			results.push("px " + [d[0], d[1], d[2], d[3]].join(" ") + " w " + (x.measureText("Ciao").width > 20) + " " + c.available + " " + d.length)
		}
		onPainted: results.push("painted")
	}
	Shape {
		y: 180; width: 420; height: 120
		ShapePath { strokeColor: "darkgreen"; strokeWidth: 3; fillColor: "#80ffcc00"; startX: 10; startY: 10; PathLine { x: 60; y: 10 } PathArc { x: 60; y: 60; radiusX: 25; radiusY: 25 } PathLine { x: 10; y: 60 } PathLine { x: 10; y: 10 } }
		ShapePath { strokeColor: "crimson"; strokeWidth: 4; fillColor: "transparent"; capStyle: ShapePath.RoundCap; strokeStyle: ShapePath.DashLine; dashPattern: [2, 3]; PathAngleArc { centerX: 150; centerY: 40; radiusX: 30; radiusY: 30; startAngle: -90; sweepAngle: 250 } }
		ShapePath { strokeWidth: 0; strokeColor: "transparent"; fillGradient: LinearGradient { x1: 200; y1: 0; x2: 280; y2: 0; GradientStop { position: 0; color: "red" } GradientStop { position: 1; color: "lime" } } PathSvg { path: "M200 10 h80 v50 q-40 30 -80 0 z" } }
		ShapePath { strokeColor: "black"; fillColor: "transparent"; strokeWidth: 2; startX: 300; startY: 60; PathCurve { x: 320; y: 20 } PathCurve { x: 350; y: 60 } PathCurve { x: 380; y: 10 } }
		ShapePath { strokeColor: "black"; strokeWidth: 6; joinStyle: ShapePath.MiterJoin; fillColor: "cyan"; PathPolyline { path: [Qt.point(300, 80), Qt.point(340, 110), Qt.point(380, 80)] } }
	}
	Timer { interval: 250; running: true; onTriggered: r.grabToImage(g => results.push("saved " + g.saveToFile("out.png"))) }
}
