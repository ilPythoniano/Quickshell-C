import QtQuick
import QtQml
import QtQml.XmlListModel
import Qt.labs.qmlmodels
// run: 700
// counts while a model changes under the delegates it is creating or dropping
Item {
	id: root
	property var results: []
	function log(s) { results.push(String(s)) }
	property int n: 1
	Item { id: ints; Repeater { id: r; model: root.n; delegate: Item { Component.onCompleted: root.n = 4 } } }
	ListModel { id: m; onCountChanged: root.log("m " + count + " " + m.count) }
	Item { Repeater { model: m; delegate: Item { required property int index; Component.onCompleted: root.log("m made " + index + " " + m.count) } onItemRemoved: root.log("m removed " + m.count) } }
	ListModel { id: k; onCountChanged: root.log("k " + count) }
	Item {
		id: ks
		Repeater {
			model: k
			delegate: Item {
				Component.onCompleted: {
					root.log("k made " + k.count)
					if (k.count < 3) k.append({v: 2})
					root.log("k after " + k.count)
				}
			}
		}
	}
	ListModel { id: e; onCountChanged: root.log("e " + count) }
	Instantiator { model: e; delegate: QtObject { Component.onCompleted: root.log("e made " + e.count) } onObjectRemoved: root.log("e removed " + e.count) }
	TableModel { id: t; TableModelColumn { display: "v" } onRowCountChanged: root.log("t " + rowCount) }
	Item { Repeater { model: t; delegate: Item { Component.onCompleted: root.log("t made " + t.rowCount) } onItemRemoved: root.log("t removed " + t.rowCount) } }
	XmlListModel { id: feed; query: "/l/i"; XmlListModelRole { name: "v"; elementName: "v" } onCountChanged: root.log("x " + count) }
	Item { Repeater { model: feed; delegate: Item { Component.onCompleted: root.log("x made " + feed.count) } onItemRemoved: root.log("x removed " + feed.count) } }
	Timer { interval: 200; running: true; onTriggered: feed.source = "NestedCount2.xml" }
	Component.onCompleted: {
		m.append({v: 1})
		m.insert(0, {v: 0})
		m.append({v: 2})
		m.remove(1, 2)
		m.move(0, 0, 1)
		m.clear()
		m.clear()
		k.append({v: 1})
		log("k rows " + k.count + " children " + (ks.children.length - 1))
		e.append({v: 1})
		e.append({v: 2})
		e.remove(0)
		t.appendRow({v: 1})
		t.appendRow({v: 2})
		t.moveRow(0, 1)
		t.setRow(0, {v: 5})
		t.removeRow(0)
		t.clear()
		feed.source = "NestedCount1.xml"
		log("n " + n + " count " + r.count + " children " + (ints.children.length - 1) + " last " + (r.itemAt(3) !== null))
	}
}
