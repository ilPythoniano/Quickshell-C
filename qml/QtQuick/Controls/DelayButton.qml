import QtQuick
import QtQuick.NativeControls

AbstractButton {
	id: control
	property int delay: 300
	property real progress: 0
	property Transition transition
	signal activated()
	property bool __ready: false
	checkable: true
	padding: 6
	function __next() { Ctl.write(control, "checked", !checked && progress === 1) }
	function __head(to) {
		run.stop()
		if (progress === to) return
		run.duration = delay * (pressed ? 1 - progress : 0.3 * progress)
		run.to = to
		run.start()
	}
	onPressedChanged: __head(pressed || checked ? 1 : 0)
	onCheckedChanged: if (__ready) __head(checked ? 1 : 0)
	onProgressChanged: if (progress === 1) activated()
	Component.onCompleted: {
		__ready = true
		if (checked) __head(1)
	}
	NumberAnimation { id: run; target: control; property: "progress" }
	contentItem: Item {
		implicitWidth: words.implicitWidth
		implicitHeight: words.implicitHeight
		Text {
			id: words
			anchors.fill: parent
			text: control.text
			font: control.font
			color: control.palette.buttonText
			horizontalAlignment: Text.AlignHCenter
			verticalAlignment: Text.AlignVCenter
			elide: Text.ElideRight
		}
		Item { // the part of it that is over the bar
			x: control.mirrored ? parent.width + control.rightPadding - width : -control.leftPadding
			width: control.progress * control.width
			height: parent.height
			clip: true
			visible: control.progress > 0
			Text {
				x: -parent.x
				width: words.width
				height: words.height
				text: control.text
				font: control.font
				color: control.palette.brightText
				horizontalAlignment: Text.AlignHCenter
				verticalAlignment: Text.AlignVCenter
				elide: Text.ElideRight
			}
		}
	}
	background: FusionPanel {
		id: panel
		control: control
		implicitWidth: 80
		implicitHeight: 24
		Rectangle {
			x: control.mirrored ? parent.width - width : 0
			width: control.progress * parent.width
			height: parent.height
			radius: 2
			border.color: Qt.darker(control.palette.highlight, 1.4)
			gradient: Gradient {
				GradientStop { position: 0; color: Qt.lighter(control.palette.highlight, 1.2) }
				GradientStop { position: 1; color: control.palette.highlight }
			}
		}
	}
}
