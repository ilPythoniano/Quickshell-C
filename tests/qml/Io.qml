import QtQml
import Quickshell.Io

QtObject {
	id: root
	property var results: []
	property int checks: 0
	property int pending: 11
	property var lines: []
	property string bound: big.text.length + ""
	property int retries: 0
	property bool bad: false
	property string joined: ""
	property int again: 0
	function eq(name, got, want) {
		checks++;
		const g = JSON.stringify(got), w = JSON.stringify(want);
		if (g !== w) results = results.concat([name + ": got " + g.slice(0, 200) + ", want " + w]);
	}
	function done() { pending--; }

	property Process split: Process {
		command: ["printf", "a\\n\\nb\\nc"]
		running: true
		stdout: SplitParser { onRead: data => root.lines.push(data) }
		onStarted: { root.eq("started running", running, true); root.eq("pid", processId > 0, true); }
		onExited: (code, status) => {
			root.eq("lines", root.lines, ["a", "", "b", "c"]);
			root.eq("exit", [code, status, running, processId], [0, 0, false, null]);
			root.done();
		}
	}
	property Process fail: Process {
		command: ["sh", "-c", "echo oops >&2; exit 3"]
		running: true
		stderr: StdioCollector { id: errs }
		onExited: (code, status) => { root.eq("exit 3", [code, status, errs.text], [3, 0, "oops\n"]); root.done(); }
	}
	property Process cat: Process {
		command: ["cat"]
		running: true
		stdinEnabled: true
		stdout: StdioCollector { id: cats }
		onStarted: { write("h\u00e9\n"); write("x".repeat(300000)); stdinEnabled = false; }
		onExited: code => { root.eq("cat", [code, cats.text.length, cats.text.slice(0, 3), cats.data.byteLength], [0, 300003, "h\u00e9\n", 300004]); root.done(); }
	}
	property Process env: Process {
		command: ["/bin/sh", "-c", "echo \"$FOO|$QS_IO_KEEP|$QS_IO_DROP|$(pwd)\""]
		clearEnvironment: true
		environment: ({ FOO: "a b;$x", QS_IO_KEEP: null })
		workingDirectory: "/usr/../"
		running: true
		stdout: StdioCollector { onStreamFinished: { root.eq("env", text, "a b;$x|kept||/\n"); root.done(); } }
	}
	property Process killed: Process {
		command: ["sleep", "60"]
		running: true
		onStarted: signal(9)
		onExited: (code, status) => { root.eq("killed", [code, status], [9, 1]); root.done(); }
	}
	property Process missing: Process {
		command: ["/nonexistent/program"]
		running: true
		onStarted: root.bad = true
		onExited: root.bad = true
		onRunningChanged: {
			if (running) return;
			if (++root.retries < 4) running = true;
			else { root.eq("missing", root.bad, false); root.done(); }
		}
	}
	property Process huge: Process {
		command: ["sh", "-c", "head -c 5242880 /dev/zero | tr '\\0' x"]
		running: true
		stdout: StdioCollector { id: big }
		onExited: { root.eq("5 MB", [big.text.length, root.bound], [5242880, "5242880"]); root.done(); }
	}
	property Process grandchild: Process {
		property double t0: Date.now()
		command: ["sh", "-c", "sleep 2 & echo hi"]
		running: true
		stdout: StdioCollector { id: hi }
		onExited: { root.eq("grandchild", [hi.text, Date.now() - t0 < 1500], ["hi\n", true]); root.done(); }
	}
	property Process twice: Process {
		command: ["sleep", "60"]
		running: true
		stdout: StdioCollector { id: two }
		onStarted: if (root.again++ === 0) exec(["echo", "two"])
		onExited: code => { if (root.again === 2) { root.eq("exec", [code, two.text], [0, "two\n"]); root.done(); } }
	}
	property Process utf8: Process {
		command: ["sh", "-c", "printf '\\303'; sleep 0.1; printf '\\251'"]
		running: true
		stdout: SplitParser { splitMarker: ""; onRead: data => root.joined += data }
		onExited: { root.eq("utf8", root.joined, "\u00e9"); root.done(); }
	}
	property Process live: Process {
		property int n: 0
		command: ["sh", "-c", "echo 1; sleep 0.1; echo 2"]
		running: true
		stdout: StdioCollector { id: lv; waitForEnd: false; onDataChanged: root.live.n++ }
		onExited: { root.eq("live", [lv.text, n], ["1\n2\n", 2]); root.done(); }
	}
	// Driven by test_io.c.
	property Process closer: Process { command: ["sh", "-c", "exec 0<&-; sleep 0.4"]; stdinEnabled: true }
	property Process deaf: Process { command: ["sleep", "60"]; stdinEnabled: true }
	property SplitParser victimOut: SplitParser {}
	property Process victim: Process { command: ["sh", "-c", "echo a; echo b; sleep 60"]; stdout: root.victimOut }
}
