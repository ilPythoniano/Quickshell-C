import QtQuick
import QtQuick.NativeControls

Control {
	id: control
	enum Display { IconOnly, TextOnly, TextBesideIcon, TextUnderIcon }
	property string text
	property ButtonIcon icon: ButtonIcon {}
	property int display: AbstractButton.TextBesideIcon
	property bool checkable: false
	property bool checked: false
	property bool autoExclusive: false
	property bool autoRepeat: false
	property int autoRepeatDelay: 300
	property int autoRepeatInterval: 100
	property real pressX: 0
	property real pressY: 0
	property Action action
	property Action __acting // the one that knows this button
	onActionChanged: __act()
	Component.onCompleted: { __act(); if (autoRepeat && !__repeat) __repeat = repeater.createObject(control) }
	Component.onDestruction: if (__acting) __acting.__leave(control)
	function __act() {
		if (__acting === action) return
		if (__acting) __acting.__leave(control)
		__acting = action
		if (action) action.__join(control)
	}
	property Item indicator
	property var __group // a ButtonGroup
	readonly property alias __area: area
	property Item __part
	readonly property bool __parted: Ctl.part(control, "__part", indicator)
	property bool down: pressed
	readonly property alias pressed: area.pressed
	readonly property real implicitIndicatorWidth: indicator ? indicator.implicitWidth : 0
	readonly property real implicitIndicatorHeight: indicator ? indicator.implicitHeight : 0
	signal clicked()
	signal doubleClicked()
	signal pressAndHold()
	signal released()
	signal canceled()
	signal toggled()
	focusPolicy: Qt.StrongFocus
	activeFocusOnTab: true
	function __alike() { // the buttons that go off when this one goes on
		let r = []
		if (autoExclusive && parent)
			for (let b of parent.children) if (b !== control && b.autoExclusive === true && !b.__group) r.push(b)
		return r
	}
	function __next() { if (!checked || !(__group ? __group.exclusive : autoExclusive)) Ctl.write(control, "checked", !checked) }
	function toggle() { if (checked) Ctl.write(control, "checked", false); else __next() }
	onCheckedChanged: {
		if (__acting && __acting.checked !== checked) Ctl.write(__acting, "checked", checked)
		if (!checked) return
		if (__group) __group.__on(control)
		else for (let b of __alike()) if (b.checked) Ctl.write(b, "checked", false)
	}
	function __combo() { // the ComboBox this is an entry of
		for (let i = parent; i; i = i.parent)
			if (i.__combo) return i.__combo.__view && i.__combo.__view.contentItem === parent ? i.__combo : null
		return null
	}
	onHoveredChanged: if (hovered) { let box = __combo(); if (box) box.__hovered(control) }
	function click() {
		if (!enabled) return
		if (checkable) {
			let was = checked
			__next()
			if (was !== checked) toggled()
		}
		__fire()
	}
	function __fire() {
		let box = __combo()
		if (action && action.__live) action.__trigger(control, false)
		else clicked()
		if (__group) __group.clicked(control)
		if (box) box.__clicked(control)
	}
	Keys.onSpacePressed: click()
	Component {
		id: repeater
		Timer {
			property bool going: control.autoRepeat && control.pressed
			onGoingChanged: {
				stop()
				interval = control.autoRepeatDelay
				if (going) start()
			}
			onTriggered: {
				interval = control.autoRepeatInterval
				restart()
				control.released()
				control.__fire()
				if (going) Ctl.send(control, "pressed")
			}
		}
	}
	property QtObject __repeat
	onAutoRepeatChanged: if (autoRepeat && !__repeat) __repeat = repeater.createObject(control)
	MouseArea {
		id: area
		anchors.fill: parent
		onPressed: m => {
			control.pressX = m.x
			control.pressY = m.y
			if (control.focusPolicy & Qt.ClickFocus && !control.__combo()) control.forceActiveFocus()
			Ctl.send(control, "pressed")
		}
		property bool second // MouseArea reports no click for it, buttons do
		onReleased: {
			control.released()
			if (second && containsMouse) control.click()
			second = false
		}
		onCanceled: { second = false; control.canceled() }
		onClicked: control.click()
		onDoubleClicked: { second = true; control.doubleClicked() }
		onPressAndHold: control.pressAndHold()
	}
}
