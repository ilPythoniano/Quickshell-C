import QtQuick

Control {
	id: control
	property bool running: true
	padding: 6
	contentItem: Item {
		id: ring
		implicitWidth: 28
		implicitHeight: 28
		opacity: control.running ? 1 : 0
		Behavior on opacity { NumberAnimation { duration: 250 } }
		NumberAnimation on rotation { running: control.running && control.visible; from: 0; to: 360; duration: 1000; loops: Animation.Infinite }
		Repeater {
			model: 10
			Rectangle {
				readonly property real around: index * Math.PI / 5
				readonly property real reach: Math.min(ring.width, ring.height) / 2
				width: reach / 4
				height: width
				radius: width / 2
				x: ring.width / 2 + (reach - width / 2) * Math.cos(around) - width / 2
				y: ring.height / 2 + (reach - width / 2) * Math.sin(around) - height / 2
				color: control.palette.text
				opacity: index / 10
			}
		}
	}
}
