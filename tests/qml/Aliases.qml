import QtQuick
// Names a document redeclares, and assignments to its own aliases.
Item {
	id: root
	property var results: [root.children.length + " " + (inner.parent === root ? "inner" : "lost"), root.pad, inner.width, inner.border.width, root.edge.width,
		String(Qt.resolvedUrl("folder/sub/")).slice(-11), String(Qt.resolvedUrl("folder/sub")).slice(-10), String(Qt.resolvedUrl("folder/../x/./")).slice(-3)]
	default property alias data: inner.data
	property alias pad: inner.width
	property alias edge: inner.border
	pad: 6 * two
	edge.width: 3
	property int two: 2
	Rectangle { id: inner; width: 1 }
}
