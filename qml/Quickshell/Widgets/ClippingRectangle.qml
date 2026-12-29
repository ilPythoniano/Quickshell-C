import QtQuick
import Quickshell.Widgets.Native

ClipArea {
	id: root
	property bool contentInsideBorder: !contentUnderBorder
	default property alias data: contentItem.data
	property alias children: contentItem.children
	readonly property alias contentItem: contentItem

	resources: Item { // by name: the default property already leads into it
		id: contentItem
		parent: root
		anchors.fill: parent
		anchors.margins: root.contentInsideBorder ? root.border.width : 0
	}
}
