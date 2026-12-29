import QtQuick
import QtQuick.Controls
Item {
	id: root
	property var results: []
	component L: QtObject { default property list<QtObject> given; property list<Item> more; property int n: given.length }
	component S: L { property string tag }
	L { id: x; QtObject { objectName: "a" } Timer { objectName: "b" } Item { objectName: "c" } }
	S { id: y; tag: "t"; QtObject { objectName: "d" } QtObject { objectName: "e" } more: [Item { objectName: "f" }, Item { objectName: "g" }] }
	component M: L { more: [Item { objectName: "m" }] QtObject { objectName: "n" } }
	M { id: mm; more: [Item { objectName: "o" }] QtObject { objectName: "p" } }
	L { id: z; QtObject { objectName: "h" } }
	L { id: w; more: Item { objectName: "i" } }
	SwipeView { id: sv; width: 100; height: 50
		Item { id: p0; property var i: SwipeView.index; property var c: SwipeView.isCurrentItem }
		Item { id: p1; property var i: SwipeView.index; property var c: SwipeView.isCurrentItem; property var v: SwipeView.view === sv }
	}
	TabBar { id: tb; TabButton { id: t0; property var i: TabBar.index } TabButton { id: t1; property var i: TabBar.index; property var b: TabBar.tabBar === tb } }
	Repeater { id: rep; model: 0; Item { property int k: index } }
	Instantiator { id: ins; model: 0; QtObject { property int k: index } }
	Component.onCompleted: {
		const names = l => { const r = []; for (let i = 0; i < l.length; i++) r.push(l[i].objectName); return r.join() }
		results.push(names(x.given), x.n, names(y.given), names(y.more), y.n, names(z.given), names(w.more), w.n, names(mm.more), names(mm.given), names(x.given))
		results.push([p0.i, p0.c, p1.i, p1.c, p1.v].join(), [t0.i, t1.i, t1.b].join())
		sv.currentIndex = 1
		results.push([p0.c, p1.c].join())
		const log = []
		rep.itemAdded.connect((i, it) => log.push("+" + i + it.k))
		rep.itemRemoved.connect((i, it) => log.push("-" + i))
		ins.objectAdded.connect((i, it) => log.push("o" + i + it.k))
		rep.model = 2; rep.model = 1; ins.model = 2
		results.push(log.join())
		x.given.push(p0); results.push(x.n)
		x.given = [p1]; results.push(names(x.given) + x.n)
	}
}
