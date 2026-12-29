import QtQuick
import QtQuick.NativeControls

NativePopup {
	id: control
	enum ClosePolicy { NoAutoClose = 0, CloseOnPressOutside = 1, CloseOnPressOutsideParent = 2, CloseOnReleaseOutside = 4, CloseOnReleaseOutsideParent = 8, CloseOnEscape = 16 }
	enum TransformOrigin { TopLeft, Top, TopRight, Left, Center, Right, BottomLeft, Bottom, BottomRight }
	property Item parent: __host()
	property bool modal: false
	property bool dim: modal
	property bool focus: false
	property int closePolicy: Popup.CloseOnEscape | (__combo ? Popup.CloseOnPressOutsideParent : Popup.CloseOnPressOutside)
	property real margins: -1
	property real leftMargin: margins
	property real rightMargin: margins
	property real topMargin: margins
	property real bottomMargin: margins
	property Transition enter
	property Transition exit
	property alias x: inner.x
	property alias y: inner.y
	property alias z: layer.z
	property alias width: inner.width
	property alias height: inner.height
	property alias implicitWidth: inner.implicitWidth
	property alias implicitHeight: inner.implicitHeight
	property alias opacity: inner.opacity
	property alias scale: inner.scale
	property alias transformOrigin: inner.transformOrigin
	property alias enabled: inner.enabled
	property alias clip: inner.clip
	property alias font: inner.font
	property alias palette: inner.palette
	property alias spacing: inner.spacing
	property alias padding: inner.padding
	property alias horizontalPadding: inner.horizontalPadding
	property alias verticalPadding: inner.verticalPadding
	property alias leftPadding: inner.leftPadding
	property alias rightPadding: inner.rightPadding
	property alias topPadding: inner.topPadding
	property alias bottomPadding: inner.bottomPadding
	property alias leftInset: inner.leftInset
	property alias rightInset: inner.rightInset
	property alias topInset: inner.topInset
	property alias bottomInset: inner.bottomInset
	property alias contentItem: inner.contentItem
	property alias background: inner.background
	default property alias contentData: body.data
	readonly property alias availableWidth: inner.availableWidth
	readonly property alias availableHeight: inner.availableHeight
	readonly property alias implicitContentWidth: inner.implicitContentWidth
	readonly property alias implicitContentHeight: inner.implicitContentHeight
	readonly property alias implicitBackgroundWidth: inner.implicitBackgroundWidth
	readonly property alias implicitBackgroundHeight: inner.implicitBackgroundHeight
	readonly property alias activeFocus: layer.activeFocus
	property real contentWidth: inner.__cw
	property real contentHeight: inner.__ch
	readonly property alias __inner: inner
	property real __above: 0 // room for a header and a footer
	property real __below: 0
	property real __least: 0
	signal aboutToHide()
	signal closed()
	property Item __combo // the ComboBox it belongs to
	readonly property real __room: layer.height
	property bool __ready: false
	property bool __on: false    // where it is heading
	function open() { __ask(true) }
	function close() { __ask(false) }
	function __dismissed() { close() } // by the user: a Dialog rejects
	function __typed(e) {} // a Menu listens
	function __ask(on) { __go(on) } // ToolTip waits here
	function forceActiveFocus(reason) { inner.forceActiveFocus() }
	function __go(on) {
		if (!__ready) { __wanted(on); return }
		if (on === __on || on && !parent) return
		__on = on
		if (on) {
			__appear()
			__animate(true)
		} else {
			__opened(false)
			aboutToHide()
			__animate(false)
		}
	}
	function __appear() {
		__attach(layer, parent)
		layer.visible = true // a binding would come too late for the focus
		if (visible) aboutToShow()
		else __shown(true)
		if (focus) inner.forceActiveFocus()
	}
	function __animate(on) { __run(on ? enter : exit, inner) } // a Drawer moves its position
	function __landed() {}
	function __free(axis) { return true }
	property real __shade: 1
	function __origin(item, axis) { // in the window; every step is a dependency
		let sum = 0
		for (let i = item; i && i.parent; i = i.parent) sum += i[axis]
		return sum
	}
	function __place(axis, extent, low, high) { // where the parent's origin has to be for the popup to be in place
		if (!__free(axis)) return 0
		let mid = control.anchors.centerIn, at = inner[axis]
		let p = mid ? __origin(mid, axis) + (mid[extent] - inner[extent]) / 2 : __origin(parent, axis) + at
		if (__combo && axis === "y" && !mid && p + inner.height > layer.height - Math.max(0, high)) { // above, if there is room
			let up = __origin(parent, axis) + parent.height - at - inner.height
			if (up >= Math.max(0, low)) p = up
		}
		if (high >= 0) p = Math.min(p, layer[extent] - high - inner[extent])
		if (low >= 0) p = Math.max(p, low)
		return p - at
	}
	function __outside(m, press) {
		let own = press ? Popup.CloseOnPressOutside : Popup.CloseOnReleaseOutside
		let rest = press ? Popup.CloseOnPressOutsideParent : Popup.CloseOnReleaseOutsideParent
		if (closePolicy & own) return true
		if (!(closePolicy & rest)) return false
		let x = m.x - __origin(parent, "x"), y = m.y - __origin(parent, "y")
		return x < 0 || y < 0 || x >= parent.width || y >= parent.height
	}
	onWanted: on => __ask(on)
	onSettled: {
		__landed()
		if (__on) __opened(true)
		else {
			layer.visible = false
			inner.focus = layer.focus = false
			__shown(false)
			closed()
		}
	}
	Component.onCompleted: { __ready = true; if (__wanted()) __ask(true) }
	property Item __layer: FocusScope {
		id: layer
		property Item __combo: control.__combo
		readonly property bool __modal: control.modal
		z: 1000000
		width: parent ? parent.width : 0
		height: parent ? parent.height : 0
		visible: false
		Component { id: shade; Rectangle { color: Qt.rgba(0, 0, 0, 18 / 255) } }
		Loader {
			anchors.fill: parent
			active: control.dim
			opacity: control.__shade
			sourceComponent: (control.modal ? control.Overlay.modal : control.Overlay.modeless) || shade
		}
		MouseArea {
			anchors.fill: parent
			acceptedButtons: Qt.AllButtons
			preventStealing: true
			onPressed: m => {
				if (control.__outside(m, true)) control.__dismissed()
				m.accepted = control.modal
			}
			onReleased: m => { if (control.__outside(m, false)) control.__dismissed() }
			onWheel: w => w.accepted = control.modal
		}
		Item {
			x: control.__place("x", "width", control.leftMargin, control.rightMargin)
			y: control.__place("y", "height", control.topMargin, control.bottomMargin)
			MouseArea { anchors.fill: inner; acceptedButtons: Qt.AllButtons; preventStealing: true } // nothing below the popup gets its presses
			Control {
				id: inner
				padding: 6
				Keys.onEscapePressed: e => {
					e.accepted = (control.closePolicy & Popup.CloseOnEscape) !== 0
					if (e.accepted) control.__dismissed()
				}
				Keys.onPressed: e => control.__typed(e)
				property Item __headPart
				property Item __footPart
				__fy: availableHeight > 0 ? control.__above / availableHeight : 0
				__fh: availableHeight > 0 ? Math.max(0, availableHeight - control.__above - control.__below) / availableHeight : 1
				implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, __cw + leftPadding + rightPadding, control.__least)
				implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, __ch + topPadding + bottomPadding + control.__above + control.__below)
				contentItem: Item {
					id: body
					implicitWidth: children.length === 1 ? children[0].implicitWidth : 0
					implicitHeight: children.length === 1 ? children[0].implicitHeight : 0
				}
				background: Rectangle {
					color: inner.palette.window
					border.color: inner.palette.mid
					radius: 2
				}
			}
		}
	}
}
