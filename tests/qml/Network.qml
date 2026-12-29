import QtQml
import Quickshell.Networking

QtObject {
	property var devs: Networking.devices.values
	property int count: devs.length
	property var failed: []
	property var tmp
	function dev(name) { return devs.find(d => d.name === name) }
	function nets(name) { return dev(name).networks.values }
	function net(ssid) { return nets("wlan0").find(n => n.name === ssid) }
	function names() { return nets("wlan0").map(n => n.name).sort().join() }
	function hear(n) { n.connectionFailed.connect(r => failed.push(n.name + ":" + ConnectionFailReason.toString(r))) }
	function run(code) { try { return String(eval(code)) } catch (e) { return "THROW " + e.message } }
}
