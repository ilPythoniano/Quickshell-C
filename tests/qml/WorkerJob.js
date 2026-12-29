var count = 0
function kind(v) { return v === undefined ? "undefined" : v === null ? "null" : v instanceof Date ? "date" : Array.isArray(v) ? "array" : v instanceof RegExp ? "regexp" : typeof v }
WorkerScript.onMessage = function (m) {
	count++
	if (m.op === "sum") {
		let s = 0
		for (let i = 0; i < m.n; i++) s += i
		WorkerScript.sendMessage({ op: "sum", value: s, count: count })
	} else if (m.op === "kinds") {
		WorkerScript.sendMessage({ op: "kinds", list: m.list.map(kind).join(), back: m.list })
	} else if (m.op === "plain") {
		WorkerScript.sendMessage(m.value)
	} else if (m.op === "many") {
		for (let i = 0; i < m.n; i++) WorkerScript.sendMessage({ op: "many", i: i })
	} else if (m.op === "throw") {
		null.x
	} else if (m.op === "env") {
		WorkerScript.sendMessage({ op: "env", text: [typeof console, typeof console.log, typeof Qt, typeof WorkerScript, typeof setTimeout, typeof root].join() })
	}
}
