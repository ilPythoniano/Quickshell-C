import QtQuick

ItemDelegate {
	id: control
	enum Side { Right = -1, Left = 1 }
	property SwipeGroup swipe: SwipeGroup { __control: control }
	function __move() {
		let off = swipe.position * swipe.__reach()
		if (contentItem) contentItem.x = leftPadding + off
		if (background) {
			background.x = leftInset + off
			background.width = width - leftInset - rightInset
		}
		__moved = true
	}
	property bool __moved: false
	readonly property bool __open: swipe.complete
	on__OpenChanged: for (let k of children) if (k.pressedButtons !== undefined) k.enabled = !__open // an open one is not clicked, what it uncovers is
	onWidthChanged: if (__moved) __move()
	background: Rectangle {
		implicitWidth: 100
		implicitHeight: 20
		color: control.down ? Qt.darker(control.palette.button, 1.1) : control.highlighted ? control.palette.highlight : control.palette.base
	}
	DragHandler {
		property real start: 0
		target: null
		yAxis.enabled: false
		enabled: control.swipe.enabled && !!(control.swipe.left || control.swipe.right || control.swipe.behind)
		onActiveChanged: {
			let s = control.swipe
			if (active) { s.__run.stop(); start = s.position; return }
			let side = Math.abs(s.position) > 0.5 ? Math.sign(s.position) : 0
			if (s.position === side) s.__settle()
			else s.__go(side)
		}
		onTranslationChanged: {
			if (!active) return
			let s = control.swipe, way = start || translation.x
			if (!way || !s.__has(way)) return
			if (!s.position) s.position = Math.sign(way) * 1e-6 // the item is there to be measured
			let p = start + translation.x / (s.__reach() || control.width)
			s.position = way > 0 ? Math.max(0, Math.min(1, p)) : Math.min(0, Math.max(-1, p))
		}
	}
}
