// run: 900
import QtQuick
Item {
	id: root
	width: 400; height: 300
	property var results: []
	function log(n, v) { results.push(n + " " + v) }
	function r(v) { return Math.round(v * 10) / 10 }
	function kids(v) {
		var a = []
		for (var i = 0; i < v.children.length; i++) {
			var c = v.children[i]
			if (c.tag !== undefined) a.push(c.tag + "@" + r(c.x) + "," + r(c.y) + " z" + c.z + " s" + r(c.s) + " o" + r(c.o) + (c.on ? " on" : " off") + (c.cur ? " cur" : ""))
		}
		return a.sort().join(" | ")
	}
	function state(n, v) { log(n, "cur " + v.currentIndex + " off " + r(v.offset) + " n " + v.count + " item " + (v.currentItem ? v.currentItem.tag : "-") + " :: " + kids(v)) }
	ListModel { id: lm; Component.onCompleted: { for (var i = 0; i < 6; i++) append({name: "n" + i}) } }
	Component {
		id: del
		Rectangle {
			property string tag: typeof name === "undefined" ? "i" + index : name
			property real s: PathView.itemScale === undefined ? -1 : PathView.itemScale
			property real o: PathView.itemOp === undefined ? -1 : PathView.itemOp
			property bool on: PathView.onPath
			property bool cur: PathView.isCurrentItem
			width: 20; height: 10
		}
	}
	component Ring: Path {
		startX: 200; startY: 50
		PathAttribute { name: "itemScale"; value: 1 }
		PathAttribute { name: "itemOp"; value: 0.5 }
		PathQuad { x: 200; y: 250; controlX: 400; controlY: 150 }
		PathAttribute { name: "itemScale"; value: 0.32 }
		PathQuad { x: 200; y: 50; controlX: 0; controlY: 150 }
	}
	PathView { id: all; width: 400; height: 300; model: lm; delegate: del; path: Ring {} }
	PathView { id: some; width: 400; height: 300; model: 12; delegate: del; pathItemCount: 5; preferredHighlightBegin: 0.5; preferredHighlightEnd: 0.5; currentIndex: 3; highlightMoveDuration: 0; path: Ring {} }
	PathView { id: cached; width: 400; height: 300; model: 12; delegate: del; pathItemCount: 4; cacheItemCount: 2; highlightRangeMode: PathView.NoHighlightRange; path: Ring {} }
	PathView {
		id: line; width: 400; height: 300; model: ["a", "b", "c", "d"]; delegate: del
		path: Path { startX: 0; startY: 10; PathLine { x: 100; y: 10 } PathPercent { value: 0.75 } PathLine { x: 400; y: 10 } PathPercent { value: 1 } }
	}
	PathView {
		id: curvy; width: 400; height: 300; model: 5; delegate: del
		path: Path { startX: 20; startY: 20; PathCubic { x: 200; y: 100; control1X: 80; control1Y: -40; control2X: 120; control2Y: 160 } PathArc { x: 300; y: 200; radiusX: 100; radiusY: 100 } PathLine { relativeX: 50; relativeY: 20 } }
	}
	PathView { id: none; width: 100; height: 100; delegate: del; path: Ring {} }
	PathView { id: bare }
	Component.onCompleted: {
		log("defaults", [bare.pathItemCount, bare.offset, bare.currentIndex, bare.count, bare.currentItem, bare.preferredHighlightBegin, bare.preferredHighlightEnd, bare.highlightRangeMode, bare.highlightMoveDuration, bare.snapMode, bare.interactive, bare.moving, bare.flicking, bare.dragging, bare.dragMargin, bare.flickDeceleration, bare.maximumFlickVelocity, bare.cacheItemCount].join(" "))
		log("enums", [PathView.NoHighlightRange, PathView.ApplyRange, PathView.StrictlyEnforceRange, PathView.NoSnap, PathView.SnapToItem, PathView.SnapOneItem, PathView.Beginning, PathView.Center, PathView.End, PathView.Contain, PathView.SnapPosition].join(" "))
	}
	property var steps: [
		function() { log("view", all.currentItem.PathView.view === all); state("all", all); state("some", some); state("cached", cached); state("line", line); state("curvy", curvy); state("none", none) },
		function() { line.currentItem.width = 60; log("resized", kids(line)) },
		function() { log("resized later", kids(line)); all.offset = 1.25; state("offset", all); some.offset = -2.5; state("some offset", some); cached.offset = 3.5; state("cached offset", cached) },
		function() { some.currentIndex = 10; log("jump now", some.currentIndex + " " + r(some.offset)); cached.currentIndex = 7; cached.currentIndex = 20 },
		function() { state("jump", some); state("cached index", cached); log("at", some.indexAt(200, 250) + " " + some.indexAt(200, 50) + " " + some.indexAt(5, 5) + " " + (some.itemAt(200, 250) || {tag: "null"}).tag) },
		function() { for (var m of [0, 1, 2, 4, 5]) { some.positionViewAtIndex(2, m); log("position " + m, r(some.offset) + " " + some.currentIndex); cached.positionViewAtIndex(5, m); log("cached position " + m, r(cached.offset) + " " + cached.currentIndex) } },
		function() { all.offset = 0; lm.insert(0, {name: "x"}); log("insert now", all.currentIndex + " " + all.offset + " " + all.count) },
		function() { state("inserted", all); lm.remove(1) },
		function() { state("removed current", all); lm.move(0, 3, 1) },
		function() { state("moved", all); lm.append({name: "y"}); lm.setProperty(2, "name", "z") },
		function() { state("appended", all); all.pathItemCount = 3; log("fewer", all.pathItemCount + " " + kids(all)); all.pathItemCount = undefined; log("reset", all.pathItemCount) },
		function() { some.incrementCurrentIndex(); some.incrementCurrentIndex(); line.decrementCurrentIndex(); line.highlightMoveDuration = 0; line.model = 2; state("model", line) },
		function() { state("steps", some); lm.clear() },
		function() { state("cleared", all) }
	]
	property int at: 0
	Timer { interval: 40; running: true; repeat: true; onTriggered: { if (root.at < root.steps.length) root.steps[root.at++]() } }
}
