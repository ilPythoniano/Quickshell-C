import QtQuick
import QtQuick.NativeControls

QtObject {
	id: group
	property var buttons: []
	property Item checkedButton
	property bool exclusive: true
	property int checkState: {
		let n = 0, all = 0
		for (let b of __list(buttons)) { all++; if (b.checked) n++ }
		return !n ? Qt.Unchecked : n === all ? Qt.Checked : Qt.PartiallyChecked
	}
	signal clicked(var button)
	onButtonsChanged: __join()
	Component.onCompleted: __join()
	function __join() { for (let b of __list(buttons)) __take(b) }
	onCheckedButtonChanged: if (checkedButton) checkedButton.checked = true
	function __list(l) {
		let r = []
		for (let i = 0; l && i < l.length; i++) if (l[i] && l[i].autoExclusive !== undefined) r.push(l[i])
		return r
	}
	function __take(b) {
		if (b.__group !== group) b.__group = group
		if (b.checked && exclusive && checkedButton !== b) __on(b)
	}
	function __on(b) {
		if (!exclusive) return
		Ctl.write(group, "checkedButton", b)
		for (let o of __list(buttons)) if (o !== b && o.checked) Ctl.write(o, "checked", false)
	}
	function addButton(b) {
		let l = __list(buttons)
		if (!b || l.includes(b)) return
		l.push(b)
		Ctl.write(group, "buttons", l)
		__take(b)
	}
	function removeButton(b) {
		Ctl.write(group, "buttons", __list(buttons).filter(o => o !== b))
		b.__group = null
		if (checkedButton === b) Ctl.write(group, "checkedButton", null)
	}
}
