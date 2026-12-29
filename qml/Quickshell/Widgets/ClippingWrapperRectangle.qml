import QtQuick
import Quickshell.Widgets

ClippingRectangle {
	id: root
	readonly property real __inset: contentInsideBorder ? border.width * 2 : 0
	property alias margin: manager.margin
	property alias extraMargin: manager.extraMargin
	property alias topMargin: manager.topMargin
	property alias bottomMargin: manager.bottomMargin
	property alias leftMargin: manager.leftMargin
	property alias rightMargin: manager.rightMargin
	property alias resizeChild: manager.resizeChild
	property alias implicitWidth: manager.implicitWidth
	property alias implicitHeight: manager.implicitHeight
	property alias child: manager.child

	__implicitWidth: contentItem.implicitWidth + __inset
	__implicitHeight: contentItem.implicitHeight + __inset

	MarginWrapperManager {
		id: manager
		wrapper: root.contentItem
	}
}
