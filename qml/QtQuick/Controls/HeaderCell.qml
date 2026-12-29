import QtQuick

CellDelegate {
	id: control
	property Item tableView: __view
	property Item headerView: __view
	readonly property string __role: headerView && headerView.textRole ? headerView.textRole : ""
	readonly property var __text: { // the role of a model's row, of an object in an array, or the entry itself
		let v = model.modelData
		if (!__role) return v
		let r = model[__role]
		return r === undefined && v ? v[__role] : r
	}
	padding: 8
	contentItem: Label {
		text: control.__text ?? ""
		color: control.highlighted ? control.palette.highlightedText : control.palette.buttonText
		horizontalAlignment: Text.AlignHCenter
		verticalAlignment: Text.AlignVCenter
	}
	background: Rectangle { color: control.highlighted ? control.palette.highlight : control.palette.button }
}
