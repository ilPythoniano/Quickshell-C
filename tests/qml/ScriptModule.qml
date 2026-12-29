// Scripts named in a qmldir, plain and through the alias of the import.
import QtQuick
import "loader/scripts" as M
import "loader/scripts"
Item {
	property var results: []
	M.Thing { id: a } M.Thing { id: b }
	Component.onCompleted: {
		results.push([typeof M.Tools, typeof Tools, typeof M.Lib, typeof Lib].join(" "));
		try { results.push([Tools.twice(1), Tools.bump(), Lib.twice(1), Lib.bump()].join(" ")) } catch (e) { results.push("plain " + e) }
		try { results.push([M.Lib.twice(1), M.Lib.bump()].join(" ")) } catch (e) { results.push("mlib " + e) }
		try { results.push([M.Tools.twice(1), M.Tools.bump(), Tools.n].join(" ")) } catch (e) { results.push("mtools " + e) }
		results.push([a.v, b.v].join(" "))
	}
}
