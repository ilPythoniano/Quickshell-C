import QtQuick
import QtQml.Models
// One call, one change: everybody sees all the new rows at once.
Item {
	id: root
	property var results: []
	width: 200; height: 200
	ListModel { id: m; onCountChanged: root.results.push("count " + count) }
	Repeater { id: rep; model: m; delegate: Item { required property string t; required property int index; Component.onCompleted: root.results.push("made " + index + t + " of " + m.count) } onCountChanged: root.results.push("rep " + count) }
	ItemSelectionModel { id: sel; model: m }
	Component.onCompleted: {
		m.append([{ t: "a" }, { t: "b" }])
		results.push("--")
		m.append({ t: "z" })
		results.push("--")
		sel.select(m.index(1, 0), ItemSelectionModel.Select)
		m.insert(1, [{ t: "c" }, { t: "d" }, { t: "e" }])
		results.push("sel " + sel.selectedIndexes.map(i => i.row))
		results.push("--")
		results.push("end " + m.count)
	}
}
