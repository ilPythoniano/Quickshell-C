import QtQuick
import QtQuick.Controls
import QtQuick.NativeDialogs

NativeDialog {
	id: control
	enum ColorDialogOption { ShowAlphaChannel = 1, NoButtons = 2, DontUseNativeDialog = 4, NoEyeDropperButton = 8 }
	property color selectedColor: "#ffffff"
	property int options: 0
	readonly property bool __alpha: (options & ColorDialog.ShowAlphaChannel) !== 0
	onWanted: on => {
		if (!on) { box.close(); return }
		box.parent = __host()
		if (box.parent) { __fill(); box.open() }
		else { console.warn("ColorDialog: no item to show it in"); Qt.callLater(close) }
	}
	onSelectedColorChanged: __fill()
	property bool __busy: true // the sliders are being moved from here
	Component.onCompleted: __fill()
	function __fill() {
		if (__edit) return
		__busy = true
		let c = selectedColor
		red.value = Math.round(c.r * 255); green.value = Math.round(c.g * 255); blue.value = Math.round(c.b * 255); alpha.value = Math.round(c.a * 255)
		__busy = false
		__text()
	}
	property bool __edit: false
	function __text() {
		let two = n => Math.round(n).toString(16).padStart(2, "0")
		if (!hex.activeFocus || !__edit) hex.text = "#" + (__alpha ? two(alpha.value) : "") + two(red.value) + two(green.value) + two(blue.value)
	}
	function __moved() {
		if (__busy) return
		__edit = true
		selectedColor = Qt.rgba(red.value / 255, green.value / 255, blue.value / 255, __alpha ? alpha.value / 255 : 1)
		__edit = false
		__text()
	}
	function __typed(s) {
		if (new RegExp(__alpha ? "^#([0-9a-f]{3}|[0-9a-f]{6}|[0-9a-f]{8})$" : "^#([0-9a-f]{3}|[0-9a-f]{6})$", "i").test(s)) selectedColor = s
		else __text()
	}
	component Channel: Row {
		property alias label: name.text
		property alias value: slider.value
		spacing: 6
		Label { id: name; width: 16; anchors.verticalCenter: parent.verticalCenter }
		Slider { id: slider; width: 220; from: 0; to: 255; stepSize: 1; onValueChanged: control.__moved() }
		Label { width: 32; text: Math.round(slider.value); anchors.verticalCenter: parent.verticalCenter }
	}
	property Dialog __box: Dialog {
		id: box
		parent: null
		title: control.title
		modal: control.modality !== Qt.NonModal
		anchors.centerIn: parent
		closePolicy: Popup.CloseOnEscape
		padding: 12
		standardButtons: control.options & ColorDialog.NoButtons ? 0 : Dialog.Ok | Dialog.Cancel
		onAccepted: control.accept()
		onRejected: control.close()
		contentItem: Column {
			spacing: 8
			Rectangle { width: parent.width; height: 48; radius: 2; color: control.selectedColor; border.color: "#80808080" }
			TextField { id: hex; objectName: "hex"; width: parent.width; onEditingFinished: control.__typed(text) }
			Channel { id: red; label: "R" }
			Channel { id: green; label: "G" }
			Channel { id: blue; label: "B" }
			Channel { id: alpha; label: "A"; value: 255; visible: control.__alpha }
		}
	}
}
