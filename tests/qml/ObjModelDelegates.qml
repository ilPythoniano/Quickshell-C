// run: 300
import QtQuick
import QtQml.Models
Item {
	id: root
	width: 200; height: 200
	property var results: []
	property var log: []
	property var dead: []
	property bool begun: false
	property int first: 0
	function note(s) { results.push(s) }
	function spans(r, i) {
		let s = "" // adjacent spans are joined: how Qt splits them depends on earlier changes
		for (let k = 0, n = 0; k < r.length; k++) { n += r[k].count; if (k + 1 < r.length && r[k + 1].index === r[k].index) continue; s += "-" + r[k].index + "x" + n + (r[k].moveId >= 0 ? "m" : ""); n = 0 }
		for (let k = 0, n = 0; k < i.length; k++) { n += i[k].count; if (k + 1 < i.length && i[k + 1].index === i[k].index + i[k].count) continue; s += "+" + (i[k].index + i[k].count - n) + "x" + n + (i[k].moveId >= 0 ? "m" : ""); n = 0 }
		return s
	}
	ListModel { id: lm; ListElement { name: "a" } ListElement { name: "b" } ListElement { name: "c" } ListElement { name: "d" } }
	DelegateModel {
		id: dm
		model: lm
		delegate: Rectangle {
			id: d
			required property string name
			required property int index
			property int vis: DelegateModel.itemsIndex
			property bool sel: DelegateModel.inSelected
			property alias inner: kid.at
			width: 50; height: 10 + index
			Item { id: kid; property int at: DelegateModel.itemsIndex }
			Component.onDestruction: root.dead.push(name)
		}
		groups: DelegateModelGroup { id: selg; name: "selected"; onChanged: (r, i) => root.log.push("sel" + root.spans(r, i)) }
		items.onChanged: (r, i) => { if (!root.begun) root.first += i[0].count; else root.log.push("items" + root.spans(r, i)) }
	}
	Column { Repeater { id: rep; model: dm } }
	ListView { id: lv; x: 100; width: 50; height: 100; model: dm2 }
	DelegateModel { id: dm2; model: 3; delegate: Item { width: 50; height: 20; property int vis: DelegateModel.itemsIndex; property int idx: index; property var md: modelData } }
	function shown() { let r = []; for (let i = 0; i < rep.count; i++) { let k = rep.itemAt(i); r.push(k ? k.name + k.index + k.vis + (k.sel ? "s" : "") : "null") } return r.join(" ") }
	function names(g) { let r = []; for (let i = 0; i < g.count; i++) { let k = g.get(i); r.push(k.model.name + k.itemsIndex) } return r.join(" ") }
	function flush(s) { note(s + ": " + log.join(",")); log = [] }
	Timer { interval: 20; running: true; onTriggered: {
		note("start " + first + " " + rep.itemAt(1).inner); begun = true
		note("count " + dm.count + " " + dm.items.count + " " + dm.persistedItems.count + " " + selg.count)
		note("shown " + shown())
		dm.items.move(0, 2); note("moved " + shown() + " | " + names(dm.items)); flush("log")
		dm.items.move(2, 0, 2); note("moved2 " + shown()); flush("log")
		dm.items.addGroups(1, 2, "selected"); note("sel " + selg.count + " " + shown() + " " + dm.items.get(1).groups); flush("log")
		dm.items.get(0).inSelected = true; note("sel " + selg.count + " " + names(selg)); flush("log")
		lm.append({name: "e"}); lm.insert(0, {name: "f"}); note("grown " + shown()); flush("log")
		lm.setProperty(1, "name", "A"); note("set " + shown())
		lm.move(0, 3, 1); note("source moved " + shown() + " " + names(dm.items)); flush("log"); lm.move(3, 0, 1)
		lm.move(2, 0, 2); note("source moved2 " + shown()); log = []
		lm.remove(2); note("source removed " + shown()); flush("log")
		s2.start()
	} }
	Timer { id: s2; interval: 20; onTriggered: {
		flush("later")
		while (dm.items.count > 2) dm.items.remove(0)
		note("removed " + shown() + " n" + dm.count + " src " + lm.count); flush("log")
		selg.setGroups(0, selg.count, ["items", "selected"]); note("back " + shown())
		dm.filterOnGroup = "selected"; note("filter " + dm.count + " " + rep.count)
		let k = dm.items.create(0); note("create " + k.name + " " + dm.persistedItems.count)
		dm.items.insert(0, {name: "new"}); note("inserted " + dm.items.count + " " + dm.items.get(0).model.name + " " + dm.items.get(0).isUnresolved)
		note("list " + lv.count + " " + lv.contentHeight + " " + lv.currentItem.vis + lv.currentItem.idx + lv.currentItem.md)
		dm2.items.move(2, 0); dm2.items.remove(1)
		s3.start()
	} }
	Timer { id: s3; interval: 20; onTriggered: {
		note("dead " + dead.sort().join(" "))
		note("list2 " + lv.count + " " + lv.contentHeight + " " + lv.itemAtIndex(0).idx + lv.itemAtIndex(0).vis + " " + lv.itemAtIndex(1).idx + lv.itemAtIndex(1).vis)
		dm2.model = ["x", "y"]; dm.model = 0
		note("replaced " + dm.count + " " + rep.count + " " + selg.count)
		s4.start()
	} }
	Timer { id: s4; interval: 20; onTriggered: note("list3 " + lv.count + " " + lv.contentHeight + " " + lv.itemAtIndex(1).md) }
}
