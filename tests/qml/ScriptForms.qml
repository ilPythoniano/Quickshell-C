// Ways to write code that real configurations use.
import QtQuick
Item {
	id: root
	property var results: []
	property var absent: null
	property string over: "one
  two" + "\
three"
	property string slashes: "ab\\
c"
	signal hint(string s)
	function half(i) { return Math.floor(i++ / 2) + "," + Math.floor(i-- / 2) + "/" }
	function inner(a) {
		return `n${a++ / 2}m` + `x${a /* don't { */}y` + `z${a // it's `
			+ 1}` + `${["\"", "b"].map(x => { return /"/.test(x) })} ${typeof /'/} ${{ q: `${a / 2}` }.q}`
	}
	function present(x) { return this === root ? "root" + x : "other" }
	function markup(s) {
		return `<a href="${s.replace(/&/g, "&amp;").replace(/"/g, '&quot;')}">${s.length / 2 / 1}</a>`
	}
	function shell(dir) {
		switch (dir) {
		case "a":
			return [`mkdir '${dir}' && \
				x="$(date '+%Y')" && \
				cd ${dir}`]
			break
		case "b":
			return `sed 's/\\+$/\\n/' ${`nested ${"}"} /`}`
		}
		const n = 4
		return n / 2
	}
	function maybe(f) { f?.(); absent?.(1); absent?.x.y(2); return [present?.(1), root.absent?.(1), root.present?.(3)] }
	Component.onCompleted: {
		results.push(JSON.stringify(over))
		results.push(JSON.stringify(slashes), half(7), inner(4))
		results.push(markup('a&"b'))
		results.push(JSON.stringify(shell("a")).replace(/\\t/g, " "), shell("b"), String(shell("c")))
		results.push(String(maybe(null)))
		absent?.(1)
		const g = present?.(2)
		results.push(g)
		if (g) hint?.("x")
	}
	onHint: s => { absent?.(s); results.push("hint " + s) }
}
