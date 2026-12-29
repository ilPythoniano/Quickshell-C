import QtQuick
import QtQuick.NativeControls

AbstractButton {
	id: control
	property bool highlighted: false
	property var menu: null
	property var menuBar: null
	property bool __shown: false // this press has already counted
	signal triggered()
	padding: 6
	spacing: 6
	focusPolicy: Qt.NoFocus
	activeFocusOnTab: false
	hoverEnabled: false
	onPressedChanged: if (pressed) { __shown = true; triggered() }
	onClicked: { if (!__shown) triggered(); __shown = false }
	onCanceled: __shown = false
	onTriggered: if (menuBar) menuBar.__press(control)
	onMenuBarChanged: if (menu) menu.__bar = menuBar
	onMenuChanged: {
		if (!menu) return
		menu.parent = control
		menu.closePolicy = Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent | Popup.CloseOnReleaseOutsideParent
		menu.__bar = menuBar
	}
	Connections {
		target: control.menu
		function onAboutToShow() { control.menu.y = control.height }
		function onAboutToHide() { if (control.menuBar) control.menuBar.__hidden(control) }
	}
	contentItem: IconLabel {
		control: control
		color: control.down || control.highlighted ? control.palette.highlightedText : control.palette.text
	}
	background: Rectangle {
		implicitWidth: 20
		implicitHeight: 20
		color: control.palette.highlight
		visible: control.down || control.highlighted
	}
}
