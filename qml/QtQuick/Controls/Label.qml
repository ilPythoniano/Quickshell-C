import QtQuick
import QtQuick.NativeControls

NativeLabel {
	id: control
	property Item background
	property real leftInset: 0
	property real rightInset: 0
	property real topInset: 0
	property real bottomInset: 0
	readonly property real implicitBackgroundWidth: background ? background.implicitWidth : 0
	readonly property real implicitBackgroundHeight: background ? background.implicitHeight : 0
	property Item __part
	property int __free: 0
	readonly property bool __parted: __place(background)
	readonly property bool __fitted: __parted && Ctl.fit(background, leftInset, topInset, width - leftInset - rightInset, height - topInset - bottomInset,
		__free | (leftInset || rightInset ? 1 : 0) | (topInset || bottomInset ? 2 : 0))
	color: palette.windowText
	linkColor: palette.link
	function __place(item) {
		__free = Ctl.loose(item)
		return Ctl.part(control, "__part", item)
	}
}
