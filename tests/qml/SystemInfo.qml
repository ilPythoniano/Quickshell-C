// run: 200
import QtQuick
import QtCore
Item { id: root; property var results: []
	property var m: SafeArea.margins
	Timer { interval: 30; running: true; onTriggered: { const s = SystemInformation
		root.results.push(["wordSize", "byteOrder", "kernelType"].map(k => k + "=" + s[k]).join("|") + ["buildCpuArchitecture", "currentCpuArchitecture", "buildAbi", "kernelVersion", "productType", "productVersion", "prettyProductName"].map(k => String(s[k].length > 1)).join())
		root.results.push(String(s.bootUniqueId).length + " " + SystemInformation.Big + SystemInformation.Little)
		root.results.push(root.SafeArea.margins.top + " " + root.SafeArea.additionalMargins.left); root.SafeArea.additionalMargins.top = 5; root.results.push(root.SafeArea.margins.top + " " + root.SafeArea.margins.left) } }
}
