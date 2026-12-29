import QtQuick
import QtQuick.NativeControls

QtObject {
	id: group
	default property alias __given: given.items
	property NativeList __holder: NativeList { id: given }
	property var actions: []
	property Action checkedAction
	property bool exclusive: true
	property bool enabled: true
	signal triggered(Action action)
	Component.onCompleted: for (let a of __given) addAction(a)
	onCheckedActionChanged: if (checkedAction && !checkedAction.checked) Ctl.write(checkedAction, "checked", true)
	function addAction(a) {
		if (!a || a.__users === undefined || actions.includes(a)) return
		actions = actions.concat([a])
		a.__group = group
		if (a.checked) __on(a)
	}
	function addButton(a) { addAction(a) } // what the attached form calls
	function removeAction(a) {
		if (!actions.includes(a)) return
		actions = actions.filter(o => o !== a)
		a.__group = null
		if (checkedAction === a) checkedAction = null
	}
	function __on(a) {
		if (!exclusive) return
		checkedAction = a
		for (let o of actions) if (o !== a && o.checked) Ctl.write(o, "checked", false)
	}
}
