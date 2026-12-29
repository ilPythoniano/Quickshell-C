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
	property var evs: []
	TreeModel { id: trm; TableModelColumn { display: "n" } TableModelColumn { display: "v" }
		rows: [{n: "a", v: 1, rows: [{n: "a1", v: 2}, {n: "a2", v: 3, rows: [{n: "a21", v: 4}]}]}, {n: "b", v: 5}] }
	TreeView { id: tr; reuseItems: false; animate: false; width: 200; height: 200; model: trm; onExpanded: (r, d) => root.evs.push("ex" + r + d); onCollapsed: (r, rec) => root.evs.push("co" + r + rec)
		delegate: Rectangle { required property TreeView treeView; required property bool isTreeNode; required property bool expanded; required property bool hasChildren; required property int depth; implicitWidth: 40; implicitHeight: 20; property string s: [row, column, model.display, isTreeNode, expanded, hasChildren, depth, treeView === tr].join() } }
	function cells(t, rs, cs) { let o = []; for (let r = 0; r < rs; r++) for (let c = 0; c < cs; c++) { let i = t.itemAtCell(Qt.point(c, r)); o.push(i ? [r, c, i.x, i.width, i.height, i.s ?? i.text].join(" ") : null) } return o }
	Timer { interval: 80; running: true; onTriggered: {
		info("tr", tr); cells(tr, 2, 2).forEach(x => log(" c", x)); tr.expand(0); tr.forceLayout(); info("exf", tr); cells(tr, 4, 1).forEach(x => log(" c", x)); log("d", [tr.depth(1), tr.isExpanded(0), tr.isExpanded(1)]); tr.expandRecursively(); tr.forceLayout(); cells(tr, 5, 2).forEach(x => log(" c", x)); tr.collapse(0); tr.forceLayout(); info("co", tr); tr.expand(0); tr.forceLayout(); info("re", tr); tr.collapseRecursively(); tr.forceLayout(); info("cr", tr); tr.toggleExpanded(0); tr.forceLayout(); info("tg", tr); tr.toggleExpanded(1); tr.forceLayout(); info("tg1", tr); log("evs", evs)
		log("ti", [tr.index(1, 0).row, trm.index([0, 1], 0).row, trm.getRow(trm.index([0, 1], 0)).n, trm.data(trm.index([0, 1, 0], 1), 'display'), tr.modelIndex(Qt.point(0, 2)).row, trm.columnCount]); trm.appendRow(trm.index([1], 0), {n: "b1", v: 9}); trm.appendRow({n: "c", v: 8}); tr.expand(tr.rows - 2); tr.forceLayout(); cells(tr, 6, 1).forEach(x => log(" c", x)); trm.removeRow(trm.index([0, 0], 0)); tr.forceLayout(); cells(tr, 3, 1).forEach(x => log(" c", x)); tr.expandToIndex(trm.index([0, 0, 0], 0)); tr.forceLayout(); info("eti", tr)
	} }
}
