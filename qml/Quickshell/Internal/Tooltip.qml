import QtQuick
import Quickshell

// A short label under `target`; after flash() it shows `actionText` for a moment.
PopupWindow {
	id: tip
	required property Item target
	required property string text
	property string actionText
	property bool show: false
	property bool open: false
	property bool acted: false
	property real shade: open ? 1 : 0

	function flash() {
		acted = true;
		open = true;
		hold.restart();
	}
	onShowChanged: hold.restart()

	anchor {
		window: tip.target.QsWindow.window
		adjustment: PopupAdjustment.Slide
		edges: Edges.Top | Edges.Left
		gravity: Edges.Bottom | Edges.Right
		onAnchoring: {
			const p = tip.target.QsWindow.contentItem.mapFromItem(tip.target, (tip.target.width - tip.width) / 2, tip.target.height + 5);
			tip.anchor.rect.x = p.x;
			tip.anchor.rect.y = p.y;
		}
	}
	color: "transparent"
	visible: shade > 0
	onVisibleChanged: if (!visible) acted = false
	implicitWidth: label.implicitWidth + 12
	implicitHeight: label.implicitHeight + 10

	Timer {
		id: hold
		interval: tip.acted ? 900 : 400
		onTriggered: tip.open = tip.show && !tip.acted
	}
	Behavior on shade { NumberAnimation { duration: 150 } }

	Rectangle {
		anchors.fill: parent
		opacity: tip.shade
		radius: 5
		color: "#303446"
		border { width: 1; color: "#626880" }
		Text {
			id: label
			anchors.centerIn: parent
			text: tip.acted ? tip.actionText : tip.text
			textFormat: Text.PlainText
			color: "#e6e9f5"
		}
	}
}
