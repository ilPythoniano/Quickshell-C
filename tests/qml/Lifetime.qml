// run: 500
import QtQuick
Item {
	id: root
	property var results: []
	component Thing: QtObject { property string name: "thing" }
	property Thing sel
	property var any
	property Item it
	property string label: sel ? sel.name : "none"
	property bool have: sel !== null
	property string vlabel: any ? "any" : "none"
	property int changes: 0
	property var log: []
	onSelChanged: { changes++; log.push("sel " + (sel === null)) }
	Component { id: c; Thing {} }
	Component { id: ci; Item { width: 5; property int k: root.width } }
	Item { id: fixed }
	Repeater { id: rep; model: 1; Item { property int z1: 3 } }
	Component.onCompleted: {
		const t = (...v) => results.push(v.map(String).join())
		t(label, have, vlabel, changes)
		sel = c.createObject(root, { name: "one" }); any = sel
		t(label, have, vlabel, changes)
		sel.destroy()
		t(label, have)
		for (const o of [fixed, rep.itemAt(0)]) try { o.destroy(); t("destroyed") } catch (e) { t(e.message) }
		it = ci.createObject(root); it.destroy(150)
		step.start()
	}
	property real w: it ? it.width : -1
	Timer { id: step; interval: 50; property int n: 0; onTriggered: {
		const t = (...v) => root.results.push(v.map(String).join())
		if (n++ === 0) { t(root.label, root.have, root.vlabel, root.changes, root.log); t(root.w); interval = 250; start() }
		else t(root.w, root.it)
	} }
}
