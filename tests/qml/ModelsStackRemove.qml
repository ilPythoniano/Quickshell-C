// run: 300
import QtQuick
import QtQuick.Layouts
Item {
	id: root
	property var results: []
	property var log: []
	component Four: StackLayout { id: st; property string nm; onCurrentIndexChanged: root.log.push(nm + currentIndex)
		Item { } Item { } Item { } Item { } }
	Four { id: a; nm: "a"; currentIndex: 2 }
	Four { id: b; nm: "b"; currentIndex: 2 }
	Four { id: c; nm: "c"; currentIndex: 2 }
	Four { id: d; nm: "d"; currentIndex: 0 }
	Four { id: e; nm: "e"; currentIndex: 3 }
	Four { id: f; nm: "f"; currentIndex: 2 }
	Item { id: more }
	StackLayout { id: g; currentIndex: 2; onCurrentIndexChanged: root.log.push("g" + currentIndex); Repeater { id: rep; model: 4; Item { } } }
	Timer { interval: 40; running: true; onTriggered: {
		root.log = []
		a.children[0].parent = root; b.children[2].parent = root; c.children[3].parent = root; d.children[0].parent = root; e.children[3].parent = root
		for (let i = 0; i < 4; i++) f.children[0].parent = root
		root.results.push(root.log.join() + " now " + [a, b, c, d, e, f].map(s => s.currentIndex + "/" + s.count).join(" ")); later.start()
	} }
	Timer { id: later; interval: 40; onTriggered: { root.results.push(root.log.join() + " now " + [a, b, c, d, e, f].map(s => s.currentIndex + "/" + s.count).join(" ")); root.log = []; more.parent = a; root.results.push(a.currentIndex + "/" + a.count); rep.model = 5; root.results.push(root.log.join() + " " + g.currentIndex + "/" + g.count); rep.model = 1; root.results.push(root.log.join() + " " + g.currentIndex + "/" + g.count); last.start() } }
	Timer { id: last; interval: 40; onTriggered: root.results.push(root.log.join() + " " + g.currentIndex + "/" + g.count) }
}
