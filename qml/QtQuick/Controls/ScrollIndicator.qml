import QtQuick

ScrollBar {
	id: control
	interactive: false
	minimumSize: 0
	active: __flick ? (horizontal ? __flick.movingHorizontally : __flick.movingVertically) : false
	contentItem: Rectangle {
		implicitWidth: 2
		implicitHeight: 2
		color: control.palette.mid
		visible: control.size < 1
		opacity: control.active ? 0.75 : 0
		Behavior on opacity { NumberAnimation { duration: 200 } }
	}
}
