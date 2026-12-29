// run: 900
import QtQuick
import Qt.labs.folderlistmodel
Item {
	id: root
	property var results: []
	property var log: []
	function tail(u) { return String(u).split("/").pop() }
	FolderListModel { id: m; folder: Qt.resolvedUrl("folder/sub"); onStatusChanged: root.log.push("s" + status); onCountChanged: root.log.push("c" + count); onFolderChanged: root.log.push("f " + root.tail(folder)) }
	function next(what) { log.push(tail(m.folder) + " " + m.count + " " + m.status); results = results.concat([log.join(", ")]); log = [what] }
	Timer { interval: 200; running: true; onTriggered: { root.next("missing"); m.folder = Qt.resolvedUrl("folder/gone"); root.log.push("now " + root.tail(m.folder) + m.count + m.status) } }
	Timer { interval: 350; running: true; onTriggered: { root.next("other"); m.folder = Qt.resolvedUrl("folder"); root.log.push("now " + root.tail(m.folder) + m.count + m.status) } }
	Timer { interval: 500; running: true; onTriggered: { root.next("filter"); m.nameFilters = ["a*"] } }
	Timer { interval: 600; running: true; onTriggered: { root.next("replace"); m.folder = Qt.resolvedUrl("folder/sub"); root.log.push("now " + root.tail(m.folder) + m.count + m.status) } }
	Timer { interval: 700; running: true; onTriggered: { root.next("empty"); m.folder = ""; root.log.push("now " + root.tail(m.folder) + m.count + m.status + "[" + m.parentFolder + "]") } }
	Timer { interval: 800; running: true; onTriggered: root.next("") }
}
