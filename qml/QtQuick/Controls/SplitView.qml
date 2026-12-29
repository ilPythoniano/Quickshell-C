import QtQuick
import QtQuick.Controls
import QtQuick.NativeControls

Container {
	id: control
	__scope: false
	property int orientation: Qt.Horizontal
	readonly property bool resizing: __drag >= 0
	property int __drag: -1 // the handle that is being moved
	readonly property bool __across: orientation === Qt.Horizontal
	property Component handle: Rectangle {
		implicitWidth: control.__across ? 2 : control.width
		implicitHeight: control.__across ? control.height : 2
		color: SplitHandle.pressed ? control.palette.dark : enabled && SplitHandle.hovered ? control.palette.midlight : control.palette.mid
	}
	default property alias contentData: body.data
	__home: body
	contentItem: Item { id: body }
	readonly property var __names: __across ? ["x", "width", "implicitWidth", "minimumWidth", "preferredWidth", "maximumWidth", "fillWidth"] : ["y", "height", "implicitHeight", "minimumHeight", "preferredHeight", "maximumHeight", "fillHeight"]
	function __wish(k, a) { // what it gets unless it fills the rest
		let [, , own, low, want, high] = __names
		return Math.max(a[low], Math.min(a[high], a[want] >= 0 ? a[want] : k[own]))
	}
	function __filler() {
		let all = contentChildren, last = -1
		for (let i = 0; i < all.length; i++) {
			if (!all[i].visible) continue
			if (all[i].SplitView[__names[6]]) return i
			last = i
		}
		return last
	}
	property int __turn: 0 // a handle has another size
	readonly property bool __laid: {
		__turn
		let all = contentChildren, fill = __filler(), last = -1, sizes = [], used = 0, at = 0
		let whole = __across ? width : height, other = __across ? height : width // without the paddings, as in Qt
		let grip = i => grips.count > i && grips.itemAt(i) ? grips.itemAt(i).thick : 0
		all.forEach((k, i) => {
			k.SplitView.__set("view", control)
			if (!k.visible) return
			if (last >= 0) used += grip(last)
			last = i
			if (i !== fill) used += sizes[i] = __wish(k, k.SplitView)
		})
		if (fill >= 0) {
			let a = all[fill].SplitView
			sizes[fill] = Math.max(a[__names[3]], Math.min(a[__names[5]], whole - used))
		}
		all.forEach((k, i) => {
			let g = grips.count > i ? grips.itemAt(i) : null
			if (g) g.visible = k.visible && i < last
			if (!k.visible) return
			if (__across) Ctl.lay(k, at, 0, sizes[i], other, 3)
			else Ctl.lay(k, 0, at, other, sizes[i], 3)
			at += sizes[i]
			if (!g) return
			g.x = leftPadding + (__across ? at : 0)
			g.y = topPadding + (__across ? 0 : at)
			g.width = __across ? g.thick : other
			g.height = __across ? other : g.thick
			if (i < last) at += g.thick
		})
		return true
	}
	function __pull(i, at) { // the handle i, to a place in the contentItem
		let all = contentChildren, fill = __filler(), [pos, size, , low, want, high] = __names, k = null, to
		if (fill > i) {
			for (let j = i; j >= 0 && !k; j--) if (all[j].visible) k = all[j]
			to = at - k[pos]
		} else {
			for (let j = i + 1; j < all.length && !k; j++) if (all[j].visible) k = all[j]
			to = k[pos] + k[size] - at - grips.itemAt(i).thick
		}
		let a = k.SplitView, spare = all[fill][size] - all[fill].SplitView[low]
		a.__set(want, Math.max(0, a[low], Math.min(a[high], k[size] + spare, to)))
	}
	data: [
		Repeater {
			id: grips
			model: control.count
			Item {
				id: grip
				required property int index
				readonly property real thick: knob.item ? control.__across ? knob.item.implicitWidth : knob.item.implicitHeight : 0
				onThickChanged: control.__turn++
				Loader { id: knob; anchors.fill: parent; sourceComponent: control.handle }
				MouseArea {
					id: area
					property real from: 0
					anchors.fill: parent
					containmentMask: knob.item ? knob.item.containmentMask : null
					hoverEnabled: true
					preventStealing: true
					cursorShape: control.__across ? Qt.SplitHCursor : Qt.SplitVCursor
					onContainsMouseChanged: if (knob.item) knob.item.SplitHandle.__set("hovered", containsMouse)
					onPressedChanged: if (knob.item) knob.item.SplitHandle.__set("pressed", pressed)
					onPressed: m => from = control.__across ? m.x : m.y
					onPositionChanged: m => {
						if (!pressed) return
						control.__drag = grip.index
						let p = mapToItem(body, m.x, m.y)
						control.__pull(grip.index, (control.__across ? p.x : p.y) - from)
					}
					onReleased: control.__drag = -1
					onCanceled: control.__drag = -1
				}
			}
		}
	]
	// CBOR, as Qt writes it: [{"index": i, "preferredWidth": w, "preferredHeight": h}, ...]
	function saveState() {
		let out = [], list = []
		let head = (type, n) => { if (n < 24) out.push(type << 5 | n); else if (n < 256) out.push(type << 5 | 24, n); else out.push(type << 5 | 25, n >> 8, n & 255) }
		let word = s => { head(3, s.length); for (let c of s) out.push(c.charCodeAt(0)) }
		contentChildren.forEach((k, i) => {
			let a = k.SplitView, sizes = ["preferredWidth", "preferredHeight"].filter(n => a[n] >= 0)
			if (sizes.length) list.push([i, a, sizes])
		})
		head(4, list.length)
		for (let [i, a, sizes] of list) {
			head(5, 1 + sizes.length)
			word("index")
			head(0, i)
			for (let n of sizes) {
				let b = new DataView(new ArrayBuffer(8))
				b.setFloat64(0, a[n])
				word(n)
				out.push(251, ...new Uint8Array(b.buffer))
			}
		}
		return new Uint8Array(out).buffer
	}
	function restoreState(state) {
		let list, at = 0
		try {
			let b = new DataView(state)
			let read = () => {
				let t = b.getUint8(at++), type = t >> 5, n = t & 31
				if (t === 251) return b.getFloat64((at += 8) - 8)
				if (n === 24) n = b.getUint8(at++)
				else if (n === 25) n = b.getUint16((at += 2) - 2)
				else if (n > 23) throw n
				if (type === 0) return n
				if (type === 3) { let s = ""; while (n--) s += String.fromCharCode(b.getUint8(at++)); return s }
				if (type === 4) { let l = []; while (n--) l.push(read()); return l }
				if (type === 5) { let o = {}; while (n--) { let k = read(); o[k] = read() } return o }
				throw type
			}
			list = read()
		} catch (e) { return false }
		if (!Array.isArray(list)) return false
		for (let s of list) {
			let k = itemAt(s.index)
			if (!k) continue
			for (let n of ["preferredWidth", "preferredHeight"]) if (s[n] !== undefined) k.SplitView.__set(n, s[n])
		}
		return true
	}
}
