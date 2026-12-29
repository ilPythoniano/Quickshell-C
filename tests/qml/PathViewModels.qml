// run: 700
import QtQuick
import QtQml.Models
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
			if (c.tag !== undefined) a.push(c.tag + "@" + r(c.x) + "," + r(c.y) + (c.on ? " on" : " off") + (c.cur ? " cur" : ""))
		}
		return v.currentIndex + " " + r(v.offset) + " " + v.count + " :: " + a.sort().join(" | ")
	}
	component Box: Rectangle {
		property string tag: "?"
		property bool on: PathView.onPath
		property bool cur: PathView.isCurrentItem
		width: 20; height: 10
	}
	ListModel { id: lm; ListElement { name: "a" } ListElement { name: "b" } ListElement { name: "c" } }
	Path { id: flat; startX: 0; startY: 0; PathLine { x: 300; y: 0 } }
	Path { id: tall; startX: 0; startY: 0; PathLine { x: 0; y: 300 } }
	PathView { id: objs; path: flat; model: ObjectModel { Box { tag: "p" } Box { tag: "q" } Box { tag: "r" } } }
	PathView { id: dels; path: flat; model: DelegateModel { model: lm; delegate: Box { tag: name } } }
	PathView { id: arr; path: flat; model: [5, 6, 7]; delegate: Box { tag: modelData } }
	Component { id: other; Box { tag: "o" + index } }
	Component { id: maker; PathView { path: flat; model: 3; delegate: other } }
	property var made: null
	property string changes: ""
	Connections { target: arr; function onOffsetChanged() { root.changes += "o" } function onCurrentIndexChanged() { root.changes += "i" } function onCurrentItemChanged() { root.changes += "c" } function onCountChanged() { root.changes += "n" } }
	property var steps: [
		function() { log("objs", kids(objs)); log("dels", kids(dels)); log("arr", kids(arr)); root.changes = "" },
		function() { arr.highlightMoveDuration = 0; arr.currentIndex = 1; log("changes", root.changes); objs.offset = 1; dels.offset = 2 },
		function() { log("objs", kids(objs)); log("dels", kids(dels)); log("arr", kids(arr)); lm.remove(0); arr.path = tall; root.made = maker.createObject(root) },
		function() { log("dels", kids(dels)); log("arr", kids(arr)); log("made", kids(root.made)); root.made.destroy(); arr.delegate = other; tall.startX = 90 },
		function() { log("arr", kids(arr)); arr.model = [1, 2]; objs.pathItemCount = 2; arr.path = null },
		function() { log("objs", kids(objs)); log("gone", arr.count + " " + arr.currentIndex) },
		function() { arr.path = flat; arr.currentIndex = -1; log("negative", arr.currentIndex); arr.currentIndex = 5; log("large", arr.currentIndex) }
	]
	property int at: 0
	Timer { interval: 50; running: true; repeat: true; onTriggered: { if (root.at < root.steps.length) root.steps[root.at++]() } }
}
