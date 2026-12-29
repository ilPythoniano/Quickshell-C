import QtQuick
import QtQuick.NativeControls

Control {
	id: control
	__scope: true
	default property alias contentData: flick.flickableData
	readonly property var contentChildren: flick.contentItem.children
	property Item __flickable: contentItem && contentItem.contentY !== undefined ? contentItem : null
	readonly property Item __only: flick.contentItem.children.length === 1 ? flick.contentItem.children[0] : null
	property real contentWidth: __flickable && __flickable !== flick ? __flickable.contentWidth : __only ? __only.implicitWidth : 0
	property real contentHeight: __flickable && __flickable !== flick ? __flickable.contentHeight : __only ? __only.implicitHeight : 0
	readonly property real effectiveScrollBarWidth: __extent(ScrollBar.vertical, "width")
	readonly property real effectiveScrollBarHeight: __extent(ScrollBar.horizontal, "height")
	implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, contentWidth + leftPadding + rightPadding)
	implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, contentHeight + topPadding + bottomPadding)
	function __extent(bar, side) { return bar && bar.visible && bar.policy !== undefined ? bar[side] : 0 }
	readonly property bool __taken: { // a Flickable among the children takes the place of ours
		for (let k of flick.contentItem.children)
			if (k.contentY !== undefined && k.contentX !== undefined && k.flick) { control.contentItem = k; break }
		return true
	}
	readonly property bool __wired: {
		let f = __flickable, v = control.ScrollBar.vertical, h = control.ScrollBar.horizontal
		if (v) v.__flick = f
		if (h) h.__flick = f
		return !!f
	}
	readonly property bool __text: __only && __only.wrapMode !== undefined && __only.cursorRectangle !== undefined
	readonly property bool __filled: { // a TextArea covers the whole view
		if (!__text) return false
		Ctl.write(__only, "width", __only.wrapMode === Text.NoWrap ? Math.max(availableWidth, __only.implicitWidth) : availableWidth)
		Ctl.write(__only, "height", Math.max(availableHeight, __only.implicitHeight))
		return true
	}
	Connections {
		target: control.__text ? control.__only : null
		function onCursorRectangleChanged() {
			let r = control.__only.cursorRectangle
			flick.contentX = Math.max(Math.min(flick.contentX, r.x), r.x + r.width - flick.width)
			flick.contentY = Math.max(Math.min(flick.contentY, r.y), r.y + r.height - flick.height)
		}
	}
	contentItem: Flickable {
		id: flick
		clip: true
		contentWidth: control.__text ? control.__only.width : control.contentWidth
		contentHeight: control.__text ? control.__only.height : control.contentHeight
	}
	ScrollBar.vertical: ScrollBar {
		parent: control
		x: control.mirrored ? 0 : control.width - width
		y: control.topPadding
		height: control.availableHeight
	}
	ScrollBar.horizontal: ScrollBar {
		parent: control
		x: control.leftPadding
		y: control.height - height
		width: control.availableWidth
	}
}
