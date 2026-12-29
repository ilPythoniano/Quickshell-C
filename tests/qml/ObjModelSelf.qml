// run: 300
import QtQuick
import QtQml.Models
Item { // delegates that remove themselves, models replaced while handlers run, removal while iterating
	id: root
	width: 200; height: 200
	property var results: []
	property var log: []
	function note(s) { results.push(s) }
	ListModel { id: lm; Component.onCompleted: { for (let i = 0; i < 6; i++) append({v: i}) } }
	DelegateModel {
		id: dm; model: lm
		delegate: Item {
			width: 10; height: 10
			property int val: v
			function selfDestroy() { try { destroy(); return "no error" } catch (e) { return "error" } }
			function leaveItems() { DelegateModel.inItems = false; return val }
			function leaveSource() { lm.remove(index); return true }
		}
	}
	DelegateModel { id: other; model: 2; delegate: Item { height: 5; property int val: 100 + index; function destroySelf() { try { destroy() } catch (e) { } } } }
	DelegateModel { // sorts new rows from inside changed()
		id: sorted
		model: ListModel { ListElement { n: 3 } ListElement { n: 1 } ListElement { n: 2 } }
		delegate: Item { height: 7; property int val: n }
		items.includeByDefault: false
		groups: DelegateModelGroup {
			id: fresh; name: "fresh"; includeByDefault: true
			onChanged: {
				while (fresh.count > 0) {
					let e = fresh.get(0), i = 0
					while (i < sorted.items.count && sorted.items.get(i).model.n < e.model.n) i++
					e.groups = "items"
					sorted.items.move(e.itemsIndex, i)
				}
			}
		}
	}
	Column { Repeater { id: rep; model: dm; onItemRemoved: (i, it) => { root.log.push("-" + i); if (root.swap) { root.swap = false; Qt.callLater(() => rep.model = other) } } } }
	property bool swap: false
	ListView { id: lv; x: 50; width: 50; height: 100; model: sorted }
	function vals(view) { let r = []; for (let i = 0; i < view.count; i++) { let k = view === rep ? rep.itemAt(i) : view.itemAtIndex(i); r.push(k ? k.val : "null") } return r.join(" ") }
	Timer { interval: 20; running: true; onTriggered: {
		note("start " + vals(rep) + " sorted " + vals(lv))
		note("leave " + rep.itemAt(1).leaveItems() + " " + vals(rep) + " " + dm.items.count)
		rep.itemAt(1).leaveSource(); note("source " + vals(rep) + " " + lm.count)
		for (let i = dm.items.count - 1; i >= 0; i--) if (dm.items.get(i).model.v % 2) dm.items.remove(i)
		note("iterated " + vals(rep) + " " + dm.items.count + " " + log.join(","))
		sorted.model.append({n: 0})
		swap = true; dm.items.remove(0)
		s2.start()
	} }
	Timer { id: s2; interval: 30; onTriggered: {
		note("swapped " + vals(rep) + " sorted " + vals(lv) + " " + fresh.count)
		rep.model = undefined; note("none " + rep.count)
		rep.model = dm; note("again " + vals(rep))
		dm.model = null; note("null " + rep.count + " " + dm.count)
		dm.model = lm; lv.model = dm; lv.forceLayout(); note("both " + rep.count + " " + dm.count)
		rep.model = other
		rep.itemAt(0).destroySelf(); lv.itemAtIndex(1).selfDestroy() // refused by Qt, which owns them
		s3.start()
	} }
	Timer { id: s3; interval: 30; onTriggered: {
		note("destroyed " + rep.count + " " + lv.count + " " + dm.items.count)
		lm.remove(0); lm.append({v: 9}); other.items.remove(0); lv.forceLayout()
		note("after " + rep.count + " " + lv.count + " " + rep.itemAt(0).val)
		dm.delegate = null; lv.model = sorted; sorted.items.remove(0, sorted.items.count); s4.start()
	} }
	Timer { id: s4; interval: 30; onTriggered: {
		note("end " + lv.count + " " + sorted.count)
	} }
}
