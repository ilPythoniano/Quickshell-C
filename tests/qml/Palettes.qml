import QtQuick
import QtQuick.Controls
Item {
	id: root
	property var results: []
	Item { id: a; palette.window: "#112233"; Item { id: b; Rectangle { id: r; color: palette.window } } }
	Item { id: d; palette { button: "red"; disabled.button: "blue"; active.text: "#010203" } }
	Item { id: e; enabled: false; palette.link: "green" }
	SystemPalette { id: sp }
	function all(p) { return ["window","windowText","base","alternateBase","text","button","buttonText","light","midlight","mid","dark","shadow","highlight","highlightedText","link","linkVisited","toolTipBase","toolTipText","brightText","placeholderText","accent"].map(k => k + "=" + p[k]).join(" ") }
	Component.onCompleted: {
		results.push(all(root.palette), all(root.palette.active), all(root.palette.inactive), all(root.palette.disabled), all(sp))
		results.push(String(b.palette.window), String(r.color), String(b.palette.active.window), String(b.palette.disabled.window))
		results.push(String(d.palette.button), String(d.palette.active.button), String(d.palette.disabled.button), String(d.palette.inactive.button), String(d.palette.text), String(d.palette.inactive.text))
		results.push(String(e.palette.link), String(e.palette.text), String(e.palette.windowText))
		a.palette.window = "#445566"
		results.push(String(b.palette.window), String(r.color), String(a.palette.inactive.window))
		e.enabled = true
		results.push(String(e.palette.text))
		results = results.slice()
	}
}
