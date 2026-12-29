// run: 300
import QtQuick
import Qt.labs.qmlmodels
Item {
	id: root
	width: 400; height: 300
	property var results: []
	function log(k, v) { results.push(k + ": " + JSON.stringify(v)) }
	function info(k, t) { log(k, [t.rows, t.columns, t.leftColumn, t.rightColumn, t.topRow, t.bottomRow, t.contentWidth, t.contentHeight, t.contentX, t.contentY, t.width, t.height, t.originX, t.originY]) }
	property int live: 0
	property var evs: []
	TableModel { id: tm
		TableModelColumn { display: "name"; edit: "name" }
		TableModelColumn { display: "age"; decoration: function(i) { return "d" + i.row + i.column } }
		rows: [{name: "a", age: 1}, {name: "b", age: 2}, {name: "c", age: 3}]
		onRowCountChanged: root.evs.push("rc" + rowCount)
		onRowsChanged: root.evs.push("rows")
	}
	TableView { id: t1; animate: false; reuseItems: false; width: 200; height: 100; model: tm; columnSpacing: 2; rowSpacing: 3
		delegate: Rectangle { required property int row; required property int column; required property int index; required property var model; required property string display
			required property bool current; required property bool selected; required property bool editing
			implicitWidth: 60 + column * 10; implicitHeight: 20 + row; property string s: [row, column, index, model.display, model.row, model.column, model.index, display, current, selected, editing, model.decoration, TableView.view === t1].join() }
	}
	TableView { id: t2; animate: false; reuseItems: false; width: 120; height: 100; model: 1000; delegate: Rectangle { implicitWidth: 30; implicitHeight: 15; property string s: [row, column, index, model.index, modelData, model.modelData].join(); Component.onCompleted: root.live++; Component.onDestruction: root.live-- } }
	TableView { id: t3; animate: false; reuseItems: false; width: 120; height: 100; model: ["x", "y"]; delegate: Text { width: 10; height: 10; text: modelData + index + row + column } }
	TableView { id: t4; animate: false; reuseItems: false; width: 120; height: 100; model: ListModel { ListElement { n: 1 } ListElement { n: 5 } } delegate: Item { implicitWidth: 30; implicitHeight: 15; property string s: [row, column, index, n, model.n].join() } }
	TableView { id: t5; animate: false; reuseItems: false; width: 120; height: 100; model: 30; columnWidthProvider: c => 44; rowHeightProvider: r => r == 1 ? 0 : 10 + r; delegate: Item { property string s: [row, column, width, height, x, y].join() } }
	function cells(t, rs, cs) { let o = []; for (let r = 0; r < rs; r++) for (let c = 0; c < cs; c++) { let i = t.itemAtCell(Qt.point(c, r)); o.push(i ? [r, c, i.x, i.y, i.width, i.height, i.s ?? i.text].join(" ") : null) } return o }
	Timer { interval: 60; running: true; onTriggered: {
		info("t1", t1); cells(t1, 3, 2).forEach(x => log(" c", x))
		info("t2", t2); log("live", live); cells(t2, 9, 1).forEach(x => log(" c", x))
		info("t3", t3); log("t3", cells(t3, 2, 1)); info("t4", t4); log("t4", cells(t4, 2, 1)); info("t5", t5); log("t5", cells(t5, 6, 1))
		log("tm", [tm.rowCount, tm.columnCount, tm.data(tm.index(1, 1), "display"), tm.data(tm.index(1, 0), "edit"), tm.data(tm.index(1,1),"decoration"), tm.getRow(1).name, tm.rows.map(r => r.name + r.age)])
		tm.appendRow({name: "d", age: 4}); tm.insertRow(0, {name: "e", age: 9}); tm.setRow(1, {name: "f", age: 7}); tm.removeRow(2); log("rows", tm.rows.map(r => r.name + r.age))
		 tm.moveRow(0, 1, 1); log("moved", tm.rows.map(r => r.name + r.age))
		log("evs", evs)
		t1.forceLayout(); info("t1 after", t1); cells(t1, 4, 2).forEach(x => log(" c", x))
		log("mode", [TableView.AlignLeft, TableView.AlignRight, TableView.AlignHCenter, TableView.AlignTop, TableView.AlignBottom, TableView.AlignVCenter, TableView.AlignCenter, TableView.Visible, TableView.Contain, TableView.SelectionDisabled, TableView.SelectCells, TableView.SelectRows, TableView.SelectColumns])
		log("cap", [t1.cellAtPosition(65, 5), t1.cellAtPosition(61, 5), t1.cellAtPosition(61, 5, true), t1.cellAtPosition(500, 5), t1.cellAtPosition(Qt.point(3, 22), true)])
		log("load", [t1.isColumnLoaded(0), t1.isColumnLoaded(5), t1.isRowLoaded(1), t1.columnWidth(0), t1.columnWidth(1), t1.columnWidth(7), t1.rowHeight(0), t1.implicitColumnWidth(0), t1.implicitRowHeight(1), t1.explicitColumnWidth(0)])
		t1.setColumnWidth(0, 100); info("scw", t1); t1.forceLayout(); info("scw2", t1); log("w", [t1.columnWidth(0), t1.explicitColumnWidth(0), t1.implicitColumnWidth(0)]); t1.setColumnWidth(0, 0); t1.setRowHeight(1, 40); t1.forceLayout(); info("scw3", t1); cells(t1, 4, 2).forEach(x => log(" c", x)); t1.clearColumnWidths(); t1.forceLayout(); log("w", t1.columnWidth(0))
		log("def", [t1.currentRow, t1.currentColumn, t1.keyNavigationEnabled, t1.pointerNavigationEnabled, t1.alternatingRows, t1.reuseItems, t1.syncDirection, String(t1.syncView), t1.animate, t1.selectionBehavior, t1.selectionMode, t1.resizableColumns, t1.resizableRows, t1.editTriggers, t1.clip, t1.interactive, t1.boundsBehavior, t1.activeFocusOnTab])
		t2.model = 5; t2.forceLayout(); info("shrunk", t2); t2.model = []; t2.forceLayout(); info("empty", t2)
		log("idx", [t1.index(1, 1).row, t1.modelIndex(Qt.point(1, 2)).row, t1.rowAtIndex(t1.index(2, 1)), t1.cellAtIndex(t1.index(2, 1))])
	} }
}
