import QtQuick
import QtQml.Models
import QtQuick.NativeControls

Popup {
	id: control
	property string title
	property ButtonIcon icon: ButtonIcon {}
	property bool cascade: true
	property real overlap: 2
	property int currentIndex: -1
	property Component delegate: Component { MenuItem {} }
	default property alias __given: given.items
	property NativeList __holder: NativeList { id: given }
	readonly property ObjectModel contentModel: ObjectModel {}
	readonly property int count: contentModel.count
	readonly property var contentChildren: { let r = []; for (let i = 0; i < count; i++) r.push(contentModel.get(i)); return r }
	property var __outer: null // the menu this is a submenu of
	property var __sub: null   // the submenu that is open
	property var __bar: null   // the MenuBar it hangs from
	margins: 0
	padding: 1
	focus: true
	Component.onCompleted: {
		__attach(watch, parent)
		for (let g of __given) {
			if (g.itemAt === undefined || g.delegate === undefined || g.__outer !== undefined) { __add(count, g); continue }
			__makers = __makers.concat([{ from: g, at: count, made: [] }])
			__follow()
		}
	}
	property Item __watch: Item { // knows where the pointer is
		id: watch
		width: parent ? parent.width : 0
		height: parent ? parent.height : 0
		HoverHandler { id: spot; property bool known: false; onHoveredChanged: known = true }
	}
	property var __makers: [] // the Repeaters
	readonly property string __made: __makers.map(m => m.from.count).join()
	on__MadeChanged: __follow()
	function __follow() {
		for (let m of __makers) {
			let now = []
			for (let i = 0; i < m.from.count; i++) if (m.from.itemAt(i)) now.push(m.from.itemAt(i))
			for (let k of m.made) if (!now.includes(k)) takeItem(__indexOf(k))
			now.forEach((k, i) => { if (!m.made.includes(k)) insertItem(m.at + i, k) })
			m.made = now
		}
	}
	property Timer __wait: Timer { id: wait; interval: 225; onTriggered: control.__enter(false) }
	function __indexOf(k) {
		for (let i = 0; i < count; i++) if (contentModel.get(i) === k) return i
		return -1
	}
	function __add(at, g) {
		if (!g) return
		if (g.__users !== undefined) insertAction(at, g)
		else if (g.__outer !== undefined) insertMenu(at, g)
		else if (g.implicitWidth !== undefined && g.mapToItem) insertItem(at, g)
	}
	function itemAt(i) { return i >= 0 && i < count ? contentModel.get(i) : null }
	function actionAt(i) { let k = itemAt(i); return k && k.action || null }
	function menuAt(i) { let k = itemAt(i); return k && k.subMenu || null }
	function insertItem(at, k) {
		if (!k) return
		if (__indexOf(k) >= 0) return moveItem(__indexOf(k), at)
		if (Ctl.lay(k) & 1) k.width = Qt.binding(() => __inner.availableWidth)
		if (k.menu !== undefined) k.menu = control
		contentModel.insert(Math.max(0, Math.min(count, at)), k)
	}
	function addItem(k) { insertItem(count, k) }
	function moveItem(from, to) { contentModel.move(from, to, 1) }
	function takeItem(i) {
		let k = itemAt(i)
		if (!k) return null
		if (currentIndex >= i) currentIndex = currentIndex === i ? -1 : currentIndex - 1
		contentModel.remove(i, 1)
		k.parent = null
		if (k.menu !== undefined) k.menu = null
		return k
	}
	function removeItem(k) {
		k = takeItem(typeof k === "number" ? k : __indexOf(k))
		if (k) Ctl.drop(k)
	}
	function insertAction(at, a) {
		let k = delegate.createObject(__layer)
		k.action = a
		insertItem(at, k)
	}
	function addAction(a) { insertAction(count, a) }
	function __holding(what, x) { for (let i = 0; i < count; i++) if (itemAt(i)[what] === x) return i; return -1 }
	function takeAction(i) { let a = actionAt(i); if (a) removeItem(i); return a }
	function removeAction(a) { removeItem(__holding("action", a)) }
	function insertMenu(at, m) {
		let k = delegate.createObject(__layer)
		k.subMenu = m
		k.text = Qt.binding(() => m.title)
		k.enabled = Qt.binding(() => m.enabled)
		k.icon.name = Qt.binding(() => m.icon.name)
		k.icon.source = Qt.binding(() => m.icon.source)
		m.__outer = control
		m.parent = k
		m.closePolicy = Popup.CloseOnEscape
		insertItem(at, k)
	}
	function addMenu(m) { insertMenu(count, m) }
	function takeMenu(i) {
		let m = menuAt(i)
		if (!m) return null
		m.close()
		m.__outer = null
		removeItem(i)
		return m
	}
	function removeMenu(m) { takeMenu(__holding("subMenu", m)) }
	function dismiss() { for (let m = control; m; m = m.__outer) m.close() }
	function popup(...a) {
		let item = null, at = null
		if (a[0] && a[0].mapToItem && __indexOf(a[0]) < 0) parent = a.shift()
		if (typeof a[0] === "number") at = { x: a.shift(), y: a.shift() }
		else if (a[0] && !a[0].mapToItem && a[0].x !== undefined) at = a.shift()
		if (a[0] && a[0].mapToItem) item = a[0]
		if (!parent) return
		if (!at) { // at the pointer
			let s = spot.known ? spot.point.scenePosition : { x: watch.width / 2, y: watch.height / 2 }
			at = { x: s.x - __origin(parent, "x"), y: s.y - __origin(parent, "y") }
		}
		x = at.x
		y = at.y - (item ? item.y + topPadding : 0)
		open()
		if (item) currentIndex = __indexOf(item)
	}
	onCurrentIndexChanged: __mark()
	onCountChanged: __mark()
	function __mark() { for (let i = 0; i < count; i++) { let k = itemAt(i); if (k.highlighted !== undefined) Ctl.write(k, "highlighted", i === currentIndex) } }
	onAboutToHide: {
		wait.stop()
		__leave()
		if (__outer && __outer.__sub === control) {
			__outer.__sub = null
			if (__outer.visible) __outer.forceActiveFocus()
		}
		currentIndex = -1
	}
	function __leave() { let s = __sub; __sub = null; if (s) s.close() }
	function __enter(typed) { // the submenu of the current entry
		let k = itemAt(currentIndex), s = k && k.enabled ? k.subMenu : null
		if (__sub === s) { if (s && typed) s.currentIndex = s.__near(-1, 1); return }
		__leave()
		if (!s) return
		let right = k.width + rightPadding - overlap
		s.x = __origin(k, "x") + right + s.width <= __layer.width ? right : overlap - s.width - leftPadding
		s.y = -s.topPadding
		__sub = s
		s.open()
		if (typed) s.currentIndex = s.__near(-1, 1)
	}
	function __over(k, on) {
		if (!visible) return
		if (on) { currentIndex = __indexOf(k); wait.restart() }
		else if (currentIndex === __indexOf(k) && !__sub) { currentIndex = -1; wait.stop() }
	}
	function __chosen(k) {
		if (!k.subMenu) return dismiss()
		currentIndex = __indexOf(k)
		__enter(false)
	}
	function __near(i, step) { // the next entry that can be chosen
		for (let j = i + step; j >= 0 && j < count; j += step) if (itemAt(j).highlighted !== undefined && itemAt(j).enabled && itemAt(j).visible) return j
		return i
	}
	function __turn(by) { // to the neighbour in the menu bar
		let m = control
		while (m.__outer) m = m.__outer
		if (m.__bar) m.__bar.__step(by)
	}
	function __typed(e) {
		let k = itemAt(currentIndex)
		if (e.key === Qt.Key_Down) currentIndex = __near(currentIndex, 1)
		else if (e.key === Qt.Key_Up) currentIndex = __near(currentIndex < 0 ? count : currentIndex, -1)
		else if (e.key === Qt.Key_Right) { if (k && k.subMenu) __enter(true); else __turn(1) }
		else if (e.key === Qt.Key_Left) { if (__outer) close(); else __turn(-1) }
		else if (e.key === Qt.Key_Return || e.key === Qt.Key_Enter || e.key === Qt.Key_Space) {
			if (k && k.subMenu) __enter(true)
			else if (k && k.click) k.click()
		} else return
		e.accepted = true
	}
	contentItem: ListView {
		implicitHeight: contentHeight
		model: control.contentModel
		interactive: contentHeight > height
		clip: true
		currentIndex: control.currentIndex
		ScrollIndicator.vertical: ScrollIndicator {}
	}
	background: Rectangle {
		implicitWidth: 200
		implicitHeight: 20
		color: control.palette.base
		border.color: Qt.darker(control.palette.window, 1.4)
	}
}
