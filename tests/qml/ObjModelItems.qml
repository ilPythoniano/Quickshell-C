// run: 300
import QtQuick
import QtQml.Models
Item {
	id: root
	width: 200; height: 200
	property var results: []
	property var log: []
	function note(s) { results.push(s) }
	component Box: Rectangle { property string tag; width: 40; height: 20; onParentChanged: {} }
	ObjectModel {
		id: om
		Box { id: a; tag: "a" }
		Box { id: b; tag: "b"; height: 30 }
		Box { id: c; tag: "c"; property int at: ObjectModel.index }
		onCountChanged: root.log.push("count" + count)
	}
	ObjectModel { id: om2; Box { tag: "z" } Box { tag: "y" } }
	Component { id: extra; Box { } }
	Column { id: col; Repeater { id: rep; model: om; onItemAdded: (i, it) => root.log.push("+" + i + it.tag); onItemRemoved: (i, it) => root.log.push("-" + i + it.tag) } }
	ListView { id: lv; width: 100; height: 200; model: om2 }
	GridView { id: gv; y: 100; width: 100; height: 100; cellWidth: 50; cellHeight: 50 }
	function tags(m) { let r = []; for (let i = 0; i < m.count; i++) r.push(m.get(i).tag + m.get(i).ObjectModel.index); return r.join(" ") }
	function shown() { let r = []; for (let i = 0; i < rep.count; i++) { let k = rep.itemAt(i); r.push(k ? k.tag + "@" + k.y : "null") } return r.join(" ") }
	function flush(s) { note(s + ": " + log.join(",")); log = [] }
	Timer { interval: 20; running: true; onTriggered: {
		note("start " + tags(om) + " | " + shown() + " n" + rep.count + " h" + col.height)
		note("index " + c.at + " parent " + (a.parent === col) + " children " + om.children.length)
		log = []
		let e = extra.createObject(root, {tag: "e"})
		om.append(e); note("append " + tags(om) + " | " + rep.count)
		om.insert(1, extra.createObject(root, {tag: "f"})); note("insert " + tags(om)); flush("log")
		om.move(0, 2); note("move " + tags(om) + " c" + c.at)
		om.move(3, 0, 2); note("move2 " + tags(om) + " c" + c.at); flush("log")
		om.remove(1); note("remove " + tags(om) + " alive " + (e !== null && e.tag) + " idx " + e.ObjectModel.index); flush("log")
		note("outside " + om.get(99))
		step2.start()
	} }
	Timer { id: step2; interval: 20; onTriggered: {
		note("placed " + shown())
		note("list " + lv.count + " " + lv.currentItem.tag + " " + lv.contentHeight + " " + lv.itemAtIndex(1).tag + lv.itemAtIndex(1).y)
		rep.model = om2
		note("swapped " + rep.count + " old alive " + a.tag + (a.parent === null) + " " + om.count)
		lv.model = om; gv.model = om2
		step3.start()
	} }
	Timer { id: step3; interval: 30; onTriggered: {
		note("list2 " + lv.count + " " + lv.currentItem.tag + " " + lv.contentHeight)
		om.remove(0, 2); om2.clear()
		step4.start()
	} }
	Timer { id: step4; interval: 20; onTriggered: {
		note("list3 " + lv.count + " " + lv.currentItem.tag + " " + lv.contentHeight + " " + tags(om))
		note("cleared " + rep.count + " " + gv.count + " " + om2.count + " " + a.tag); flush("log")
	} }
}
