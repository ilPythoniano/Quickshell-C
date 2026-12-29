import QtQuick

QtObject { // what a SwipeDelegate calls `swipe`
	id: group
	property Item __control
	property real position: 0
	property bool complete: false
	property bool enabled: true
	property var transition: null
	property Component left
	property Component right
	property Component behind
	property Item leftItem: null
	property Item rightItem: null
	property Item behindItem: null
	property NumberAnimation __run: NumberAnimation { target: group; property: "position"; easing.type: Easing.InOutCubic; onFinished: group.__settle() }
	signal completed()
	signal opened()
	signal closed()
	function __make(c) { return c ? c.createObject(__control, { z: -2 }) : null }
	function __show() {
		if (position && behind) { if (!behindItem) behindItem = __make(behind) }
		else if (position > 0) { if (!leftItem) leftItem = __make(left) }
		else if (position < 0) { if (!rightItem) rightItem = __make(right) }
		if (position && leftItem) leftItem.visible = position > 0
		if (position && rightItem) rightItem.visible = position < 0
	}
	function __reach() { // how far the content goes
		let i = behind ? behindItem : position > 0 ? leftItem : rightItem
		return i ? i.width : 0
	}
	function __has(side) { return !!(behind || (side > 0 ? left : right)) }
	function __go(to) {
		__run.stop()
		__run.to = to
		__run.duration = Math.abs(to - position) * 333
		__run.start()
	}
	function __settle() {
		let was = complete
		complete = Math.abs(position) === 1
		if (complete && !was) completed()
		complete ? opened() : closed()
	}
	function open(side) { if (Math.abs(position) !== 1 && (side === 1 || side === -1) && __has(side)) __go(side) }
	function close() { if (position) __go(0) }
	onPositionChanged: {
		if (position > 1 || position < -1) { position = Math.max(-1, Math.min(1, position)); return }
		__show()
		if (__control) __control.__move()
	}
}
