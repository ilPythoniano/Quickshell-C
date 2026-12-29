import QtQuick
import QtQuick.NativeControls

QtObject { // `first` and `second` of a RangeSlider
	id: node
	property Item control
	property bool upper: false
	property real value: 0
	property Item handle
	property Item __part
	property real __drag: -1
	property bool pressed: false
	property bool hovered: false
	readonly property bool __parted: control ? Ctl.part(control, upper ? "__part2" : "__part1", handle) : false
	readonly property real position: __drag >= 0 ? __drag : !control || control.to === control.from ? 0 : Math.max(0, Math.min(1, (value - control.from) / (control.to - control.from)))
	readonly property real visualPosition: control && control.vertical ? 1 - position : position
	readonly property real implicitHandleWidth: handle ? handle.implicitWidth : 0
	readonly property real implicitHandleHeight: handle ? handle.implicitHeight : 0
	signal moved()
	onValueChanged: if (control && control.__ready) __set(value)
	function __set(v) { // inside the range and not past the other one
		let c = control, lo = Math.min(c.from, c.to), hi = Math.max(c.from, c.to), was = value
		v = Math.max(lo, Math.min(hi, v))
		let up = c.from <= c.to ? upper : !upper
		v = up ? Math.max(v, c.first === node ? c.second.value : c.first.value) : Math.min(v, c.first === node ? c.second.value : c.first.value)
		if (v !== value) Ctl.write(node, "value", v)
		return was !== value
	}
	function increase() { __set(value + (control.stepSize || 0.1) * (control.to < control.from ? -1 : 1)) }
	function decrease() { __set(value - (control.stepSize || 0.1) * (control.to < control.from ? -1 : 1)) }
}
