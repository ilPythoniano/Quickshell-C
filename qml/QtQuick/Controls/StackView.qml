import QtQuick
import QtQuick.NativeControls

Control {
	id: control
	__scope: true
	enum Status { Inactive, Deactivating, Activating, Active }
	enum LoadBehavior { DontLoad, ForceLoad }
	enum Operation { Transition = -1, Immediate, PushTransition, ReplaceTransition, PopTransition }
	property var initialItem
	property Transition pushEnter
	property Transition pushExit
	property Transition popEnter
	property Transition popExit
	property Transition replaceEnter
	property Transition replaceExit
	property var __stack: [] // {item, own: made here, free: the sizes it leaves open, home: the parent it had}
	property var __gone: null
	property int __runs: 0
	readonly property int depth: __stack.length
	readonly property bool empty: !depth
	readonly property Item currentItem: depth ? __stack[depth - 1].item : null
	readonly property bool busy: __runs > 0
	Component.onCompleted: if (initialItem && !depth) push(initialItem, StackView.Immediate)
	property NativePopup __in: NativePopup { signal aboutToHide(); signal closed(); onSettled: control.__done() }
	property NativePopup __out: NativePopup { signal aboutToHide(); signal closed(); onSettled: control.__done() }
	readonly property bool __sized: {
		for (let e of __stack) Ctl.lay(e.item, 0, 0, width, height, e.free)
		return true
	}
	function __make(what, props) {
		let own = false, item = what
		if (typeof what === "string" || what && !what.createObject && what.x === undefined) what = Qt.createComponent(String(what))
		if (what && what.createObject) {
			item = what.createObject(control, props || {})
			own = true
		} else if (item && props) for (let k in props) item[k] = props[k]
		if (!item) return null
		let e = {item: item, own: own, free: Ctl.lay(item), home: own ? null : item.parent}
		item.visible = false
		item.parent = control
		return e
	}
	function __isOp(v) { return typeof v === "number" }
	function __read(args) { // item, properties, item, properties, ..., operation
		let l = args.slice(), r = {op: undefined, made: []}
		if (l.length && __isOp(l[l.length - 1])) r.op = l.pop()
		if (Array.isArray(l[0])) l = l[0].slice()
		while (l.length) {
			let what = l.shift(), props = null
			if (l.length && l[0] && typeof l[0] === "object" && l[0].objectName === undefined && !l[0].createObject) props = l.shift()
			let e = __make(what, props)
			if (e) r.made.push(e)
		}
		return r
	}
	function __state(item, status) {
		let a = item.StackView
		a.__set("status", status)
		if (status === StackView.Active) a.activated()
		else if (status === StackView.Activating) a.activating()
		else if (status === StackView.Inactive) a.deactivated()
		else a.deactivating()
	}
	function __finish() { // what the last change left behind
		let g = __gone
		if (!g) return
		__gone = null
		let enter = () => { if (g.now) __state(g.now, StackView.Active) }
		let leave = () => { if (g.was) { g.was.visible = false; __state(g.was, StackView.Inactive) } }
		if (g.first) { enter(); leave() }
		for (let e of g.removed) {
			if (e.item === g.was) leave()
			let a = e.item.StackView
			if (e.shown) a.removed()
			a.__set("view", null)
			a.__set("index", -1)
			if (e.own) e.item.destroy()
			else e.item.parent = e.home
		}
		if (!g.first) enter()
	}
	function __done() { if (__runs > 0 && !--__runs) __finish() }
	function __change(next, removed, op, kind) {
		__runs = 0
		__finish()
		let was = currentItem
		__stack = next
		let now = currentItem
		if (depth) next[depth - 1].shown = true
		next.forEach((e, i) => { e.item.StackView.__set("index", i); e.item.StackView.__set("view", control) })
		__gone = {was: was === now ? null : was, now: was === now ? null : now, removed: removed, first: !removed.length}
		if (now && now !== was) { now.visible = true; __state(now, StackView.Activating) }
		if (was && now !== was) __state(was, StackView.Deactivating)
		if (op === StackView.PushTransition) kind = "push"
		else if (op === StackView.PopTransition) kind = "pop"
		else if (op === StackView.ReplaceTransition) kind = "replace"
		let enter = control[kind + "Enter"], exit = control[kind + "Exit"]
		if (op === StackView.Immediate || op === undefined && !was || now === was || !enter && !exit) { __finish(); return }
		__runs = 2
		now ? __in.__run(enter, now) : __done()
		was ? __out.__run(exit, was) : __done()
	}
	function push(...args) {
		let r = __read(args)
		if (!r.made.length) return null
		__change(__stack.concat(r.made), [], r.op, "push")
		return currentItem
	}
	function pop(...args) {
		let op = args.length && __isOp(args[args.length - 1]) ? args.pop() : undefined
		if (depth < 2) return null
		let keep = depth - 1, was = currentItem
		if (args.length && args[0] !== undefined) {
			keep = args[0] === null ? 1 : __stack.findIndex(e => e.item === args[0]) + 1
			if (!keep || keep === depth) return null
		}
		__change(__stack.slice(0, keep), __stack.slice(keep), op, "pop")
		return was
	}
	function popToIndex(i, op) { return i >= 0 && i < depth - 1 ? pop(__stack[i].item, op === undefined ? StackView.PopTransition : op) : null }
	function replace(...args) {
		let from = Math.max(0, depth - 1)
		if (args.length > 1 && (args[0] === null || args[1] && !__isOp(args[1]) && __stack.some(e => e.item === args[0]))) {
			let target = args.shift()
			from = target === null ? 0 : __stack.findIndex(e => e.item === target)
		}
		let r = __read(args)
		if (!r.made.length) return null
		__change(__stack.slice(0, from).concat(r.made), __stack.slice(from), r.op, "replace")
		return currentItem
	}
	function clear(op) { if (depth) __change([], __stack, op === undefined ? StackView.Immediate : op, "pop") }
	function get(i) { return __stack[i] ? __stack[i].item : null }
	function find(match) {
		for (let i = depth - 1; i >= 0; i--) if (match(__stack[i].item, i)) return __stack[i].item
		return null
	}
}
