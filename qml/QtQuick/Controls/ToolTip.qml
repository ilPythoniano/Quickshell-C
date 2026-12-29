import QtQuick

Popup {
	id: control
	property string text
	property int delay: 0
	property int timeout: -1
	x: parent ? (parent.width - implicitWidth) / 2 : 0
	y: -implicitHeight - 3
	margins: 6
	padding: 6
	closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent | Popup.CloseOnReleaseOutsideParent
	function __ask(on) {
		wait.stop()
		if (on && !visible && delay > 0) wait.restart()
		else __go(on)
	}
	function show(what, ms) {
		if (what !== undefined) text = what
		if (ms !== undefined && ms >= 0) timeout = ms
		open()
	}
	function hide() { close() }
	property Timer __wait: Timer { id: wait; interval: control.delay; onTriggered: control.__go(true) }
	property Timer __limit: Timer { interval: Math.max(0, control.timeout); running: control.visible && control.timeout >= 0; onTriggered: control.close() }
	contentItem: Text {
		text: control.text
		font: control.font
		wrapMode: Text.Wrap
		color: control.palette.toolTipText
	}
	background: Rectangle {
		color: control.palette.toolTipBase
		border.color: control.palette.toolTipText
	}
}
