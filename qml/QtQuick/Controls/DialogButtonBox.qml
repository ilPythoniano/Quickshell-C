import QtQuick
import QtQuick.NativeControls

Container {
	id: control
	enum Position { Header, Footer }
	enum StandardButton { NoButton = 0, Ok = 0x400, Save = 0x800, SaveAll = 0x1000, Open = 0x2000, Yes = 0x4000, YesToAll = 0x8000, No = 0x10000, NoToAll = 0x20000, Abort = 0x40000, Retry = 0x80000, Ignore = 0x100000, Close = 0x200000, Cancel = 0x400000, Discard = 0x800000, Help = 0x1000000, Apply = 0x2000000, Reset = 0x4000000, RestoreDefaults = 0x8000000 }
	enum ButtonRole { InvalidRole = -1, AcceptRole, RejectRole, DestructiveRole, ActionRole, HelpRole, YesRole, NoRole, ResetRole, ApplyRole }
	enum ButtonLayout { WinLayout, MacLayout, KdeLayout, GnomeLayout, MacModelessLayout, AndroidLayout }
	property int position: DialogButtonBox.Footer
	property int standardButtons: 0
	property int alignment: Qt.AlignRight
	property int buttonLayout: DialogButtonBox.WinLayout
	property Component delegate: Component { Button {} }
	property var __dialog: null
	property var __made: ({}) // standard button -> its Button
	property bool __up: false
	signal accepted()
	signal rejected()
	signal applied()
	signal reset()
	signal discarded()
	signal helpRequested()
	signal clicked(Item button)
	spacing: 6
	padding: 6
	readonly property var __table: [ // flag, text, role
		[0x400, "OK", 0], [0x800, "Save", 0], [0x1000, "Save All", 0], [0x2000, "Open", 0], [0x4000, "Yes", 5], [0x8000, "Yes to All", 5], [0x10000, "No", 6], [0x20000, "No to All", 6],
		[0x40000, "Abort", 1], [0x80000, "Retry", 0], [0x100000, "Ignore", 0], [0x200000, "Close", 1], [0x400000, "Cancel", 1], [0x800000, "Discard", 2], [0x1000000, "Help", 4], [0x2000000, "Apply", 8], [0x4000000, "Reset", 7], [0x8000000, "Restore Defaults", 7]]
	readonly property var __orders: [[7, 5, 0, 2, 6, 3, 1, 8, 4], [4, 7, 8, 3, 2, 6, 1, 0, 5], [4, 7, 5, 6, 3, 0, 8, 2, 1], [4, 7, 8, 3, 2, 6, 1, 0, 5], [7, 4, 8, 3, 2, 6, 1, 0, 5], [6, 7, 8, 3, 2, 1, 5, 0, 4]]
	function standardButton(which) { return __made[which] || null }
	onStandardButtonsChanged: __make()
	Component.onCompleted: { __up = true; __make() }
	function __make() {
		if (!__up) return
		for (let r of __table) {
			let want = (standardButtons & r[0]) !== 0, b = __made[r[0]]
			if (want && !b) {
				b = delegate.createObject(__view.contentItem, { text: r[1] })
				b.DialogButtonBox.__set("buttonRole", r[2])
				__made[r[0]] = b
			} else if (!want && b) {
				delete __made[r[0]]
				removeItem(b)
			}
		}
	}
	property var __heard: new WeakSet()
	onContentChildrenChanged: __hear()
	function __hear() {
		for (let k of contentChildren) {
			if (__heard.has(k)) continue
			__heard.add(k)
			k.DialogButtonBox.__set("buttonBox", control)
			if (k.click) k.clicked.connect(() => __hit(k))
		}
	}
	function __hit(k) {
		clicked(k)
		let r = k.DialogButtonBox.buttonRole, d = __dialog
		if (r === 0 || r === 5) { accepted(); if (d) d.accept() }
		else if (r === 1 || r === 6) { rejected(); if (d) d.reject() }
		else if (r === 8) { applied(); if (d) d.applied() }
		else if (r === 7) { reset(); if (d) d.reset() }
		else if (r === 2) { discarded(); if (d) { d.discarded(); d.close() } }
		else if (r === 4) { helpRequested(); if (d) d.helpRequested() }
	}
	readonly property real __sum: {
		let w = 0, widest = 0
		for (let k of contentChildren) { w += k.implicitWidth; widest = Math.max(widest, k.implicitWidth) }
		return (alignment & 0xf ? w : widest * count) + Math.max(0, count - 1) * spacing
	}
	implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, __sum + leftPadding + rightPadding)
	implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, contentChildren.reduce((h, k) => Math.max(h, k.implicitHeight), 0) + topPadding + bottomPadding)
	readonly property real __share: alignment & 0xf && availableWidth > 0 ? Math.min(1, __sum / availableWidth) : 1
	__fw: __share
	__fx: alignment & Qt.AlignRight ? 1 - __share : alignment & Qt.AlignHCenter ? (1 - __share) / 2 : 0
	readonly property bool __laid: {
		let order = __orders[buttonLayout] || __orders[0], x = 0, room = __share * availableWidth, h = availableHeight
		let l = contentChildren.map((k, i) => ({ k: k, i: i, r: order.indexOf(k.DialogButtonBox.buttonRole) }))
		l.sort((a, b) => a.r - b.r || a.i - b.i)
		for (let e of l) {
			let w = alignment & 0xf ? e.k.implicitWidth : (room - (count - 1) * spacing) / count
			Ctl.lay(e.k, x, 0, w, h, __free(e.k))
			x += w + spacing
		}
		return true
	}
	background: Rectangle {
		implicitHeight: 34
		color: control.palette.window
		radius: 2
	}
}
