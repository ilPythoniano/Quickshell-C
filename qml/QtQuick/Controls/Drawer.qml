import QtQuick
import QtQuick.NativeControls

Popup {
	id: control
	property int edge: Qt.LeftEdge
	property real position: 0
	property real dragMargin: 10
	property bool interactive: true
	readonly property bool __across: edge === Qt.LeftEdge || edge === Qt.RightEdge
	property bool __entering: false // from the moment it shows until it is open
	modal: true
	focus: true
	closePolicy: Popup.CloseOnEscape | Popup.CloseOnReleaseOutside
	padding: 0
	leftPadding: edge === Qt.RightEdge ? 1 : 0
	rightPadding: edge === Qt.LeftEdge ? 1 : 0
	topPadding: edge === Qt.BottomEdge ? 1 : 0
	bottomPadding: edge === Qt.TopEdge ? 1 : 0
	enter: Transition { SmoothedAnimation { velocity: 5 } }
	exit: Transition { SmoothedAnimation { velocity: 5 } }
	background: Rectangle {
		color: control.palette.window
		Rectangle {
			x: control.edge === Qt.LeftEdge ? parent.width - 1 : 0
			y: control.edge === Qt.TopEdge ? parent.height - 1 : 0
			width: control.__across ? 1 : parent.width
			height: control.__across ? parent.height : 1
			color: control.palette.mid
		}
		Rectangle {
			x: control.edge === Qt.LeftEdge ? parent.width : 0
			y: control.edge === Qt.TopEdge ? parent.height : 0
			width: control.__across ? 1 : parent.width
			height: control.__across ? parent.height : 1
			color: control.palette.shadow
			opacity: 0.2
		}
	}
	__shade: position
	function __free(axis) { return axis !== (__across ? "x" : "y") } // along the other axis it moves by its position
	function __put() {
		if (!visible) return
		let far = edge === Qt.RightEdge ? __layer.width : __layer.height
		let at = edge === Qt.LeftEdge || edge === Qt.TopEdge ? (position - 1) * (__across ? width : height) : far - position * (__across ? width : height)
		if (__across) x = at
		else y = at
	}
	onPositionChanged: {
		let p = Math.max(0, Math.min(1, position))
		if (p !== position) position = p
		else __put()
	}
	onVisibleChanged: __put()
	onWidthChanged: __put()
	onHeightChanged: __put()
	onEdgeChanged: __put()
	Connections { target: control.__layer; function onWidthChanged() { control.__put() } function onHeightChanged() { control.__put() } }
	function __aim(list, to) { // what names no property of its own moves the position
		for (let a of list || []) {
			if (a.animations !== undefined) __aim(a.animations, to)
			else if (a.to !== undefined && (!a.property && !a.properties || a.property === "position") && (!a.target || a.target.dragMargin !== undefined)) {
				a.target = control
				a.property = "position"
				a.to = to
			}
		}
	}
	function __animate(on) {
		let t = on ? enter : exit
		__entering = on
		if (t) __aim(t.animations, on ? 1 : 0)
		__run(t, __inner)
	}
	function __landed() {
		__entering = false
		if (__on ? enter : exit) position = __on ? 1 : 0 // without a transition it stays where it is
	}
	function __dismissed() { if (interactive) close() }
	// ---- dragging: a press near the edge, or on the open drawer and what it dims
	property bool __armed: false
	property bool __held: false
	property point __from
	property real __since: 0
	property real __slip: 0 // between the pointer and the drawer's own edge
	function __at(p) { // the position that puts the drawer's edge there
		if (edge === Qt.LeftEdge) return p.x / width
		if (edge === Qt.TopEdge) return p.y / height
		return edge === Qt.RightEdge ? (__watch.width - p.x) / width : (__watch.height - p.y) / height
	}
	function __within(p) {
		let q = __inner.mapFromItem(__watch, p.x, p.y)
		return q.x >= 0 && q.y >= 0 && q.x < width && q.y < height
	}
	function __covered() { // by something modal other than the drawer itself
		let over = !visible
		for (let k of __watch.parent.children) {
			if (k === __layer) over = true
			else if (over && k.visible && k.__modal) return true
		}
		return false
	}
	function __take(k) { // whoever has the press loses it
		for (let c of k.children) if (c !== __watch && c.visible) __take(c)
		if (k.pressed !== true || !k.enabled) return
		Ctl.write(k, "enabled", false)
		Ctl.write(k, "enabled", true)
	}
	function __press(p) {
		let size = __across ? width : height
		__held = false
		__from = p
		__since = Date.now()
		if (visible) __armed = opened && (modal || __within(p))
		else __armed = dragMargin > 0 && __at(p) * size <= dragMargin
		__armed = __armed && interactive && size > 0 && !__covered()
	}
	function __move(p) {
		if (!__armed) return
		if (!__held) {
			let dx = Math.abs(p.x - __from.x) > 20, dy = Math.abs(p.y - __from.y) > 20
			if (dx === dy || dx !== __across) return
			if (visible && position === 1 && !__within(p) && Math.abs(__at(p) - 1) * (__across ? width : height) >= dragMargin) return
			if (!visible) {
				__on = __entering = true
				position = 0
				__appear()
			}
			__held = true
			__take(__watch.parent)
			__slip = __at(p) - position
			if (__slip > 0 && position > 0 && !__within(p)) __slip = 0
		}
		if (position === 1 && !__within(p)) __slip = 0
		position = Math.max(0, Math.min(1, __at(p) - __slip))
	}
	function __release(p) {
		let held = __held
		__armed = __held = false
		if (!held) { // a modeless one does not get the releases outside
			if (visible && opened && !modal && !__within(__from) && __outside(p, false)) __dismissed()
			return
		}
		let way = (__at(p) - __at(__from)) * (__across ? width : height)
		let speed = way * 1000 / Math.max(1, Date.now() - __since)
		if (position > 0.7 || speed > 300 || position >= 0.3 && speed >= -300 && way > 0) {
			if (!__entering) aboutToShow()
			__opened(false)
			__animate(true)
		} else __go(false)
	}
	property Item __watch: Item {
		id: watch
		readonly property Item __top: { let i = control.parent; while (i && i.parent) i = i.parent; return i }
		property bool __drawer: true
		parent: __top
		onParentChanged: Ctl.sentinel(parent)
		z: 1000002
		width: parent ? parent.width : 0
		height: parent ? parent.height : 0
		PointHandler {
			acceptedButtons: Qt.LeftButton
			onActiveChanged: active ? control.__press(Qt.point(point.position.x, point.position.y)) : control.__release(Qt.point(point.position.x, point.position.y))
			onPointChanged: control.__move(Qt.point(point.position.x, point.position.y))
		}
	}
}
