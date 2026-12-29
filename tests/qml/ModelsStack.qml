// run: 300
import QtQuick
import QtQuick.Layouts
Item {
	id: root
	property var results: []
	width: 200; height: 100
	component Kid: Rectangle { property string nm; property var log: []; property int at: StackLayout.index; property bool cur: StackLayout.isCurrentItem; property bool in_: StackLayout.layout === st; onCurChanged: root.log.push(nm + cur); onAtChanged: root.log.push(nm + at) }
	property var log: []
	StackLayout { id: st; anchors.fill: parent; currentIndex: 1
		Kid { id: a; nm: "a" }
		Kid { id: b; nm: "b" }
		Repeater { model: 1; Kid { nm: "r" } }
		Kid { id: c; nm: "c" }
	}
	Item { Kid { id: out; nm: "out" } }
	function all(n) { results.push(n + " " + [a, b, st.children[2], c, out].map(k => k.at + "" + k.cur + k.in_ + k.visible).join(" ")) }
	Timer { interval: 40; running: true; onTriggered: { root.log = []; root.all("start"); st.currentIndex = 3; next.start() } }
	Timer { id: next; interval: 40; onTriggered: { root.all("3"); root.results.push(root.log.join()); a.parent = root; last.start() } }
	Timer { id: last; interval: 40; onTriggered: { root.results.push([b.at, c.at, st.currentIndex, Layout.SizePolicyImplicit, Layout.SizePolicyExplicit].join()) } }
}
