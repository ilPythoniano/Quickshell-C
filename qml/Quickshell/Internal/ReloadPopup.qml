import QtQuick
import Quickshell
import Quickshell.Internal

// Shown by the program after a reload. It closes by destroying itself.
PanelWindow {
	id: root
	property bool failed: false
	property string errorString: ""
	readonly property color accent: failed ? "#e06c75" : "#7aa2f7"
	readonly property int pad: 12
	readonly property int maxWidth: Math.max(200, Math.min(900, (screen ? screen.width : 900) - 2 * margins.left))
	readonly property int maxError: Math.max(60, (screen ? screen.height : 600) - 2 * margins.top - 185)

	function close() {
		life.stop();
		fade.start();
	}

	anchors { left: true; top: true }
	margins { left: 25; top: 25 }
	color: "transparent"
	implicitWidth: Math.min(maxWidth, Math.ceil(Math.max(title.implicitWidth + (failed ? copy.width + 20 : 0), failed ? error.implicitWidth + 16 : 0, hint.implicitWidth, off.implicitWidth)) + 2 * pad)
	implicitHeight: Math.ceil(body.implicitHeight) + 2 * pad + bar.height

	component Label: Text {
		color: "#e6e9f5"
		textFormat: Text.PlainText
	}

	Rectangle {
		id: panel
		anchors.fill: parent
		radius: 8
		color: "#1e2030"
		border { width: 1; color: root.accent }

		HoverHandler { id: hover }
		MouseArea {
			anchors.fill: parent
			onClicked: root.close()
		}

		Column {
			id: body
			x: root.pad
			y: root.pad
			width: parent.width - 2 * root.pad
			spacing: 8

			Item {
				width: parent.width
				implicitHeight: Math.max(title.implicitHeight, copy.height)
				Label {
					id: title
					anchors.verticalCenter: parent.verticalCenter
					text: root.failed ? "Reload failed" : "Reloaded"
					font { pixelSize: 18; bold: true }
				}
				Rectangle {
					id: copy
					visible: root.failed
					anchors { right: parent.right; verticalCenter: parent.verticalCenter }
					width: copyText.implicitWidth + 16
					height: copyText.implicitHeight + 8
					radius: 5
					color: copyArea.pressed ? "#51576d" : copyArea.containsMouse ? "#414559" : "#303446"
					Label { id: copyText; anchors.centerIn: parent; text: "Copy" }
					MouseArea {
						id: copyArea
						anchors.fill: parent
						hoverEnabled: true
						onClicked: {
							Quickshell.clipboardText = root.errorString;
							copyTip.flash();
						}
					}
				}
			}

			Rectangle {
				visible: root.failed
				width: parent.width
				implicitHeight: view.height + 16
				radius: 5
				color: "#14151f"
				clip: true
				Flickable {
					id: view
					x: 8
					y: 8
					width: parent.width - 16
					readonly property real line: error.height / Math.max(1, error.lineCount)
					height: error.height <= root.maxError ? error.height : Math.floor(root.maxError / line) * line // whole lines only
					contentHeight: error.height
					interactive: contentHeight > height
					clip: true
					MouseArea { // the Flickable keeps presses from the one below
						width: view.width
						height: error.height
						onClicked: root.close()
					}
					Label {
						id: error
						width: view.width
						text: root.errorString
						font { family: "monospace"; pixelSize: 13 }
						wrapMode: Text.WrapAtWordBoundaryOrAnywhere
					}
				}
			}

			Label {
				visible: root.failed && view.interactive
				color: "#a5adce"
				text: "Scroll to read the rest"
			}
			Label {
				id: hint
				width: parent.width
				wrapMode: Text.WrapAtWordBoundaryOrAnywhere
				text: `Log: qs log -i ${Quickshell.instanceId}`
			}
			Label {
				id: off
				width: parent.width
				wrapMode: Text.WrapAtWordBoundaryOrAnywhere
				color: "#a5adce"
				text: "To disable this popup, set QS_NO_RELOAD_POPUP=1"
			}
		}

		Rectangle {
			id: bar
			property real left: 1
			x: panel.radius
			anchors { bottom: parent.bottom; bottomMargin: 3 }
			width: (parent.width - 2 * panel.radius) * left
			height: 3
			radius: 1.5
			color: root.accent
		}
	}

	NumberAnimation {
		id: life
		target: bar
		property: "left"
		from: 1
		to: 0
		duration: root.failed ? 10000 : 2500
		running: true
		paused: running && hover.hovered
		onFinished: fade.start()
	}
	NumberAnimation {
		id: fade
		target: panel
		property: "opacity"
		to: 0
		duration: 200
		onFinished: root.destroy()
	}

	Tooltip {
		id: copyTip
		target: copy
		show: copyArea.containsMouse
		text: "Copy the error"
		actionText: "Copied"
	}
}
