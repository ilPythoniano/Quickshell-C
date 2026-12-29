import QtQuick

Item { // an icon, a text or both in the middle
	id: label
	property Item control
	property string text: control.text
	property font font: control.font
	property color color: control.palette.buttonText
	property real spacing: control.spacing
	property bool leading: false // at the start, not in the middle
	property real padLeft: 0
	property real padRight: 0
	readonly property real room: Math.max(0, width - padLeft - padRight)
	readonly property int display: control.display
	readonly property bool pictured: control.icon.file !== "" && display !== AbstractButton.TextOnly
	readonly property bool written: text !== "" && display !== AbstractButton.IconOnly
	readonly property bool under: display === AbstractButton.TextUnderIcon
	readonly property real iconW: pictured ? control.icon.width : 0
	readonly property real iconH: pictured ? control.icon.height : 0
	readonly property real textW: written ? words.implicitWidth : 0
	readonly property real textH: written ? words.implicitHeight : 0
	readonly property real gap: pictured && written ? spacing : 0
	readonly property real shownW: Math.min(textW, Math.max(0, under ? room : room - iconW - gap))
	readonly property real left: leading && !under && pictured + written ? (control.mirrored ? padRight : padLeft) : (control.mirrored ? padRight : padLeft) + (room - (under ? 0 : iconW + gap + shownW)) / 2
	readonly property real top: (height - (under ? iconH + gap + textH : 0)) / 2
	implicitWidth: (under ? Math.max(iconW, textW) : iconW + gap + textW) + padLeft + padRight
	implicitHeight: under ? iconH + gap + textH : Math.max(iconH, textH)
	Image {
		x: label.under ? label.padLeft + (label.room - width) / 2 : label.control.mirrored ? label.width - label.left - width : label.left
		y: label.under ? label.top : (label.height - height) / 2
		width: label.iconW
		height: label.iconH
		visible: label.pictured
		source: label.pictured ? label.control.icon.file : ""
		sourceSize: Qt.size(width, height)
		fillMode: Image.PreserveAspectFit
	}
	Text {
		id: words
		x: label.under ? label.padLeft + (label.room - width) / 2 : label.control.mirrored ? label.width - label.left - label.iconW - label.gap - width : label.left + label.iconW + label.gap
		y: label.under ? label.top + label.iconH + label.gap : (label.height - height) / 2
		width: label.shownW
		visible: label.written
		text: label.text.replace(/&(.)/g, "$1") // the mark of a mnemonic
		font: label.font
		color: label.color
		elide: Text.ElideRight
	}
}
