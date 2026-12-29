import QtQuick
import Quickshell.Widgets

// run: 1500
// Pixels of ClippingRectangle, read back through a Canvas. Expected values follow from upstream's cliprect.frag.
Item {
	id: top
	width: 200; height: 160
	property var results: []

	Rectangle {
		id: scene
		width: 200; height: 160; color: "blue"
		ClippingRectangle { width: 40; height: 40; radius: 12; color: "red"; Rectangle { anchors.fill: parent; color: "lime" } }
		ClippingRectangle { x: 50; width: 40; height: 40; topLeftRadius: 20; Rectangle { width: 300; height: 300; color: "lime" } }
		ClippingRectangle { x: 100; width: 40; height: 40; Rectangle { x: -20; y: -20; width: 100; height: 100; color: "lime" } }
		ClippingRectangle { y: 50; width: 40; height: 40; radius: 10; border.width: 8; border.color: "#80000000"; Rectangle { x: -20; y: -20; width: 100; height: 100; color: "lime" } }
		ClippingRectangle { x: 50; y: 50; width: 40; height: 40; radius: 10; contentUnderBorder: true; border.width: 8; border.color: "#80000000"; Rectangle { width: 100; height: 100; color: "lime" } }
		ClippingRectangle { x: 100; y: 50; width: 40; height: 40; radius: 10; opacity: .5; color: "red"; Rectangle { anchors.fill: parent; color: "lime" } }
		Item {
			y: 100; width: 40; height: 40; clip: true
			ClippingRectangle { x: -100; width: 40; height: 40; radius: 10; Rectangle { width: 300; height: 300; color: "lime" } }
		}
		Rectangle { x: 50; y: 100; width: 40; height: 40; color: "white" }
	}
	Canvas {
		id: cv
		width: 200; height: 160
		function read(shot) { // no window here, so no paint signal: draw directly
			let c = getContext("2d")
			c.drawImage(shot, 0, 0)
			let d = c.getImageData(0, 0, 200, 160).data
			let at = (x, y) => { let i = (y * 200 + x) * 4; return d[i] + "," + d[i + 1] + "," + d[i + 2] }
			let maxRed = 0
			for (let y = 0; y < 12; y++) for (let x = 0; x < 12; x++) maxRed = Math.max(maxRed, d[(y * 200 + x) * 4])
			top.results = [
				"corners " + [at(0, 0), at(39, 0), at(39, 39), at(0, 39)].join(" "), // outside the radius: the scene's blue
				"inside " + at(20, 20) + " " + at(20, 0), // the content covers the background
				"bleed " + (maxRed < 8), // content over background is cut once: no red along the arc
				"own corner " + at(51, 1) + " " + at(89, 0) + " " + at(89, 39) + " " + at(92, 20), // only the top left is round; nothing outside
				"square " + at(100, 0) + " " + at(139, 39) + " " + at(142, 20) + " " + at(98, 20), // radius 0 still clips
				"border over " + at(4, 70) + " " + at(20, 70), // half black over the scene, not over the content
				"border under " + at(54, 70) + " " + at(70, 70), // half black over the content
				"opacity " + at(120, 70) + " " + at(100, 50), // content alone at half opacity, no red through it
				"culled " + at(10, 110) + " " + at(60, 110) // off screen: nothing drawn, later siblings intact
			]
		}
	}
	Timer { interval: 50; running: true; onTriggered: scene.grabToImage(g => { cv.loadImage(g.url); cv.read(g.url) }) }
}
