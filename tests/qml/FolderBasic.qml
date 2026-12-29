// run: 600
import QtQuick
import Qt.labs.folderlistmodel
Item {
	id: root
	property var results: []
	property url base: Qt.resolvedUrl("folder")
	property var log: []
	function strip(s) { return String(s).split(String(base)).join("<F>").split(String(base).slice(7)).join("<P>").split(String(base).slice(0, -7)).join("<UP>") }
	function names(m) { let r = []; for (let i = 0; i < m.count; i++) r.push(m.get(i, "fileName") + (m.isFolder(i) ? "/" : "")); return r.join(" ") }
	FolderListModel { id: dflt; folder: root.base
		onStatusChanged: root.log.push("status " + status)
		onCountChanged: root.log.push("count " + count)
		onFolderChanged: root.log.push("folder " + root.strip(folder)) }
	FolderListModel { id: bare }
	FolderListModel { id: first; folder: root.base; showDirsFirst: true }
	FolderListModel { id: rev; folder: root.base; showDirsFirst: true; sortReversed: true }
	FolderListModel { id: icase; folder: root.base; sortCaseSensitive: false }
	FolderListModel { id: size; folder: root.base; sortField: FolderListModel.Size; showDirs: false }
	FolderListModel { id: type; folder: root.base; sortField: FolderListModel.Type }
	FolderListModel { id: hidden; folder: root.base; showHidden: true }
	FolderListModel { id: dots; folder: root.base; showDotAndDotDot: true }
	FolderListModel { id: rooted; folder: root.base; rootFolder: root.base; showDotAndDotDot: true }
	FolderListModel { id: filt; folder: root.base; nameFilters: ["*.txt"] }
	FolderListModel { id: filt2; folder: root.base; nameFilters: ["*.txt", "[a-c]*", "?oext"]; showDirs: false; caseSensitive: false }
	FolderListModel { id: filt3; folder: root.base; nameFilters: ["[!a-z]*", "*#*"]; showDirs: false }
	FolderListModel { id: dirsOnly; folder: root.base; showFiles: false }
	FolderListModel { id: none; folder: root.base; showFiles: false; showDirs: false }
	FolderListModel { id: missing; folder: Qt.resolvedUrl("folder/nothere") }
	FolderListModel { id: afile; folder: Qt.resolvedUrl("folder/a.txt") }
	FolderListModel { id: slash; folder: root.base + "/sub/"; showDotAndDotDot: true }
	FolderListModel { id: rt; folder: "file:///" }
	Repeater { id: rep; model: FolderListModel { folder: root.base; showDirs: false; nameFilters: ["a*"] }
		Item { property string t: [index, fileName, root.strip(filePath), root.strip(fileUrl), fileBaseName, fileSuffix, fileSize, fileIsDir, typeof fileModified, fileModified instanceof Date, typeof fileSize].join("|") } }
	Component.onCompleted: log.push("completed " + dflt.count + " " + dflt.status)
	Timer { interval: 350; running: true; onTriggered: {
		let r = []
		r.push("log " + root.log.join(", "))
		r.push("enums " + [FolderListModel.Unsorted, FolderListModel.Name, FolderListModel.Time, FolderListModel.Size, FolderListModel.Type, FolderListModel.Null, FolderListModel.Ready, FolderListModel.Loading])
		r.push("defaults " + JSON.stringify([bare.nameFilters, bare.caseSensitive, bare.showDirs, bare.showDirsFirst, bare.showDotAndDotDot, bare.showFiles, bare.showHidden, bare.showOnlyReadable, bare.sortField, bare.sortReversed, bare.sortCaseSensitive, String(bare.rootFolder), bare.status]))
		r.push("bare folder set " + (String(bare.folder).length > 7) + " " + String(bare.folder).slice(0, 8))
		for (const [n, m] of Object.entries({dflt, first, rev, icase, size, type, hidden, dots, rooted, filt, filt2, filt3, dirsOnly, none, slash}))
			r.push(n + " " + m.count + " s" + m.status + " p=" + strip(m.parentFolder) + " f=" + strip(m.folder) + ": " + names(m))
		r.push("fallback " + [missing, afile].map(m => m.status + " " + (String(m.folder) === String(bare.folder)) + " " + (m.count === bare.count)).join(", "))
		r.push("root parent [" + rt.parentFolder + "] " + (rt.count > 3))
		for (let i = 0; i < hidden.count; i++) r.push([hidden.get(i, "fileName"), hidden.get(i, "fileBaseName"), hidden.get(i, "fileSuffix"), hidden.get(i, "fileIsDir") ? "-" : hidden.get(i, "fileSize"), strip(hidden.get(i, "fileUrl"))].join(" | "))
		for (let i = 0; i < 2; i++) r.push(["fileName", "filePath", "fileBaseName", "fileSuffix"].map(k => strip(dots.get(i, k))).join(" | "))
		r.push("slash path " + strip(slash.get(2, "filePath")) + " " + strip(slash.get(2, "fileUrl")))
		r.push("rep " + rep.count + " " + (rep.itemAt(0) ? rep.itemAt(0).t : "none"))
		r.push("get " + [dflt.get(-1, "fileName"), dflt.get(999, "fileName"), dflt.get(0, "nope"), dflt.get(0, ""), dflt.isFolder(-1), dflt.isFolder(999)].map(x => String(x)).join(" "))
		r.push("indexOf " + [dflt.indexOf(root.base + "/a.txt"), dflt.indexOf(root.base + "/nope"), dflt.indexOf(root.base + "/sub"), dflt.indexOf(root.base + "/.hidden"), dflt.indexOf(""), dflt.indexOf(dflt.get(3, "fileUrl"))])
		// changes on a live model
		dflt.sortReversed = true
		first.showHidden = true
		filt.nameFilters = []
		size.folder = Qt.resolvedUrl("folder/sub")
		icase.folder = Qt.resolvedUrl("folder/gone")
		root.results = r
		root.log = []
	} }
	Timer { interval: 520; running: true; onTriggered: {
		let r = root.results
		r.push("log2 " + root.log.join(", "))
		for (const [n, m] of Object.entries({dflt, first, filt, size, icase})) r.push(n + " " + m.count + " s" + m.status + ": " + names(m))
		root.results = r
	} }
}
