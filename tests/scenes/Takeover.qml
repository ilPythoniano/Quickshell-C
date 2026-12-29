// A press shared between handlers and what lies above them; driven by tests/test_controls.c. What it says was recorded from Qt.
import QtQuick
import QtQuick.Controls
Item {
	id: root
	width: 400; height: 700
	property string log
	function say(s) { log += s + " " }
	component Area: MouseArea { anchors.fill: parent; anchors.margins: 5; onPressed: root.say("Mp"); onReleased: root.say("Mr"); onClicked: root.say("Mc"); onCanceled: root.say("Mx") }
	component Tap: TapHandler { onTapped: root.say("Tt"); onPressedChanged: root.say("T" + (pressed ? "+" : "-")); onCanceled: root.say("Tx") }
	component Dr: DragHandler { target: null; onActiveChanged: root.say("D" + (active ? "+" : "-")) }
	component Pt: PointHandler { onActiveChanged: root.say("P" + (active ? "+" : "-")) }
	Column {
		Item { width: 200; height: 40; Tap { } Area { } }
		Item { width: 200; height: 40; Tap { gesturePolicy: TapHandler.WithinBounds } Area { } }
		Item { width: 200; height: 40; Tap { gesturePolicy: TapHandler.ReleaseWithinBounds } Area { } }
		Item { width: 200; height: 40; Dr { } Area { } }
		Item { width: 200; height: 40; Pt { } Area { } }
		Item { width: 200; height: 40; Dr { } Area { preventStealing: true } }
		Item { width: 200; height: 40; Dr { } Button { anchors.fill: parent; onPressed: root.say("Bp"); onReleased: root.say("Br"); onClicked: root.say("Bc"); onCanceled: root.say("Bx") } }
		Item { width: 200; height: 40; Tap { } Button { anchors.fill: parent; onPressed: root.say("Bp"); onReleased: root.say("Br"); onClicked: root.say("Bc"); onCanceled: root.say("Bx") } }
		Item { width: 200; height: 40; Item { anchors.fill: parent; Tap { } } Area { } }
		Item { width: 200; height: 40; Item { anchors.fill: parent; Dr { } } Area { } }
		Item { width: 200; height: 40; Tap { } Item { anchors.fill: parent; TapHandler { onTapped: root.say("It") } } }
		Item { width: 200; height: 40; Dr { } Item { anchors.fill: parent; TapHandler { onTapped: root.say("It"); onCanceled: root.say("Ix") } } }
		Item { width: 200; height: 40; Dr { } Item { anchors.fill: parent; TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: root.say("It"); onCanceled: root.say("Ix") } } }
		Item { width: 200; height: 40; Dr { grabPermissions: PointerHandler.CanTakeOverFromHandlersOfDifferentType } Area { } }
		Item { width: 200; height: 40; clip: true; Dr { } Flickable { anchors.fill: parent; contentWidth: 600; contentHeight: 40; onDraggingChanged: root.say("F" + (dragging ? "+" : "-")); Area { } } }
		Item { width: 200; height: 40; HoverHandler { onHoveredChanged: root.say("H" + (hovered ? "+" : "-")) } Tap { acceptedButtons: Qt.RightButton } Area { } }
	}
}
