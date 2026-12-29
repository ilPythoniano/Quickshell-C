import QtQml
import Quickshell.Services.UPower

QtObject {
	property int count: UPower.devices.values.length
	property var dd: UPower.displayDevice
	property real shown: UPower.displayDevice.percentage
	property int profile: PowerProfiles.profile
	property int holdRuns: 0
	property var holds: PowerProfiles.holds
	onHoldsChanged: holdRuns++
	function dev(name) { return UPower.devices.values.find(d => d.nativePath === name) }
	function run(code) { return String(eval(code)) }
}
