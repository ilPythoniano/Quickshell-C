import QtQuick
import "parts"
Item {
	id: outside
	property var results: []
	Counter { id: bare }
	Counter { id: more; property int extra: 1; function both() { return extra + bump() + " " + typeof hidden } }
	property int early: late.width; property int again: early + 1 // same line on purpose
	Item { id: late; width: 12 }
	Panel { id: pan; width: 30; Rectangle { id: inner; width: parent.width } }
	Component.onCompleted: {
		results.push(pan.boxed.children.length + " " + pan.children.length + " " + inner.width + " " + (inner.parent === pan.boxed) + " " + typeof Qt.application.font.family)
		results.push(bare.where() + " " + bare.bump() + " " + bare.log)
		results.push(more.where() + " " + more.both() + " " + more.log)
		results.push(early + " " + again)
		try { null.x } catch (e) { results.push("line " + e.lineNumber) }
	}
}
