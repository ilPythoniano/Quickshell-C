// The window goes away (goAway) in the middle of an event. `at` says in which handler.
import QtQuick
Item {
	id: root
	property string at
	property string log
	width: 200; height: 200
	function hit(name) { log += name + " "; if (name === at) goAway() }
	Item {
		anchors.fill: parent
		HoverHandler { onHoveredChanged: root.hit("hover"); cursorShape: Qt.PointingHandCursor }
		MouseArea { anchors.fill: parent; z: -1; onPressed: root.hit("below") }
		MouseArea {
			anchors.fill: parent
			hoverEnabled: true
			TapHandler { onPressedChanged: root.hit("tapped"); gesturePolicy: TapHandler.DragThreshold }
			propagateComposedEvents: true
			onEntered: root.hit("enter")
			onPressed: root.hit("press")
			onPositionChanged: root.hit("move")
			onReleased: root.hit("release")
			onClicked: root.hit("click")
			onWheel: root.hit("wheel")
		}
	}
	FocusScope {
		focus: true
		Item { focus: true; onActiveFocusChanged: root.hit("focus"); Keys.onPressed: root.hit("key") }
	}
	Shortcut { sequence: "F5"; onActivated: root.hit("shortcut") }
}
