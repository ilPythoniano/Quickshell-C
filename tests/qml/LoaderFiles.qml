// Imports, scripts, qmldir files and enums as real configurations write them.
import QtQuick
import "loader"
import "loader" as L
import "loader/maps"
import "loader/maps" as M
import "loader/count.js" as Lib
import "loader/self.js" as Self
Item {
	id: root
	property var results: []
	Counter { id: a; name: "a" }
	Counter { id: b; name: "b"; colour: "blue" }
	Thing { id: thing }
	L.Base.Plain { id: plain }
	Base.Plain { id: plain2 }
	Holder { id: holder }
	Component.onCompleted: {
		results.push("own " + a.mine + b.mine + " part " + a.part.createObject(a).more + " again " + b.part.createObject(b).more)
		results.push("text " + a.text + " " + b.text)
		results.push("shared " + [a.ours, b.ours].sort() + " " + Lib.next())
		results.push("chain " + Lib.tagged("x"))
		results.push("self " + Self.known)
		results.push("map " + thing.v)
		results.push("inline " + plain.v + " " + plain2.v)
		results.push("deep " + holder.made.createObject(root).v)
		results.push("enums " + [Der.Green, Der.Col.Blue, L.Der.Blue, L.Der.Col.Red, Only.Two, Only.Kind.One])
		Only.hits++
		M.Only.hits++
		results.push("singleton " + Only.hits)
		try { Only.destroy(); results.push("destroyed") } catch (e) { results.push(String(e)) }
		results.push("tools " + Tools.twice(4) + " " + M.Tools.twice(5))
	}
}
