import QtQuick
import Quickshell.Bluetooth
QtObject {
	id: root
	property var trace: []
	readonly property var bt: Bluetooth
	readonly property BluetoothAdapter a: Bluetooth.defaultAdapter
	readonly property var d: Bluetooth.devices.values.length ? Bluetooth.devices.values[0] : null
	readonly property int adapters: Bluetooth.adapters.values.length
	readonly property int devices: Bluetooth.devices.values.length
	readonly property int mine: a ? a.devices.values.length : -1
	readonly property string shown: d ? d.name + "/" + d.connected : "none"
	readonly property string names: [0, 1, 2, 3, 4, 9].map(v => BluetoothAdapterState.toString(v)).join() + ";" + [0, 1, 2, 3, 9].map(v => BluetoothDeviceState.toString(v)).join()
		+ ";" + [BluetoothAdapterState.Blocked, BluetoothDeviceState.Connecting].join()
	function run(code) { return String(eval(code)) }
}
