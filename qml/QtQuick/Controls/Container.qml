import QtQuick
import QtQuick.NativeControls

Control { // items in a Flickable (or elsewhere: __home), one of them current
	id: control
	__scope: true
	default property alias contentData: flick.flickableData
	property alias __view: flick
	property Item __home: flick.contentItem // where the items are
	property int currentIndex: -1
	readonly property var contentChildren: __kids
	property var __kids: { // without what only makes others
		let r = []
		for (let k of __home.children) if (k.itemAdded === undefined) r.push(k)
		return r
	}
	readonly property int count: contentChildren.length
	readonly property Item currentItem: contentChildren[currentIndex] || null
	property bool __ready: false
	onCountChanged: __check()
	on__Finish: { __ready = true; __check() }
	function __check() {
		if (!__ready) return
		if (count && currentIndex < 0) Ctl.write(control, "currentIndex", 0)
		else if (currentIndex >= count) Ctl.write(control, "currentIndex", count - 1)
	}
	function setCurrentIndex(i) { Ctl.write(control, "currentIndex", i) }
	function incrementCurrentIndex() { if (currentIndex < count - 1) setCurrentIndex(currentIndex + 1) }
	function decrementCurrentIndex() { if (currentIndex > 0) setCurrentIndex(currentIndex - 1) }
	function itemAt(i) { return contentChildren[i] || null }
	function addItem(item) { insertItem(count, item) }
	function insertItem(at, item) {
		if (!item) return
		let was = currentItem, rest = contentChildren.slice(at)
		item.parent = __home
		__order(rest)
		if (was) setCurrentIndex(contentChildren.indexOf(was))
	}
	property var __sizes: new WeakMap() // which ones an item leaves free: 1 width, 2 height
	function __free(k) {
		if (!__sizes.has(k)) __sizes.set(k, Ctl.lay(k))
		return __sizes.get(k)
	}
	function __order(tail) { // to the end, one after the other
		for (let k of tail) { k.parent = null; k.parent = __home }
	}
	function moveItem(from, to) {
		let l = contentChildren.slice(), was = currentItem
		if (from === to || !l[from] || !l[to]) return
		l.splice(to, 0, l.splice(from, 1)[0])
		__order(l)
		if (was) setCurrentIndex(l.indexOf(was))
	}
	function takeItem(i) {
		let item = itemAt(i), was = currentItem
		if (!item) return null
		let at = currentIndex
		item.parent = null
		setCurrentIndex(was && was !== item ? contentChildren.indexOf(was) : Math.min(Math.max(0, at - 1), count - 1))
		return item
	}
	function removeItem(item) {
		let k = typeof item === "number" ? takeItem(item) : takeItem(contentChildren.indexOf(item))
		if (k) Ctl.drop(k)
	}
	contentItem: Flickable { id: flick; boundsBehavior: Flickable.StopAtBounds }
}
