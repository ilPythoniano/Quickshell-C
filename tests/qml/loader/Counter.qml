import QtQuick
import "own.js" as Own
import "count.js" as Lib
Item {
	id: owner
	property string name
	property string colour: "red"
	property int mine: Own.next()
	property int ours: Lib.next()
	property string text: Own.label()
	property Component part: Item { property int more: Own.next() }
}
