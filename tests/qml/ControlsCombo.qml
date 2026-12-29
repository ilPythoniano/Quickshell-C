// run: 700
import QtQuick
import QtQuick.Controls.Fusion
Item {
	id: top
	width: 800
	height: 600
	property var results: []
	property var log: []
	property var items: ["a", "b", "c"]
	function flush(n) { results.push(n + ": " + log.join("; ")); log = [] }
	function say(c, n) { results.push(n + " " + JSON.stringify([c.count, c.currentIndex, c.currentText, c.displayText, c.currentValue === undefined ? "undef" : typeof c.currentValue === "object" ? "obj" : c.currentValue, c.highlightedIndex])) }
	ListModel { id: lm; ListElement { name: "one"; key: 10 } ListElement { name: "two"; key: 20 } ListElement { name: "three"; key: 30 } }
	ListModel { id: single; ListElement { name: "solo" } }
	ListModel { id: empty }
	ComboBox { id: none }
	ComboBox { id: arr; model: top.items
		onActivated: i => top.log.push("activated " + i)
		onHighlighted: i => top.log.push("highlighted " + i)
		onCurrentIndexChanged: top.log.push("index " + currentIndex)
 }
	ComboBox { id: num; x: 200; y: 100; model: 4; currentIndex: 2 }
	ComboBox { id: objs; model: [{ text: "x", value: "vx" }, { text: "y", value: "vy" }]; textRole: "text"; valueRole: "value"; currentIndex: 1 }
	ComboBox { id: lst; model: lm; textRole: "name"; valueRole: "key" }
	ComboBox { id: solo; model: single }
	ComboBox { id: unset; model: ["p", "q"]; currentIndex: -1; displayText: "pick: " + currentText }
	ComboBox { id: late; model: empty; textRole: "name" }
	ComboBox { id: big; model: ["Alpha", "Beta", "alphabet"]; padding: 3; spacing: 5; font.pixelSize: 20 }
	ComboBox { id: low; x: 300; y: 570; width: 150; height: 24; model: 3 }
	ComboBox { id: full; x: 500; y: 200; model: 100 }
	ComboBox { id: custom; x: 40; y: 300; width: 90; height: 30; model: ["k", "l"]
		contentItem: Text { text: custom.displayText; leftPadding: 7 }
		background: Rectangle { implicitWidth: 77; implicitHeight: 33 }
		indicator: Rectangle { implicitWidth: 9; implicitHeight: 8; width: 9; height: 8 }
		delegate: ItemDelegate { required property var modelData; required property int index; width: custom.width; height: 25; text: modelData; highlighted: custom.highlightedIndex === index }
		popup: Popup {
			y: custom.height
			width: custom.width
			implicitHeight: contentItem.implicitHeight + 4
			padding: 2
			contentItem: ListView { clip: true; implicitHeight: contentHeight; model: custom.popup.visible ? custom.delegateModel : null; currentIndex: custom.highlightedIndex }
			background: Rectangle { border.color: "red" }
		}
	}
	function at(q) { let m = q.contentItem.mapToItem(top, 0, 0); return Math.round(m.x) + "," + Math.round(m.y) + " " + q.contentItem.width + "x" + q.contentItem.height }
	Timer { interval: 60; running: true; onTriggered: {
		flush("load")
		say(none, "none"); say(arr, "arr"); say(num, "num"); say(objs, "objs"); say(lst, "lst"); say(solo, "solo"); say(unset, "unset"); say(late, "late")
		results.push("defaults " + [arr.down, arr.pressed, arr.editable, arr.flat, arr.padding, arr.spacing, arr.leftPadding, arr.rightPadding, arr.topPadding, arr.textRole, arr.valueRole, arr.focusPolicy, arr.popup.closePolicy, arr.popup.padding, arr.popup.topMargin, arr.popup.visible])
		results.push("sizes " + [arr.implicitWidth, arr.implicitHeight, arr.indicator.width, arr.contentItem.width, arr.contentItem.height, arr.indicator.x, big.leftPadding, big.rightPadding, custom.implicitWidth, custom.implicitHeight, custom.rightPadding, custom.contentItem.width])
		results.push("parts " + [arr.indicator.parent === arr, custom.indicator.parent === custom, arr.contentItem.parent === arr, custom.popup.parent === custom])
		results.push("find " + [arr.find("b"), arr.find("B"), arr.find("z"), big.find("alpha", 0), big.find("alph", 18), big.find("ET", 1), big.find("bet", 3), big.find("BETA", 8), num.find("3")])
		results.push("textAt " + JSON.stringify([arr.textAt(1), arr.textAt(9), arr.textAt(-1), lst.textAt(2), num.textAt(0), objs.textAt(0)]))
		results.push("value " + [objs.indexOfValue("vx"), objs.indexOfValue("no"), lst.indexOfValue(30), objs.valueAt(1), lst.valueAt(0), arr.indexOfValue("c"), num.indexOfValue(2)])
		arr.incrementCurrentIndex(); arr.incrementCurrentIndex(); arr.incrementCurrentIndex(); arr.decrementCurrentIndex()
		flush("steps")
		top.items = ["d", "e"]
		flush("model"); say(arr, "arr")
		arr.currentIndex = 1; flush("assign")
		top.items = []; flush("emptied"); say(arr, "arr")
		lm.remove(0); say(lst, "removed")
		lm.setProperty(0, "name", "TWO"); say(lst, "renamed")
		lm.append({ name: "four", key: 40 }); say(lst, "appended")
		empty.append({ name: "first" }); say(late, "filled")
		lm.clear(); say(lst, "cleared")
		num.popup.open(); low.popup.open(); full.popup.open(); custom.popup.open()
	} }
	Timer { interval: 400; running: true; onTriggered: {
		say(num, "open")
		results.push("down " + [num.down, num.pressed, num.popup.visible, num.popup.closePolicy, custom.popup.closePolicy])
		results.push("num " + at(num.popup)); results.push("low " + at(low.popup)); results.push("full " + at(full.popup)); results.push("custom " + at(custom.popup))
		results.push("entries " + [num.popup.contentItem.count, custom.popup.contentItem.count, custom.popup.contentItem.itemAtIndex(1).text, custom.popup.contentItem.itemAtIndex(1).width, num.popup.contentItem.itemAtIndex(1).height, num.popup.contentItem.itemAtIndex(3).text, num.popup.contentItem.itemAtIndex(2).font.bold, num.popup.contentItem.itemAtIndex(2).highlighted])
		num.popup.close(); say(num, "closing")
	} }
}
