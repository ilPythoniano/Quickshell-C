import QtQuick
Item {
	id: root
	width: 400; height: 400
	property int clicks: 0
	property string log: ""
	property alias a: a
	property alias b: b
	property real aoff: a.offset
	property int aidx: a.currentIndex
	property bool amoving: a.moving
	property bool aflicking: a.flicking
	property bool adragging: a.dragging
	property real boff: b.offset
	property int bidx: b.currentIndex
	property alias snap: a.snapMode
	property alias inter: a.interactive
	property alias maxv: a.maximumFlickVelocity
	PathView {
		id: a; width: 400; height: 60; model: 4; highlightMoveDuration: 60
		delegate: Rectangle { width: 80; height: 40; MouseArea { anchors.fill: parent; onClicked: root.clicks++ } }
		onMovementStarted: root.log += "M"
		onMovementEnded: root.log += "m"
		onDragStarted: root.log += "D"
		onDragEnded: root.log += "d"
		onFlickStarted: root.log += "F"
		onFlickEnded: root.log += "f"
		path: Path { startX: 0; startY: 30; PathLine { x: 400; y: 30 } }
	}
	PathView {
		id: b; y: 100; width: 300; height: 300; model: 20; pathItemCount: 8; dragMargin: 30; highlightMoveDuration: 60
		delegate: Rectangle { width: 30; height: 30 }
		path: Path { startX: 50; startY: 50; PathLine { x: 250; y: 50 } PathLine { x: 250; y: 250 } PathLine { x: 50; y: 250 } PathLine { x: 50; y: 50 } }
	}
}
