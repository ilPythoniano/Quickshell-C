import QtQml
import Quickshell.Io

// Driven by tests/test_file.c, which sets `dir` and calls step(n), letting the loop run after each step.
QtObject {
	id: root
	property string dir
	property var results: []
	property int checks: 0
	property int steps: 9
	property var log: []
	property var binds: ({ n: 0 }) // an object, so that counting is not a dependency
	property string bound: { binds.n++; return async.text(); }
	property string early: blocking.text()
	property string lazyBound: lazy.text()
	function eq(name, got, want) {
		checks++;
		const g = JSON.stringify(got), w = JSON.stringify(want);
		if (g !== w) results = results.concat([name + ": got " + g.slice(0, 200) + ", want " + w]);
	}
	function take() { const l = log; log = []; return l; }
	function bytes(b) { return Array.from(new Uint8Array(b)); }

	property FileView async: FileView {
		path: root.dir + "/a.txt"
		onLoaded: root.log.push("loaded")
		onLoadedChanged: root.log.push("loadedChanged " + loaded)
		onTextChanged: root.log.push("text")
		onDataChanged: root.log.push("data")
		onLoadFailed: error => root.log.push("loadFailed " + error)
		onSaved: root.log.push("saved")
		onSaveFailed: error => root.log.push("saveFailed " + error)
	}
	property FileView blocking: FileView {
		blockLoading: true
		path: "file://" + root.dir + "/a.txt"
	}
	property FileView lazy: FileView {
		preload: false
		path: root.dir + "/a.txt"
	}
	property FileView out: FileView {
		printErrors: false
		onLoadFailed: error => root.log.push("loadFailed " + error)
		onSaved: root.log.push("saved")
		onSaveFailed: error => root.log.push("saveFailed " + error)
	}
	property int changes: 0
	property FileView watched: FileView {
		path: root.dir + "/w.txt"
		watchChanges: true
		onFileChanged: { root.changes++; reload(); }
	}
	property string watchedText: watched.text()
	property FileView chain: FileView {
		property int n: 0
		path: root.dir + "/chain.txt"
		printErrors: false
		onSaved: if (n < 3) setText("n" + ++n)
	}

	property FileView hop: FileView {
		path: root.dir + "/hop1"
		printErrors: false
		onSaved: reload()
	}
	property FileView literal: FileView {
		path: "/proc/self/stat"
		preload: false
	}

	function step(n) {
		switch (n) {
		case 0:
			eq("defaults", [async.preload, async.blockLoading, async.blockAllReads, async.printErrors, async.atomicWrites,
				async.blockWrites, async.watchChanges, async.adapter], [true, false, false, true, true, false, false, null]);
			eq("blocking read in the first binding", early, "hello è\n");
			eq("async not loaded yet", [bound, async.loaded], ["", false]);
			eq("no signals yet", take().filter(x => x !== "text" && x !== "data"), []);
			break;
		case 1:
			eq("binding on text()", [bound, async.loaded, async.text()], ["hello è\n", true, "hello è\n"]);
			eq("load signals", take(), ["loadedChanged true", "data", "text", "loaded"]);
			eq("lazy binding", lazyBound, "hello è\n");
			eq("data()", bytes(async.data()), [104, 101, 108, 108, 111, 32, 195, 168, 10]);
			async.setText("one");
			eq("setText is deferred", [async.text(), take()], ["hello è\n", []]);
			async.setText("one");
			async.setText("two");
			eq("a second write finishes the first", [async.text(), take()], ["one", ["data", "text", "saved"]]);
			eq("waitForJob", [async.waitForJob(), async.waitForJob(), async.text(), bound], [true, false, "two", "two"]);
			eq("save signals", take(), ["data", "text", "saved"]);
			async.setText("two");
			eq("unchanged text is not written", async.waitForJob(), false);
			binds.n = 0;
			async.setData(new Uint8Array([9, 0, 255, 7]).subarray(1, 3));
			break;
		case 2:
			eq("setData", [bytes(async.data()), binds.n], [[0, 255], 1]);
			async.setData(new Uint8Array([65, 66]).buffer);
			async.waitForJob();
			eq("setData with a buffer", async.text(), "AB");
			async.setText("");
			async.waitForJob();
			eq("empty", [async.text(), bytes(async.data()), async.loaded], ["", [], true]);
			let threw = false;
			try { async.setData(5); } catch (e) { threw = true; }
			eq("setData(5)", threw, true);
			take();
			async.path = root.dir + "/missing";
			async.printErrors = false;
			break;
		case 3:
			eq("missing", [take(), async.loaded, async.text()], [["loadedChanged false", "data", "text", "loadFailed 2"], false, ""]);
			eq("toString", [0, 1, 2, 3, 4, 9].map(e => FileViewError.toString(e)), ["Success", "An unknown error has occurred",
				"The specified file does not exist", "Permission denied", "The specified path was not a file", "Invalid error"]);
			eq("enum", [FileViewError.Success, FileViewError.Unknown, FileViewError.FileNotFound, FileViewError.PermissionDenied,
				FileViewError.NotAFile], [0, 1, 2, 3, 4]);
			out.blockAllReads = true;
			out.blockWrites = true;
			for (const [f, e] of [["secret", 3], ["fifo", 4], ["sub", 4], ["big", 1]]) {
				out.path = root.dir + "/" + f;
				eq("read " + f, [out.text(), out.waitForJob(), take()], ["", false, ["loadFailed " + e]]);
			}
			for (const [f, e] of [["secret", 3], ["readonly", 3], ["fifo", 4], ["sub", 4], ["locked/new", 1], ["locked/x/new", 3]]) {
				out.path = root.dir + "/" + f;
				out.waitForJob();
				take();
				out.setText("x");
				eq("write " + f, take(), ["saveFailed " + e]);
			}
			out.path = "/proc/self/stat";
			eq("proc", out.text().length > 20, true);
			take();
			for (const [f, t] of [["new", "n"], ["deep/er/new", "d"], ["mode", "m"], ["link", "l"], ["dangling", "g"]]) {
				out.path = root.dir + "/" + f;
				out.waitForJob();
				take();
				out.setText(t);
				eq("write " + f, [take(), out.text()], [["saved"], t]);
			}
			out.atomicWrites = false;
			out.setText("plain");
			eq("plain write", take(), ["saved"]);
			out.path = "";
			eq("no path", [out.text(), out.loaded], ["", false]);
			chain.setText("n0");
			hop.setText("x");
			hop.path = root.dir + "/w.txt";
			break;
		case 4:
			eq("writes from onSaved", [chain.n, chain.text()], [3, "n3"]);
			eq("path changed while a handler reloads", hop.text(), "w0");
			eq("preload: false after the path", literal.loaded, false);
			eq("watched", [watchedText, changes], ["w0", 0]);
			break; // the driver replaces w.txt
		case 5:
			eq("replaced by rename", [watchedText, changes > 0], ["w1", true]);
			changes = 0;
			break; // replaced again, written in place
		case 6:
			eq("written in place after a rename", [watchedText, changes > 0], ["w2", true]);
			watched.printErrors = false;
			break; // removed
		case 7:
			eq("removed", [watchedText, watched.loaded], ["", false]);
			break; // created again
		case 8:
			eq("created", [watchedText, watched.loaded], ["w3", true]);
			changes = 0;
			watched.watchChanges = false;
			break;
		}
	}
}
