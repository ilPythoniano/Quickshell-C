import QtQuick

Pane {
	id: control
	enum Position { Header, Footer }
	property int position: ToolBar.Header
	readonly property color __light: Qt.lighter(palette.window, 1.04)
	readonly property color __dark: Qt.darker(palette.window, 1.4)
	padding: 0
	leftPadding: 6
	rightPadding: 6
	topPadding: position === ToolBar.Footer ? 1 : 0
	bottomPadding: position === ToolBar.Header ? 1 : 0
	background: Rectangle {
		implicitHeight: 26
		gradient: Gradient {
			GradientStop { position: 0; color: Qt.lighter(control.palette.window, 1.04) }
			GradientStop { position: 1; color: control.palette.window }
		}
		Rectangle { width: parent.width; height: 1; color: control.position === ToolBar.Header ? control.__light : control.__dark }
		Rectangle { y: parent.height - height; width: parent.width; height: 1; color: control.position === ToolBar.Header ? control.__dark : control.__light }
	}
}
