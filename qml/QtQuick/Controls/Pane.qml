import QtQuick

Control {
	id: control
	__scope: true
	default property alias contentData: body.data
	readonly property alias contentChildren: body.children
	property real contentWidth: __cw
	property real contentHeight: __ch
	padding: 9
	implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, contentWidth + leftPadding + rightPadding)
	implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, contentHeight + topPadding + bottomPadding)
	MouseArea { anchors.fill: parent } // presses do not reach what is below
	contentItem: Item {
		id: body
		implicitWidth: children.length === 1 ? children[0].implicitWidth : 0
		implicitHeight: children.length === 1 ? children[0].implicitHeight : 0
	}
	background: Rectangle { color: control.palette.window }
}
