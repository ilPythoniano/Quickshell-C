import QtQuick
import QtQml.Models
import QtQuick.NativeControls

Control {
	id: control
	__scope: true
	property Component delegate: Component { MenuBarItem {} }
	default property alias __given: given.items
	property NativeList __holder: NativeList { id: given }
	readonly property ObjectModel contentModel: ObjectModel {}
	readonly property int count: contentModel.count
	readonly property var contentChildren: { let r = []; for (let i = 0; i < count; i++) r.push(contentModel.get(i)); return r }
	property list<QtObject> menus // the ones to begin with, then those it has
	readonly property var __menus: contentChildren.map(k => k.menu || null)
	property int currentIndex: -1
	readonly property Item currentItem: contentChildren[currentIndex] || null
	property var __at: null       // the highlighted entry
	property bool __open: false   // its menu shows, and so does the one of any other it moves to
	focusPolicy: Qt.ClickFocus
	hoverEnabled: false
	on__Finish: {
		for (let g of __given) {
			if (!g) continue
			if (g.__outer !== undefined) insertMenu(count, g)
			else if (g.implicitWidth !== undefined && g.mapToItem) insertItem(count, g)
		}
		for (let m of Array.from(menus)) insertMenu(count, m)
		menus = Qt.binding(() => __menus)
	}
	function __indexOf(k) { return contentChildren.indexOf(k) }
	function itemAt(i) { return contentChildren[i] || null }
	function menuAt(i) { return __menus[i] || null }
	function insertItem(at, k) {
		if (!k) return
		if (__indexOf(k) >= 0) return moveItem(__indexOf(k), at)
		if (k.menuBar !== undefined) k.menuBar = control
		at = Math.max(0, Math.min(count, at))
		contentModel.insert(at, k)
		if (currentIndex < 0) currentIndex = 0
	}
	function addItem(k) { insertItem(count, k) }
	function moveItem(from, to) {
		let was = currentItem
		contentModel.move(from, to, 1)
		currentIndex = __indexOf(was)
	}
	function takeItem(i) {
		let k = itemAt(i)
		if (!k) return null
		if (k === __at) { __open = false; __light(null) }
		contentModel.remove(i, 1)
		if (currentIndex > i || currentIndex >= count) currentIndex--
		k.parent = null
		if (k.menuBar !== undefined) k.menuBar = null
		return k
	}
	function removeItem(k) {
		k = takeItem(typeof k === "number" ? k : __indexOf(k))
		if (k) Ctl.drop(k)
	}
	function insertMenu(at, m) {
		if (!m) return
		let k = delegate.createObject(contentItem)
		k.menu = m
		k.text = Qt.binding(() => m.title)
		insertItem(at, k)
	}
	function addMenu(m) { insertMenu(count, m) }
	function takeMenu(i) {
		let m = menuAt(i)
		if (!m) return null
		m.close()
		m.__bar = null
		removeItem(i)
		return m
	}
	function removeMenu(m) { takeMenu(__menus.indexOf(m)) }
	function __light(k) {
		if (__at === k) return
		if (__at && __at.highlighted !== undefined) Ctl.write(__at, "highlighted", false)
		__at = k
		if (k && k.highlighted !== undefined) Ctl.write(k, "highlighted", true)
	}
	function __go(k) {
		let was = __at
		if (was === k) return
		__light(k) // first: the menu that closes is no longer the current one
		if (!__open) return
		if (was && was.menu) was.menu.close()
		if (k.menu) k.menu.open()
	}
	function __press(k) {
		if (k !== __at) { __open = true; __go(k) }
		else if (!__open) __show(false)
		else {
			__open = false
			if (k.menu) k.menu.close()
			k.forceActiveFocus()
		}
	}
	function __show(typed) {
		let m = __at.menu
		if (!m) return
		__open = true
		m.open()
		if (typed) m.currentIndex = m.__near(-1, 1)
	}
	function __hidden(k) { // closed by the user
		if (k !== __at || !__open) return
		__open = false
		__light(null)
	}
	function __step(by) { // the next entry that can be used, round the ends
		let i = __indexOf(__at)
		for (let j = 1; i >= 0 && j < count; j++) {
			let k = itemAt(((i + (mirrored ? -by : by) * j) % count + count) % count)
			if (k.enabled && k.visible && k.highlighted !== undefined) return __go(k)
		}
	}
	property var __over: null // the entry under the pointer
	function __hover(p) {
		let k = p && contentChildren.find(k => k.enabled && k.visible && k.highlighted !== undefined && k.contains(k.mapFromItem(control, p.x, p.y))) || null
		if (k === __over) return // the arrow keys may have gone on from there
		__over = k
		if (k) __go(k)
		else if (!__open) __light(null)
	}
	HoverHandler {
		readonly property var at: hovered ? Qt.point(point.position.x, point.position.y) : null
		onAtChanged: control.__hover(at)
	}
	Keys.onPressed: e => {
		if (!__at || __open) return
		if (e.key === Qt.Key_Down) __show(true)
		else if (e.key === Qt.Key_Right) __step(1)
		else if (e.key === Qt.Key_Left) __step(-1)
		else if (e.key === Qt.Key_Escape) __light(null)
		else return
		e.accepted = true
	}
	contentItem: Row {
		spacing: control.spacing
		Repeater { model: control.contentModel }
	}
	background: Rectangle {
		implicitHeight: 20
		color: control.palette.window
		Rectangle { y: parent.height - 1; width: parent.width; height: 1; color: control.palette.mid }
	}
}
