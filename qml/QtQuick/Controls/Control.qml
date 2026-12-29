import QtQuick
import QtQuick.NativeControls

NativeControl {
	id: control
	readonly property real __cw: contentItem ? contentItem.implicitWidth : 0
	readonly property real __ch: contentItem ? contentItem.implicitHeight : 0
	property bool hoverEnabled: true
	property bool wheelEnabled: false
	property bool mirrored: false
	readonly property bool hovered: hoverEnabled && hover.hovered
	property bool visualFocus: false
	implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, __cw + leftPadding + rightPadding)
	implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, __ch + topPadding + bottomPadding)
	HoverHandler { id: hover; enabled: control.hoverEnabled }
}
