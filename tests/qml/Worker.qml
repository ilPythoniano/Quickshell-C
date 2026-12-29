// run: 2000
import QtQuick

Item {
	id: root
	property var results: []
	property int many: 0
	property bool ordered: true
	function show(v) { return v === undefined ? "undefined" : v instanceof Date ? "date " + v.getTime() : v instanceof RegExp ? "re " + v : Array.isArray(v) ? "[" + v.map(show).join(", ") + "]" : v !== null && typeof v === "object" ? "{" + Object.keys(v).map(k => k + ": " + show(v[k])).join(", ") + "}" : typeof v + " " + v }
	WorkerScript {
		id: w
		source: "WorkerJob.js"
		onReadyChanged: root.results.push("ready " + ready)
		onSourceChanged: root.results.push("source " + String(source).split("/").pop())
		onMessage: m => {
			if (m && m.op === "many") {
				if (m.i !== root.many) root.ordered = false
				if (++root.many === 3000) root.results.push("many " + root.ordered)
			} else root.results.push(root.show(m))
			if (m && m.op === "env") source = "WorkerOther.js", sendMessage({ op: "x" })
		}
	}
	WorkerScript { id: mod; source: "WorkerMod.mjs"; onMessage: m => later.text = m }
	WorkerScript { id: none; onMessage: m => root.results.push("never") }
	QtObject { id: later; property string text }
	Component.onCompleted: {
		results.push("at start " + w.ready + " " + none.ready)
		w.sendMessage({ op: "sum", n: 100000 })
		w.sendMessage({ op: "kinds", list: [1, 0.5, "éz", true, null, undefined, NaN, -Infinity, new Date(86400000), /a+/gi, [1, [2]], { a: { b: [] } }] })
		for (let v of [5, "text", null, undefined, [1, 2], {}]) w.sendMessage({ op: "plain", value: v })
		w.sendMessage({ op: "throw" })
		w.sendMessage({ op: "many", n: 3000 })
		w.sendMessage({ op: "env" })
		mod.sendMessage({ n: 14 })
	}
	Timer { interval: 1500; running: true; onTriggered: root.results.push(later.text, "count " + root.many) }
}
