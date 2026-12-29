// run: 400
// The model loses rows while the table is asking for sizes or creating cells.
import QtQuick
import Qt.labs.qmlmodels
Item {
	id: root
	width: 400; height: 400
	property var results: []
	property bool armed: false
	component Tm: TableModel { TableModelColumn { display: "a" } TableModelColumn { display: "b" } rows: [{ a: 1, b: 2 }, { a: 3, b: 4 }, { a: 5, b: 6 }, { a: 7, b: 8 }] }
	Tm { id: m1 }
	Tm { id: m2 }
	Tm { id: m3 }
	TableView { width: 200; height: 200; model: m1; delegate: Item { required property int column; implicitWidth: 20; implicitHeight: 20; Component.onCompleted: if (column == 1) m1.clear() } }
	TableView { id: t2; width: 200; height: 200; model: m2; delegate: Item { required property int row; implicitWidth: 20; implicitHeight: 20; Component.onCompleted: if (row == 2 && m2.rowCount > 2) m2.removeRow(2, m2.rowCount - 2) } }
	TableView { id: t3; width: 200; height: 200; model: m3; rowHeightProvider: r => { if (r == 1 && m3.rowCount > 1) m3.removeRow(0, m3.rowCount); return 20 } delegate: Item { implicitWidth: 20; implicitHeight: 20 } }
	Timer { interval: 200; running: true; onTriggered: root.results.push("rows " + m1.rowCount + " " + m2.rowCount + " " + m3.rowCount + " t2 " + t2.rows + " t3 " + t3.rows) }
}
