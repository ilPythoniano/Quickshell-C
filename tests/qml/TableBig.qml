// run: 1200
import QtQuick
import Qt.labs.qmlmodels
Item {
	id: root
	width: 400; height: 300
	property var results: []
	property int live: 0
	function info(k, t) { results.push(k + ": " + [t.rows, t.columns, t.leftColumn, t.rightColumn, t.topRow, t.bottomRow, t.contentWidth, t.contentHeight, t.contentX, t.contentY, t.originX, t.originY].map(v => Math.round(v * 100) / 100).join()) }
	TableModel { id: tm
		Component.onCompleted: {}
	}
	TableView { id: big; width: 120; height: 100; animate: false; reuseItems: false; model: 1000000; delegate: Rectangle { implicitWidth: 30; implicitHeight: 15; Component.onCompleted: root.live++; Component.onDestruction: root.live-- } }
	property int cells: 0
	TableView { id: wide; width: 300; height: 180; animate: false; reuseItems: false; rowSpacing: 1; columnSpacing: 2
		columnWidthProvider: c => 40 + c % 3 * 10
		rowHeightProvider: r => 20 + r % 2 * 4
		delegate: Rectangle { required property int row; required property int column; required property var model; property string s: row + "/" + column + "/" + model.display; Component.onCompleted: root.cells++; Component.onDestruction: root.cells-- }
	}
	Component { id: col; TableModelColumn {} }
	function cell(t, r, c) { const i = t.itemAtCell(Qt.point(c, r)); return i ? [i.x, i.y, i.width, i.height, i.s].join(" ") : "null" }
	TableModel { id: grid
		TableModelColumn { display: "a" } TableModelColumn { display: "b" } TableModelColumn { display: "a" } TableModelColumn { display: "b" } TableModelColumn { display: "a" } TableModelColumn { display: "b" }
		TableModelColumn { display: "a" } TableModelColumn { display: "b" } TableModelColumn { display: "a" } TableModelColumn { display: "b" } TableModelColumn { display: "a" } TableModelColumn { display: "b" }
	}
	property int step: 0
	Component.onCompleted: { const l = []; for (let i = 0; i < 300; i++) l.push({ a: "a" + i, b: i }); grid.rows = l; wide.model = grid }
	Timer { interval: 60; running: true; repeat: true; onTriggered: switch (root.step++) {
	case 0: root.info("big", big); root.results.push("live " + root.live); big.contentY = 7000000; break
	case 1: root.info("jump", big); root.results.push("live " + root.live); big.positionViewAtRow(999999, TableView.AlignBottom); break
	case 2: root.info("end", big); big.positionViewAtRow(500, TableView.AlignTop); break
	case 3: root.info("500", big); big.positionViewAtRow(505, TableView.AlignVCenter); break
	case 4: root.info("505", big); big.positionViewAtRow(503, TableView.Visible); break
	case 5: root.info("503", big); big.positionViewAtRow(600, TableView.Contain); break
	case 6: root.info("600", big); big.positionViewAtRow(3, TableView.Visible, 5); break
	case 7: root.info("3", big); root.info("wide", wide); root.results.push(root.cells, root.cell(wide, 0, 0), root.cell(wide, 3, 2)); wide.contentX = 60; wide.contentY = 30; break
	case 8: root.info("small", wide); root.results.push(root.cells, root.cell(wide, 3, 2)); wide.positionViewAtCell(Qt.point(11, 299), TableView.AlignBottom | TableView.AlignRight); break
	case 9: root.info("corner", wide); root.results.push(root.cells, root.cell(wide, 299, 11)); wide.positionViewAtCell(Qt.point(0, 0), TableView.AlignTop | TableView.AlignLeft); break
	case 10: root.info("home", wide); root.results.push(root.cells, root.cell(wide, 0, 0)); break
	} }
}
