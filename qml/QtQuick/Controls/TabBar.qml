import QtQuick
import QtQuick.NativeControls

Container {
	id: control
	enum Position { Header, Footer }
	property int position: TabBar.Header
	property real contentWidth: { let s = Math.max(0, count - 1) * spacing; for (let k of contentChildren) s += __own(k, 1) ? k.width : k.implicitWidth; return s }
	property real contentHeight: { let m = 0; for (let k of contentChildren) m = Math.max(m, k.implicitHeight); return m }
	spacing: -1
	implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, contentWidth + leftPadding + rightPadding)
	implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, contentHeight + topPadding + bottomPadding)
	function __own(k, side) { return !(__free(k) & side) }
	readonly property real __placed: { // the tabs without a width share what is left
		let l = contentChildren, room = availableWidth - Math.max(0, l.length - 1) * spacing, free = 0, x = 0
		for (let k of l) if (__own(k, 1)) room -= k.width; else free++
		let w = Math.max(0, room / Math.max(1, free))
		l.forEach((k, i) => {
			let own = __own(k, 1)
			Ctl.lay(k, x, __own(k, 2) ? (availableHeight - k.height) / 2 : 0, w, availableHeight, __free(k))
			x += (own ? k.width : w) + spacing
			k.TabBar.__set("index", i)
			k.TabBar.__set("tabBar", control)
			k.TabBar.__set("position", position)
		})
		return Math.max(0, x - spacing)
	}
	readonly property int __checked: contentChildren.findIndex(b => b.checked === true)
	on__CheckedChanged: if (__checked >= 0) setCurrentIndex(__checked)
	onCurrentItemChanged: {
		if (!currentItem) return
		if (currentItem.checked === false) currentItem.checked = true
		let x = currentItem.x, v = __view
		if (v.contentWidth > v.width) v.contentX = Math.max(0, Math.min(v.contentWidth - v.width, Math.max(Math.min(v.contentX, x), x + currentItem.width - v.width)))
	}
	Binding { target: control.__view; property: "contentWidth"; value: control.__placed }
	Binding { target: control.__view; property: "interactive"; value: control.__placed > control.availableWidth + 0.5 }
	background: Item {
		implicitHeight: 21
		Rectangle {
			width: parent.width
			height: 1
			y: control.position === TabBar.Header ? parent.height - 1 : 0
			color: Qt.darker(control.palette.window, 1.4)
		}
	}
}
