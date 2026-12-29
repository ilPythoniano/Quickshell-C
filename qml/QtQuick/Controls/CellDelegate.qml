import QtQuick

ItemDelegate { // the common part of the delegates of tables, trees and headers
	id: control
	required property var model
	required property bool current
	required property bool selected
	required property bool editing
	property Item __view: TableView.view
	property bool __late: true
	function __fit() { // the view has measured the cell before its text was there
		if (!__late || !__view) return
		__late = false
		Qt.callLater(__view.forceLayout)
	}
	padding: 0
	spacing: 0
	highlighted: selected
	onImplicitWidthChanged: if (__late) Qt.callLater(__fit) // not now: the attached view is not known yet
	onImplicitHeightChanged: if (__late) Qt.callLater(__fit)
}
