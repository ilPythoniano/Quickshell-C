// run: 3000
import QtQuick
Item {
	id: root
	property var results: []
	width: 300; height: 300
	component F: Flickable {
		width: 300; height: 300; contentWidth: 300; contentHeight: 1000
		property real least: 0
		property real most: 0
		property real over: 0
		property var log: []
		onContentYChanged: { least = Math.min(least, contentY); most = Math.max(most, contentY) }
		onVerticalOvershootChanged: if (Math.abs(verticalOvershoot) > Math.abs(over)) over = verticalOvershoot
		onFlickStarted: log.push("fs"); onFlickEnded: log.push("fe " + Math.round(contentY)); onMovementStarted: log.push("ms"); onMovementEnded: log.push("me " + Math.round(contentY))
		Rectangle { width: 300; height: 1000 }
	}
	F { id: a }
	F { id: b; boundsBehavior: Flickable.StopAtBounds }
	F { id: c; boundsMovement: Flickable.StopAtBounds }
	F { id: d; height: 60 }
	F { id: e; boundsBehavior: Flickable.DragOverBounds }
	F { id: f; rebound: Transition { NumberAnimation { properties: "x,y"; duration: 100; easing.type: Easing.OutQuad } } }
	F { id: g; contentWidth: 900; Item { id: kid; x: 500; y: 600; width: 40; height: 50 } }
	ListView { id: lv; width: 100; height: 300; model: 30; delegate: Item { width: 100; height: 40; } property real over: 0; onVerticalOvershootChanged: over = Math.min(over, verticalOvershoot) }
	function r(x) { return Math.round(x / 10) * 10 }
	Component.onCompleted: {
		for (const x of [a, b, c, d, e, f]) { x.contentY = 100; x.flick(0, 2400) }
		lv.contentY = 40; lv.flick(0, 2400)
		results.push([a.verticalOvershoot, a.horizontalOvershoot, a.rebound].join())
		const p = (n) => results.push(n + " " + Math.round(g.contentX) + "," + Math.round(g.contentY))
		g.positionViewAtChild(kid, Flickable.AlignTop | Flickable.AlignLeft); p("tl")
		g.positionViewAtChild(kid, Flickable.AlignCenter); p("c")
		g.contentX = 0; g.contentY = 0; g.positionViewAtChild(kid, Flickable.Contain); p("contain")
		g.contentX = 0; g.contentY = 0; g.positionViewAtChild(kid, Flickable.Visible); p("visible")
		g.contentX = 0; g.contentY = 320; g.positionViewAtChild(kid, Flickable.Visible); p("visible part")
		g.positionViewAtChild(kid, Flickable.AlignBottom, Qt.point(0, 7)); p("bottom")
		g.contentX = 0; g.contentY = 0; g.flickTo(Qt.point(200, 300))
	}
	Timer { interval: 2700; running: true; onTriggered: {
		for (const x of [a, b, c, d, e, f]) root.results.push([root.r(x.least), root.r(x.over), x.contentY, x.log.join(" ")].join())
		root.results.push([root.r(lv.over), lv.contentY].join(), [g.contentX, g.contentY].join())
	} }
}
