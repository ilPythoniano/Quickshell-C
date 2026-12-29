// run: 400
import QtQuick
import QtQml.Models
import Qt.labs.qmlmodels
Item {
	id: root
	width: 400; height: 300
	property var results: []
	function log(k, v) { results.push(k + ": " + JSON.stringify(v)) }
	function info(k, t) { log(k, [t.rows, t.columns, t.leftColumn, t.rightColumn, t.topRow, t.bottomRow, t.contentWidth, t.contentHeight, t.contentX, t.contentY, t.width, t.height, t.originX, t.originY]) }
	property int la: 0; property int lb: 0; property int lc: 0; property var evs: []
	function mk(n, m) { let a = []; for (let i = 0; i < n; i++) { let o = {}; for (let k = 0; k < m; k++) o["c" + k] = i * 100 + k; a.push(o) } return a }
	TableModel { id: tm; TableModelColumn { display: "c0"; edit: "c0" } TableModelColumn { display: "c1" } TableModelColumn { display: "c2" } TableModelColumn { display: "c3" } TableModelColumn { display: "c4" } TableModelColumn { display: "c5" } rows: root.mk(50, 6) }
	ItemSelectionModel { id: sel; model: tm; onCurrentChanged: (c, p) => root.evs.push("cur" + c.row + c.column + p.row) }
	TableView { id: a; reuseItems: false; width: 100; height: 100; model: tm; animate: false; selectionModel: sel; columnSpacing: 1; rowSpacing: 1
		delegate: Rectangle { required property bool current; required property bool selected; implicitWidth: 40 + row; implicitHeight: 20; property string s: [row, column, current, selected].join(); Component.onCompleted: root.la++; Component.onDestruction: root.la-- } }
	TableView { id: b; animate: false; width: 100; height: 100; model: tm; reuseItems: false; delegate: Rectangle { implicitWidth: 40; implicitHeight: 20; Component.onCompleted: root.lb++; Component.onDestruction: root.lb-- } }
	TableView { id: sy; reuseItems: false; y: 100; width: 100; height: 30; syncView: a; syncDirection: Qt.Horizontal; model: tm; delegate: Rectangle { implicitWidth: 5; implicitHeight: 9 } }
	function cells(t, rs, cs) { let o = []; for (let r = 0; r < rs; r++) for (let c = 0; c < cs; c++) { let i = t.itemAtCell(Qt.point(c, r)); o.push(i ? [r, c, i.x, i.width, i.height, i.s ?? i.text].join(" ") : null) } return o }
	Timer { interval: 80; running: true; onTriggered: {
		log("live", [la, lb]); info("a", a); info("b", b); info("sy", sy)
		b.contentX = 40; info("bx40", b); b.contentX = 41; b.contentY = 20; info("bx41", b); b.contentY = 21; info("by21", b); b.contentY = 0; b.contentX = 0; info("b0", b)
		a.contentX = 30; info("a30", a); info("sy30", sy); a.contentY = 60; info("a60", a); sy.contentX = 10; log("sync", [a.contentX]); a.forceLayout(); info("afl", a)
		log("sd", [tm.setData(tm.index(0, 0), "display", 55), tm.getRow(0).c0, tm.data(tm.index(0, 0), "display")])
		a.contentX = 0; a.contentY = 0; more.start() } }
	Timer { id: more; interval: 40; onTriggered: {
		sel.setCurrentIndex(tm.index(1, 1), ItemSelectionModel.NoUpdate); log("cur", [a.currentRow, a.currentColumn, cells(a, 2, 2)])
		sel.select(tm.index(0, 0), ItemSelectionModel.Select); log("selected", [cells(a, 1, 1), sel.hasSelection, sel.selectedIndexes.length, sel.isSelected(tm.index(0, 0)), sel.isSelected(tm.index(1, 1))])
		sel.select(tm.index(2, 0), ItemSelectionModel.ClearAndSelect | ItemSelectionModel.Rows); log("rows", [cells(a, 3, 2), sel.selectedIndexes.length]); sel.clear(); log("clr", [a.currentRow, sel.hasSelection])
		tm.removeRow(0); tm.insertRow(2, { c0: -1, c1: -2, c2: -3, c3: -4, c4: -5, c5: -6 }); a.forceLayout(); info("edited", a); log("cells", cells(a, 5, 2)); log("evs", evs)
	} }
}
