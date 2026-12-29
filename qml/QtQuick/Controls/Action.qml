import QtQuick
import QtQuick.NativeControls

QtObject {
	id: action
	property string text
	property ButtonIcon icon: ButtonIcon { width: 0; height: 0 }
	property bool enabled: true
	property bool checkable: false
	property bool checked: false
	property var shortcut
	property var __group // an ActionGroup
	property var __users: []
	readonly property bool __live: enabled && (!__group || __group.enabled)
	signal toggled(QtObject source)
	signal triggered(QtObject source)
	property Shortcut __keys: Shortcut {
		sequence: action.shortcut || ""
		enabled: action.__live && !!action.shortcut
		onActivated: action.trigger()
	}
	onCheckedChanged: {
		if (checked && __group) __group.__on(action)
		__tell("checked", checked)
	}
	onCheckableChanged: __tell("checkable", checkable)
	on__LiveChanged: __tell("enabled", __live)
	onTextChanged: for (let u of __users) __named(u)
	readonly property string __face: [icon.name, icon.source, icon.width, icon.height, icon.color].join()
	on__FaceChanged: for (let u of __users) __pictured(u)
	function toggle(source) {
		if (!checkable) return
		Ctl.write(action, "checked", !checked)
		toggled(source || null)
	}
	function trigger(source) { if (__live) __trigger(source, true) }
	function __trigger(source, flip) { // a button has already changed its state
		if (checkable && !(flip && checked && __group && __group.exclusive)) flip ? toggle(source) : toggled(source || null)
		triggered(source || null)
		for (let u of __users.slice()) if (u.button.enabled) u.button.clicked()
		if (__group) __group.triggered(action)
	}
	function __tell(what, value) { for (let u of __users) if (u.button[what] !== value) Ctl.write(u.button, what, value) }
	function __named(u) { // a text of the button's own stays
		if (u.button.text !== u.text) return
		u.text = text
		Ctl.write(u.button, "text", text)
	}
	function __pictured(u) {
		let i = u.button.icon
		if (!i || i.name !== u.name || String(i.source) !== u.source) return
		u.name = icon.name
		u.source = String(icon.source)
		Ctl.write(i, "name", icon.name)
		Ctl.write(i, "source", icon.source)
		if (icon.width) Ctl.write(i, "width", icon.width)
		if (icon.height) Ctl.write(i, "height", icon.height)
		if (icon.color.a) Ctl.write(i, "color", icon.color)
	}
	function __join(button) {
		let u = { button: button, text: "", name: "", source: "" }
		__users.push(u)
		__named(u)
		__pictured(u)
		Ctl.write(button, "checkable", checkable)
		Ctl.write(button, "checked", checked)
		Ctl.write(button, "enabled", __live)
	}
	function __leave(button) {
		let u = __users.find(u => u.button === button)
		__users = __users.filter(u => u.button !== button)
		if (u && button.text === u.text) Ctl.write(button, "text", "")
	}
}
