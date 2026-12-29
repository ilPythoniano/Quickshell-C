import QtQuick
Item {
	default property alias content: box.data
	property alias boxed: box
	readonly property bool h: own.running
	Timer { id: own }
	Item { id: box; anchors.fill: parent }
}
