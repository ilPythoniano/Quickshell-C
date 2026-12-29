import QtQuick
import QtQuick.NativeControls

Container {
	id: control
	property bool interactive: true
	property int orientation: Qt.Horizontal
	readonly property bool horizontal: orientation === Qt.Horizontal
	readonly property bool vertical: !horizontal
	property real contentWidth: __cw
	property real contentHeight: __ch
	implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, contentWidth + leftPadding + rightPadding)
	implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, contentHeight + topPadding + bottomPadding)
	readonly property real __step: (horizontal ? availableWidth : availableHeight) + spacing
	readonly property int __placed: {
		contentChildren.forEach((k, i) => {
			Ctl.lay(k, horizontal ? i * __step : 0, horizontal ? 0 : i * __step, availableWidth, availableHeight, __free(k))
			let a = k.SwipeView
			a.__set("index", i)
			a.__set("view", control)
			a.__set("isCurrentItem", i === currentIndex)
			a.__set("isNextItem", i === currentIndex + 1)
			a.__set("isPreviousItem", i === currentIndex - 1)
		})
		return count
	}
	property int __from: 0
	function __show(animated) {
		slide.stop()
		let side = horizontal ? "contentX" : "contentY", at = Math.max(0, currentIndex) * __step
		if (animated && __view[side] !== at) { slide.property = side; slide.to = at; slide.start() }
		else __view[side] = at
	}
	onCurrentIndexChanged: __show(__ready && visible)
	on__StepChanged: __show(false)
	NumberAnimation { id: slide; target: control.__view; duration: 250; easing.type: Easing.InOutQuad }
	Connections { // one page a time
		target: control.__view
		function onMovementStarted() { slide.stop(); control.__from = control.currentIndex }
		function onMovementEnded() { control.__settle() }
		function onDraggingChanged() {
			if (control.__view.dragging) return
			let v = control.horizontal ? control.__view.horizontalVelocity : control.__view.verticalVelocity
			control.__view.cancelFlick()
			control.__settle(v)
		}
	}
	function __settle(v) {
		let at = (horizontal ? __view.contentX : __view.contentY) / Math.max(1, __step), i = Math.round(at)
		if (Math.abs(v || 0) > 300) i = v > 0 ? Math.ceil(at) : Math.floor(at)
		i = Math.max(0, __from - 1, Math.min(count - 1, __from + 1, i))
		setCurrentIndex(i)
		__show(true)
	}
	Binding { target: control.__view; property: "interactive"; value: control.interactive }
	Binding { target: control.__view; property: "contentWidth"; value: control.horizontal ? Math.max(0, control.__placed * control.__step - control.spacing) : control.availableWidth }
	Binding { target: control.__view; property: "contentHeight"; value: control.horizontal ? control.availableHeight : Math.max(0, control.__placed * control.__step - control.spacing) }
}
