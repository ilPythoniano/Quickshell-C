import QtQuick
import QtQuick.NativeControls

NativeArea {
	id: control
	property Item background
	property real leftInset: 0
	property real rightInset: 0
	property real topInset: 0
	property real bottomInset: 0
	property string placeholderText
	property color placeholderTextColor: palette.placeholderText
	property bool hoverEnabled: true
	readonly property bool hovered: hoverEnabled && hover.hovered
	property int focusPolicy: Qt.TabFocus
	property int focusReason: Qt.OtherFocusReason
	readonly property real implicitBackgroundWidth: background ? background.implicitWidth : 0
	readonly property real implicitBackgroundHeight: background ? background.implicitHeight : 0
	property Item __part
	property int __free: 0
	readonly property bool __parted: __place(background)
	readonly property bool __fitted: __parted && Ctl.fit(background, leftInset, topInset, width - leftInset - rightInset, height - topInset - bottomInset,
		__free | (leftInset || rightInset ? 1 : 0) | (topInset || bottomInset ? 2 : 0))
	onImplicitWidthChanged: Ctl.keep(control)
	onImplicitHeightChanged: Ctl.keep(control)
	signal pressAndHold(var event)
	signal pressed(var event)
	signal released(var event)
	padding: 6
	leftPadding: padding + 4
	selectByMouse: true
	implicitWidth: Math.max(contentWidth + leftPadding + rightPadding, implicitBackgroundWidth + leftInset + rightInset, placeholder.implicitWidth + leftPadding + rightPadding)
	implicitHeight: Math.max(contentHeight + topPadding + bottomPadding, implicitBackgroundHeight + topInset + bottomInset, placeholder.implicitHeight + topPadding + bottomPadding)
	color: palette.text
	selectionColor: palette.highlight
	selectedTextColor: palette.highlightedText
	activeFocusOnTab: true
	function __place(item) {
		__free = Ctl.loose(item)
		return Ctl.part(control, "__part", item)
	}
	HoverHandler { id: hover; enabled: control.hoverEnabled }
	Text {
		id: placeholder
		x: control.leftPadding
		y: control.topPadding
		width: control.width - control.leftPadding - control.rightPadding
		height: control.height - control.topPadding - control.bottomPadding
		text: control.placeholderText
		font: control.font
		color: control.placeholderTextColor
		horizontalAlignment: control.horizontalAlignment
		verticalAlignment: control.verticalAlignment
		elide: Text.ElideRight
		wrapMode: control.wrapMode
		visible: !control.length && !control.preeditText && (!control.activeFocus || control.horizontalAlignment !== Qt.AlignHCenter)
	}
	background: Rectangle {
		implicitWidth: 120
		implicitHeight: 24
		radius: 2
		color: control.palette.base
		border.color: control.activeFocus ? Qt.darker(control.palette.highlight, 1.25) : Qt.darker(control.palette.window, 1.4)
	}
}
