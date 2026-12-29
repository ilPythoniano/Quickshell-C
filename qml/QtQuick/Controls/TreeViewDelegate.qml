import QtQuick

CellDelegate {
	id: control
	required property int row
	required property int column
	required property Item treeView
	required property bool isTreeNode
	required property bool expanded
	required property bool hasChildren
	required property int depth
	property real indentation: indicator ? indicator.width : 12
	property real leftMargin: 5
	property real rightMargin: 5
	readonly property real __contentIndent: isTreeNode ? depth * indentation + (indicator ? indicator.width + spacing : 0) : 0
	__view: treeView
	implicitWidth: leftPadding + __cw + rightPadding + rightMargin
	implicitHeight: Math.max(indicator ? indicator.height : 0, __ch)
	spacing: 5
	leftPadding: leftMargin + __contentIndent
	topPadding: (height - __ch) / 2
	onPressedChanged: if (pressed && treeView.pointerNavigationEnabled && treeView.selectionModel) treeView.selectionModel.setCurrentIndex(treeView.index(row, column), ItemSelectionModel.NoUpdate)
	indicator: Item {
		x: control.leftMargin + control.depth * control.indentation
		z: 1
		implicitWidth: 20
		implicitHeight: 24
		visible: control.isTreeNode && control.hasChildren
		Item {
			anchors.centerIn: parent
			width: 9
			height: 9
			rotation: control.expanded ? 90 : 0
			Rectangle { x: 2; y: 2; width: 6; height: 1.5; rotation: 45; color: control.palette.buttonText }
			Rectangle { x: 2; y: 5.5; width: 6; height: 1.5; rotation: -45; color: control.palette.buttonText }
		}
		MouseArea { anchors.fill: parent; onClicked: control.treeView.toggleExpanded(control.row) }
	}
	contentItem: Label {
		text: control.model.display ?? ""
		visible: !control.editing
		elide: Text.ElideRight
		color: control.highlighted ? control.palette.highlightedText : control.palette.buttonText
	}
	background: Rectangle { color: control.highlighted ? control.palette.highlight : control.treeView.alternatingRows && control.row % 2 ? control.palette.alternateBase : control.palette.base }
}
