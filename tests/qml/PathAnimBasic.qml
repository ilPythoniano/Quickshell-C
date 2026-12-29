// run: 700
import QtQuick
Item {
	id: root
	width: 400; height: 300
	property var results: []
	function r(v) { return Math.round(v * 10) / 10 }
	function log(n, v) { results.push(n + " " + v) }
	function at(i) { return r(i.x) + "," + r(i.y) + " rot " + r(i.rotation) }
	Path {
		id: p; startX: 10; startY: 20
		PathCubic { x: 200; y: 100; control1X: 80; control1Y: -40; control2X: 120; control2Y: 160 }
		PathArc { x: 300; y: 200; radiusX: 100; radiusY: 100 }
		PathLine { x: 300; y: 280 }
	}
	PathInterpolator { id: ip; path: p }
	Rectangle { id: a; width: 20; height: 10 }
	Rectangle { id: b; width: 20; height: 10; rotation: 15 }
	Rectangle { id: c; width: 20; height: 10 }
	Rectangle { id: d; width: 20; height: 10; x: 50; y: 60 }
	Rectangle { id: e; width: 20; height: 10; rotation: 200 }
	PathAnimation { id: pa; target: a; path: p; duration: 100 }
	PathAnimation { id: pb; target: b; path: p; duration: 100; orientation: PathAnimation.RightFirst; anchorPoint: Qt.point(10, 5) }
	PathAnimation { id: pc; target: c; path: p; duration: 100; orientation: PathAnimation.TopFirst; orientationExitDuration: 50; endRotation: 33 }
	PathAnimation { id: pd; target: d; duration: 100; path: Path { PathLine { relativeX: 30; relativeY: 40 } } }
	PathAnimation { id: pe; target: e; path: p; duration: 400; orientation: PathAnimation.LeftFirst; orientationEntryDuration: 400 }
	Component.onCompleted: {
		log("defaults", [pa.orientation, pa.orientationEntryDuration, pa.orientationExitDuration, pa.endRotation, pa.anchorPoint.x, pa.duration, pa.running].join(" "))
		log("enums", [PathAnimation.Fixed, PathAnimation.RightFirst, PathAnimation.LeftFirst, PathAnimation.BottomFirst, PathAnimation.TopFirst].join(" "))
		for (var q of [0, 0.1, 0.25, 0.5, 0.66, 0.9, 1, 0.4, -1, 2]) { ip.progress = q; log("ip " + q, ip.progress + ": " + r(ip.x) + "," + r(ip.y) + " " + r(ip.angle)) }
		p.startX = 0
		ip.progress = 0.05
		log("edited", r(ip.x) + "," + r(ip.y))
		pa.start(); pb.start(); pc.start(); pd.start(); pe.start(); pe.pause()
		log("start", at(a) + " / " + at(b) + " / " + at(c) + " / " + at(d) + " / " + at(e))
	}
	Timer { interval: 400; running: true; onTriggered: {
		log("end", at(a) + " / " + at(b) + " / " + at(c) + " / " + at(d) + " / " + pa.running)
		pe.complete(); log("complete", at(e) + " " + pe.running)
	} }
}
