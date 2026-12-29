// run: 400
import QtQuick

// Image: size rules for every fill mode, sourceSize, SVG, errors, asynchronous loading.
Item {
	id: root
	width: 400; height: 400
	property var results: []
	property var log: []
	function r(n, i) { results.push([n + ":", i.status, i.progress, i.width, i.height, i.implicitWidth, i.implicitHeight, i.paintedWidth, i.paintedHeight, i.sourceSize.width, i.sourceSize.height].map(x => typeof x === "number" ? +x.toFixed(2) : x).join(" ")) }
	component P: Image { source: "img/a.png" }
	component V: Image { source: "img/v.svg" }
	P { id: a0 }
	P { id: a1; width: 100 }
	P { id: a2; width: 100; height: 30 }
	P { id: f0; fillMode: Image.PreserveAspectFit }
	P { id: f1; fillMode: Image.PreserveAspectFit; width: 100 }
	P { id: f2; fillMode: Image.PreserveAspectFit; height: 5 }
	P { id: f3; fillMode: Image.PreserveAspectFit; width: 100; height: 10 }
	P { id: c0; fillMode: Image.PreserveAspectCrop }
	P { id: c1; fillMode: Image.PreserveAspectCrop; width: 100; height: 100 }
	P { id: t0; fillMode: Image.Tile; width: 100; height: 90 }
	P { id: p0; fillMode: Image.Pad; width: 100; height: 90 }
	P { id: s0; sourceSize.width: 20 }
	P { id: s1; sourceSize.width: 80 }
	P { id: s2; sourceSize: Qt.size(10, 10) }
	P { id: s3; sourceSize: Qt.size(80, 80); fillMode: Image.PreserveAspectFit }
	P { id: s4; sourceSize: Qt.size(10, 10); fillMode: Image.PreserveAspectCrop }
	V { id: v0 }
	V { id: v1; sourceSize.width: 60 }
	V { id: v2; sourceSize: Qt.size(50, 50) }
	V { id: v3; sourceSize: Qt.size(50, 50); fillMode: Image.PreserveAspectFit }
	V { id: v4; sourceSize: Qt.size(50, 50); fillMode: Image.PreserveAspectCrop }
	Image { id: n0 }
	Image { id: e0; source: "img/missing.png" }
	Image { id: d0; source: "img/a.png"; onStatusChanged: root.log.push("s" + status); onImplicitWidthChanged: root.log.push("w" + implicitWidth); onProgressChanged: root.log.push("p" + progress) }
	Image { id: y0; asynchronous: true; source: "img/a.png"; onStatusChanged: root.log.push("y" + status) }
	BorderImage { id: b0; source: "img/a.png"; border { left: 3; right: 3 } }
	AnimatedImage { id: g0; source: "img/a.png" }

	Timer { interval: 100; running: true; onTriggered: root.go() }
	function go() {
		for (const [n, i] of Object.entries({ a0, a1, a2, f0, f1, f2, f3, c0, c1, t0, p0, s0, s1, s2, s3, s4, v0, v1, v2, v3, v4, n0, e0, y0, g0 })) r(n, i);
		results.push("b0: " + [b0.status, b0.width, b0.height, b0.sourceSize.width].join(" "));
		results.push("log: " + log.join(" ")); log = [];
		d0.source = ""; r("cleared", d0); d0.source = "img/v.svg"; r("again", d0); d0.source = "img/nope.png"; r("bad", d0);
		results.push("log: " + log.join(" ")); log = [];
		f3.height = 100; r("f3-resized", f3); a0.fillMode = Image.PreserveAspectFit; a0.width = 10; r("a0-fit", a0);
		y0.source = "img/v.svg"; r("y0-loading", y0);
	}
	Timer { interval: 220; running: true; onTriggered: root.r("y0-loaded", y0) }
}
