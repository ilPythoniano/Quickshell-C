import QtQuick
Item {
	property Item at: Item { component Deep: Item { property string v: "deep" } property string u: "u" }
	property var made: Component { Deep { } }
}
