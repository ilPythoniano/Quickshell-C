import QtQuick

CellDelegate {
	id: control
	required property int row
	required property int column
	property Item tableView: __view
	onPressedChanged: if (pressed && tableView && tableView.pointerNavigationEnabled && tableView.selectionModel) tableView.selectionModel.setCurrentIndex(tableView.index(row, column), ItemSelectionModel.NoUpdate)
	contentItem: Label {
		text: control.model.display ?? ""
		visible: !control.editing
		elide: Text.ElideRight
		color: control.highlighted ? control.palette.highlightedText : control.palette.buttonText
	}
	background: Rectangle {
		color: control.highlighted ? control.palette.highlight : control.tableView && control.tableView.alternatingRows && control.row % 2 ? control.palette.alternateBase : control.palette.base
		border.width: control.current ? 2 : 0
		border.color: control.current ? control.palette.highlight : "black"
	}
}
