// run: 700
import QtQuick
import QtQuick.Controls
import Qt.labs.qmlmodels

Item {
	id: root
	width: 640
	height: 480
	property var results: []
	function say(...a) { results.push(a.join(" ")) }
	component Cell: Rectangle {
		required property var model
		required property int row
		required property int column
		implicitWidth: 40
		implicitHeight: 18
		readonly property string cell: row + "," + column + "=" + model.display
	}
	component Entry: Rectangle {
		required property var modelData
		required property int row
		required property int column
		implicitWidth: 30 + column * 5
		implicitHeight: 18 + row
		readonly property string cell: row + "," + column + "=" + modelData
	}
	component Word: Rectangle {
		required property var modelData
		implicitWidth: 30 + modelData.length * 5
		implicitHeight: 18
		readonly property string cell: modelData
	}
	TableModel {
		id: people
		TableModelColumn { display: "name" }
		TableModelColumn { display: "age" }
		TableModelColumn { display: "town" }
		rows: [{ name: "ann", age: 3, town: "Rome" }, { name: "bob", age: 44, town: "Bonn" }, { name: "cy", age: 5, town: "Oslo" }, { name: "di", age: 6, town: "Bern" }]
	}
	ListModel { id: titles; ListElement { title: "one"; other: "uno" } ListElement { title: "two"; other: "due" } }
	TableView {
		id: table
		x: 60
		y: 40
		width: 100
		height: 60
		model: people
		columnWidthProvider: c => 50 + c * 10
		rowHeightProvider: r => 25
		delegate: Cell {}
	}
	HorizontalHeaderView { id: top; syncView: table; anchors.left: table.left; delegate: Cell {} }
	VerticalHeaderView { id: left; syncView: table; anchors.top: table.top; delegate: Cell {} }
	HorizontalHeaderView { id: named; y: 120; syncView: table; model: ["Name", "Age", "Town"] }
	HorizontalHeaderView { id: roles; y: 160; width: 300; height: 40; model: titles; textRole: "title" }
	HorizontalHeaderView { id: objects; y: 200; width: 300; height: 40; model: [{ n: "x" }, { n: "y" }]; textRole: "n" }
	VerticalHeaderView { id: side; y: 240; width: 60; height: 200; model: ["p", "q", "r"] }
	VerticalHeaderView { id: plain; x: 100; y: 240; width: 60; height: 200; model: ["p", "q", "r"]; delegate: Entry {} }
	HorizontalHeaderView { id: wide; x: 200; y: 240; width: 200; height: 40; model: ["p", "qq", "r"]; delegate: Word {} }
	HorizontalHeaderView { id: bare }
	VerticalHeaderView { id: bareSide }
	TableView {
		id: cells
		x: 400
		width: 200
		height: 100
		model: people
		selectionModel: ItemSelectionModel { id: picked; model: people }
		delegate: TableViewDelegate { implicitWidth: 60; implicitHeight: 20 }
	}
	TreeModel { id: branches; TableModelColumn { display: "a" } rows: [{ a: "root", rows: [{ a: "leaf" }] }, { a: "last" }] }
	TreeView { id: tree; x: 400; y: 120; width: 200; height: 100; model: branches; delegate: TreeViewDelegate {} }
	function at(v, c, r) { return v.itemAtCell(Qt.point(c, r)) }
	function text(v) { let r = []; for (let y = 0; y < v.rows; y++) for (let x = 0; x < v.columns; x++) { let k = at(v, x, y); if (k) r.push(k.cell ?? k.contentItem.text) } return r.join(" ") }
	function view(n, v) { say(n, v.rows, v.columns, "implicit", v.implicitWidth, v.implicitHeight, "size", v.width, v.height, "role", v.textRole, "direction", v.syncDirection, "|", text(v)) }
	function box(k) { return [k.x, k.y, k.width, k.height].join(" ") }
	Timer {
		interval: 200
		running: true
		onTriggered: {
			for (let [n, v] of Object.entries({ top, left, plain, wide })) view(n, v)
			for (let v of [named, roles, objects, side]) say("texts", v.rows, v.columns, v.textRole, text(v))
			for (let v of [bare, bareSide]) say("bare", v.implicitWidth, v.implicitHeight, v.rows, v.columns, v.textRole, v.resizableColumns, v.resizableRows, v.syncDirection, v.syncView)
			say("moving", bare.movableColumns, bareSide.movableRows)
			say("cells", box(at(wide, 1, 0)), "/", box(at(top, 1, 0)), "/", box(at(left, 0, 1)), "/", box(at(named, 1, 0)))
			let h = at(named, 0, 0), s = at(side, 0, 0)
			say("delegate", h.orientation, s.orientation, h.headerView === named, h.tableView === named, h.padding, h.highlighted, h.background.color, h.implicitHeight - h.contentItem.implicitHeight)
			let c = at(cells, 0, 1)
			say("table", text(cells).split(" ").slice(0, 6).join(" "), c.background.color, at(cells, 0, 0).background.color, c.selected, c.current, c.padding, c.tableView === cells)
			table.contentX = 20
			table.contentY = 30
			picked.select(people.index(1, 0), ItemSelectionModel.Select)
			picked.setCurrentIndex(people.index(0, 1), ItemSelectionModel.NoUpdate)
			roles.textRole = "other"
			tree.expand(0)
			after.start()
		}
	}
	Timer {
		id: after
		interval: 200
		onTriggered: {
			say("scrolled", top.contentX, top.contentY, left.contentX, left.contentY)
			say("role", text(roles))
			let c = at(cells, 0, 1), d = at(cells, 1, 0)
			say("selected", c.selected, c.highlighted, c.background.color, c.contentItem.color, d.current, d.background.border.width, d.background.border.color)
			for (let r of [0, 1, 2]) {
				let k = at(tree, 0, r)
				say("tree", k.contentItem.text, k.depth, k.isTreeNode, k.hasChildren, k.expanded, k.leftPadding, k.indicator.x, k.indicator.visible, k.implicitHeight, k.indentation, k.leftMargin, k.rightMargin, k.spacing)
			}
			people.appendRow({ name: "ed", age: 7, town: "Lyon" })
			last.start()
		}
	}
	Timer { id: last; interval: 100; onTriggered: { say("grown", left.rows, left.contentHeight, top.contentWidth); root.results = results } }
}
