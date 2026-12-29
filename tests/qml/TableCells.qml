// run: 300
import QtQuick
import QtQuick.Controls
import Qt.labs.qmlmodels
Item {
	id: root
	width: 400; height: 300
	property var results: []
	TableModel { id: tm; TableModelColumn { display: "a" } TableModelColumn { display: "b" } rows: [{ a: "one", b: "a much longer text" }, { a: "two", b: "x" }] }
	TableView { id: t; width: 300; height: 100; model: tm; animate: false; reuseItems: false; delegate: Item { required property string display; implicitWidth: lab.implicitWidth + 10; implicitHeight: 13; Text { id: lab; text: display; width: 90; wrapMode: Text.NoWrap } } }
	TableView { id: u; y: 100; width: 300; height: 100; model: tm; reuseItems: false; delegate: Item { required property var model; required property int row; required property int column; required property Item tableView; property string s: [row, column, model.display, model.modelData, tableView === u].join(); implicitWidth: 30 + 10 * column; implicitHeight: 13 } }
	HorizontalHeaderView { id: h; y: 210; width: 300; syncView: t; model: ["A", "B"]; reuseItems: false; delegate: Item { required property int row; required property int column; required property int index; required property string modelData; property string s: [row, column, index, modelData].join(); implicitWidth: 10; implicitHeight: 11 } }
	VerticalHeaderView { id: v; y: 210; x: 300; height: 80; syncView: t; model: ["C", "D"]; reuseItems: false; delegate: Item { required property int row; required property int column; required property int index; required property string modelData; property string s: [row, column, index, modelData].join(); implicitWidth: 10; implicitHeight: 11 } }
	Timer { interval: 80; running: true; onTriggered: {
		const w = c => { const i = t.itemAtCell(Qt.point(c, 0)); return i.width === i.implicitWidth && i.implicitWidth > 20 }
		root.results.push([w(0), w(1), t.itemAtCell(Qt.point(1, 0)).x === t.itemAtCell(Qt.point(0, 0)).width].join())
		root.results.push(u.itemAtCell(Qt.point(1, 0))?.s + " / " + u.itemAtCell(Qt.point(0, 1))?.s)
		root.results.push(h.itemAtCell(Qt.point(1, 0))?.s + " / " + v.itemAtCell(Qt.point(0, 1))?.s + " " + [h.rows, h.columns, v.rows, v.columns].join())
	} }
}
