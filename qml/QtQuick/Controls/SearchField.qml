import QtQuick
import QtQuick.NativeControls

Control {
	id: control
	__scope: true
	property string text
	property string placeholderText
	property bool live: true
	property bool selectTextByMouse: true
	property SpinButton searchIndicator: SpinButton { pressed: area.side < 0; hovered: area.containsMouse && control.__side(area.mouseX, area.mouseY) < 0 }
	property SpinButton clearIndicator: SpinButton { pressed: area.side > 0; hovered: area.containsMouse && control.__side(area.mouseX, area.mouseY) > 0 }
	readonly property string selectedText: contentItem ? contentItem.selectedText : ""
	readonly property int selectionStart: contentItem ? contentItem.selectionStart : 0
	readonly property int selectionEnd: contentItem ? contentItem.selectionEnd : 0
	property alias cursorPosition: field.cursorPosition
	property Item __searchPart
	property Item __clearPart
	readonly property bool __parted: Ctl.part(control, "__searchPart", searchIndicator.indicator) | Ctl.part(control, "__clearPart", clearIndicator.indicator)
	readonly property real __before: searchIndicator.indicator && searchIndicator.indicator.visible ? searchIndicator.indicator.width : 0
	readonly property real __after: clearIndicator.indicator && text ? clearIndicator.indicator.width : 0
	signal accepted()
	signal searchTriggered()
	signal textEdited()
	signal searchButtonPressed()
	signal clearButtonPressed()
	focusPolicy: Qt.StrongFocus
	activeFocusOnTab: true
	leftPadding: mirrored ? __after : __before
	rightPadding: mirrored ? __before : __after
	function selectAll() { contentItem.selectAll() }
	function deselect() { contentItem.deselect() }
	function selectWord() { contentItem.selectWord() }
	function select(a, b) { contentItem.select(a, b) }
	function __type(t) { // by the user
		if (t === text) return
		Ctl.write(control, "text", t)
		textEdited()
		if (live) searchTriggered()
	}
	function __side(x, y) {
		for (let s of [1, -1]) {
			let i = (s > 0 ? clearIndicator : searchIndicator).indicator
			if (i && i.visible && x >= i.x && y >= i.y && x < i.x + i.width && y < i.y + i.height) return s
		}
		return 0
	}
	onTextChanged: if (contentItem && contentItem.text !== text) contentItem.text = text
	onActiveFocusChanged: if (activeFocus && contentItem && !contentItem.activeFocus) contentItem.forceActiveFocus()
	contentItem: TextField {
		id: field
		z: 2
		text: control.text
		placeholderText: control.placeholderText
		font: control.font
		padding: 4
		selectByMouse: control.selectTextByMouse
		verticalAlignment: Text.AlignVCenter
		background: null
		onTextChanged: control.__type(text)
		onAccepted: { control.accepted(); control.searchTriggered() }
	}
	MouseArea {
		id: area
		property int side: 0
		z: 3
		anchors.fill: parent
		hoverEnabled: true
		cursorShape: control.__side(mouseX, mouseY) ? Qt.ArrowCursor : Qt.IBeamCursor
		onPressed: m => {
			side = control.__side(m.x, m.y)
			if (!side) { m.accepted = false; return }
			if (side < 0) { if (!control.live) control.searchButtonPressed(); return }
			Ctl.write(control, "text", "")
			control.clearButtonPressed()
		}
		onReleased: side = 0
		onCanceled: side = 0
	}
	component Mark: Item {
		y: 1
		height: control.height - 2
		implicitWidth: 22
		implicitHeight: 20
	}
	searchIndicator.indicator: Mark {
		x: control.mirrored ? control.width - width - 1 : 1
		Rectangle { x: 6; y: parent.height / 2 - 5; width: 8; height: 8; radius: 4; color: "transparent"; border.color: control.palette.text }
		Rectangle { x: 12; y: parent.height / 2 + 3; width: 5; height: 1.5; rotation: 45; color: control.palette.text }
	}
	clearIndicator.indicator: Mark {
		x: control.mirrored ? 1 : control.width - width - 1
		visible: control.text.length > 0
		Rectangle { anchors.centerIn: parent; width: 10; height: 1.5; rotation: 45; color: control.palette.text }
		Rectangle { anchors.centerIn: parent; width: 10; height: 1.5; rotation: -45; color: control.palette.text }
	}
	background: Rectangle {
		implicitWidth: 120
		implicitHeight: 24
		radius: 2
		color: control.palette.base
		border.color: control.activeFocus ? Qt.darker(control.palette.highlight, 1.25) : Qt.darker(control.palette.window, 1.4)
	}
}
