import QtQuick
import QtQuick.Dialogs

Item {
	id: root
	property var results: []
	property var log: []
	function put(n, v) { results.push(n + "=" + (typeof v === "string" ? v : v === undefined ? "undefined" : typeof v === "object" && v !== null && v.length !== undefined ? "[" + Array.from(v).map(String).join("|") + "]" : String(v))) }
	function dump(n, o, names) { for (let k of names) put(n + "." + k, o[k]) }
	readonly property var common: ["title", "modality", "visible", "result", "flags", "options"]
	FileDialog { id: f; onSelectedFileChanged: root.log.push("selectedFile"); onSelectedFilesChanged: root.log.push("selectedFiles"); onCurrentFileChanged: root.log.push("currentFile"); onCurrentFolderChanged: root.log.push("currentFolder"); onNameFiltersChanged: root.log.push("nameFilters"); onFileModeChanged: root.log.push("fileMode"); onDefaultSuffixChanged: root.log.push("suffix"); onAcceptLabelChanged: root.log.push("acceptLabel"); onTitleChanged: root.log.push("title"); onResultChanged: root.log.push("result " + result); onAccepted: root.log.push("accepted"); onRejected: root.log.push("rejected") }
	FileDialog { id: g; fileMode: FileDialog.SaveFile; title: "Save"; nameFilters: ["Images (*.png *.jpg)", "All files (*)"]; selectedNameFilter.index: 1; defaultSuffix: "png"; acceptLabel: "Go"; rejectLabel: "No"; currentFolder: "file:///tmp"; options: FileDialog.DontConfirmOverwrite | FileDialog.HideNameFilterDetails; modality: Qt.ApplicationModal }
	FolderDialog { id: d }
	FolderDialog { id: e; title: "Pick"; currentFolder: "file:///usr"; options: FolderDialog.DontResolveSymlinks; onSelectedFolderChanged: root.log.push("selectedFolder"); onCurrentFolderChanged: root.log.push("folder") }
	MessageDialog { id: m; onTextChanged: root.log.push("text"); onButtonsChanged: root.log.push("buttons") }
	MessageDialog { id: n; title: "T"; text: "a"; informativeText: "b"; detailedText: "c"; buttons: MessageDialog.Yes | MessageDialog.No }
	ColorDialog { id: c; onSelectedColorChanged: root.log.push("color") }
	ColorDialog { id: h; selectedColor: "#80ff0000"; options: ColorDialog.ShowAlphaChannel | ColorDialog.NoButtons; title: "Hue" }
	Component.onCompleted: {
		let files = common.concat(["fileMode", "selectedFile", "selectedFiles", "currentFile", "currentFiles", "nameFilters", "defaultSuffix", "acceptLabel", "rejectLabel"])
		dump("f", f, files)
		dump("g", g, files.filter(k => k !== "currentFile" && k !== "currentFiles" && k !== "selectedFile" && k !== "selectedFiles"))
		put("folder", f.currentFolder.toString().startsWith("file:///"))
		for (let o of [f, g]) dump("filter", o.selectedNameFilter, ["index", "name", "extensions", "globs"])
		g.selectedNameFilter.index = 0
		dump("filter", g.selectedNameFilter, ["index", "name", "extensions", "globs"])
		g.selectedNameFilter.index = 7
		dump("filter7", g.selectedNameFilter, ["index", "name"])
		for (let o of [d, e]) dump("d", o, common.concat(["selectedFolder", "acceptLabel", "rejectLabel"]))
		put("e.folder", e.currentFolder)
		for (let o of [m, n]) dump("m", o, common.slice(0, 5).concat(["text", "informativeText", "detailedText", "buttons"]))
		for (let o of [c, h]) dump("c", o, common.concat(["selectedColor"]))
		put("mode", [FileDialog.OpenFile, FileDialog.OpenFiles, FileDialog.SaveFile])
		put("code", [FileDialog.Rejected, FileDialog.Accepted, FolderDialog.Accepted, MessageDialog.Accepted, ColorDialog.Accepted])
		put("fopt", ["DontResolveSymlinks", "DontConfirmOverwrite", "DontUseNativeDialog", "ReadOnly", "HideNameFilterDetails", "ShowDirsOnly", "DontUseCustomDirectoryIcons"].map(k => k + ":" + FileDialog[k] + ":" + FolderDialog[k]))
		put("copt", ["ShowAlphaChannel", "NoButtons", "NoEyeDropperButton", "DontUseNativeDialog"].map(k => k + ":" + ColorDialog[k]))
		put("btn", ["NoButton", "Ok", "Save", "SaveAll", "Open", "Yes", "YesToAll", "No", "NoToAll", "Abort", "Retry", "Ignore", "Close", "Cancel", "Discard", "Help", "Apply", "Reset", "RestoreDefaults"].map(k => k + ":" + MessageDialog[k]))
		put("role", ["InvalidRole", "AcceptRole", "RejectRole", "DestructiveRole", "ActionRole", "HelpRole", "YesRole", "NoRole", "ResetRole", "ApplyRole"].map(k => k + ":" + MessageDialog[k]))
		log = []
		f.title = "x"; f.fileMode = FileDialog.OpenFiles; f.defaultSuffix = ".txt"; f.acceptLabel = "ok"
		f.nameFilters = ["Text (*.txt *.md)", "*.c", "Odd name"]
		put("suffix", f.defaultSuffix)
		dump("f3", f.selectedNameFilter, ["index", "name", "extensions", "globs"])
		f.selectedNameFilter.index = 1
		dump("f3", f.selectedNameFilter, ["index", "name", "extensions", "globs"])
		f.selectedNameFilter.index = 2
		dump("f3", f.selectedNameFilter, ["index", "name", "extensions", "globs"])
		f.selectedFile = "file:///tmp/a%20b.txt"
		dump("sel", f, ["selectedFile", "selectedFiles", "currentFile"])
		f.currentFolder = "file:///usr/lib"
		put("cur", f.currentFolder)
		e.selectedFolder = "file:///usr/share"; e.currentFolder = "file:///tmp"
		dump("e", e, ["selectedFolder", "currentFolder"])
		m.text = "z"; m.buttons = MessageDialog.Ok | MessageDialog.Cancel
		put("m.buttons", m.buttons)
		c.selectedColor = "red"
		put("c.color", c.selectedColor)
		put("log", log); log = []
		f.accept(); put("accept", log); put("result", f.result); log = []
		f.reject(); put("reject", log); put("result", f.result); log = []
		f.done(1); f.done(5); put("done", log); put("result", f.result); log = []
		f.close(); put("close", log)
	}
}
