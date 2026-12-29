// run: 5200
import QtQuick
import QtQuick.Controls

Item {
	id: root
	width: 640
	height: 480
	property var results: []
	property var log: []
	property int step: 0
	function say(...a) { results.push(a.join(" ")) }
	function events() { let l = log.join(); log = []; return l }
	component Part: Rectangle { property string name; height: 40 }
	SwipeDelegate {
		id: both
		width: 200
		height: 40
		text: "both"
		swipe.left: Part { width: 80; name: "left" }
		swipe.right: Part { width: 60; name: "right"; anchors.right: parent.right }
		swipe.onCompleted: root.log.push("completed")
		swipe.onOpened: root.log.push("opened")
		swipe.onClosed: root.log.push("closed")
	}
	SwipeDelegate { id: behind; y: 50; width: 200; height: 40; swipe.behind: Part { width: 200; name: "behind" } }
	SwipeDelegate { id: none; y: 100; width: 200; height: 40 }
	SwipeDelegate { id: off; y: 150; width: 200; height: 40; swipe.enabled: false; swipe.left: Part { width: 80; name: "off" } }
	function item(i) { return i ? i.name + ":" + [i.x, i.visible, i.z].join(":") : "-" }
	function state(n, d) {
		let s = d.swipe
		say(n, s.position, s.complete, item(s.leftItem), item(s.rightItem), item(s.behindItem), "content", d.contentItem.x, d.contentItem.width, "background", d.background.x, d.background.width, events())
	}
	property var steps: [
		() => { say("sides", SwipeDelegate.Left, SwipeDelegate.Right, both.swipe.enabled, off.swipe.enabled); state("start", both); both.swipe.open(SwipeDelegate.Left); off.swipe.open(SwipeDelegate.Left) },
		() => { state("left", both); state("off", off); both.swipe.close() },
		() => { state("closed", both); both.swipe.open(SwipeDelegate.Right); behind.swipe.open(SwipeDelegate.Right); none.swipe.open(SwipeDelegate.Left) },
		() => { state("right", both); state("behind", behind); state("none", none); both.width = 300; both.swipe.open(SwipeDelegate.Left) },
		() => { state("still right", both); both.swipe.position = 0.4 },
		() => { state("set", both); both.swipe.position = 7; state("bounded", both); both.swipe.close(); behind.swipe.close() },
		() => { state("closed", both); state("behind", behind); both.width = 150; both.height = 50; state("resized", both); say("heights", both.contentItem.height, both.background.height); root.results = results }
	]
	Timer { interval: 650; repeat: true; running: true; onTriggered: if (root.step < root.steps.length) root.steps[root.step++]() }

	DoubleSpinBox { id: plain; y: 200; property int modified: 0; onValueModified: modified++ }
	DoubleSpinBox { id: tenth; y: 200; from: -1; to: 1; stepSize: 0.1; decimals: 1; locale: Qt.locale("de_DE") }
	DoubleSpinBox { id: large; y: 200; value: 1234.5678; stepSize: 1000; from: 0; to: 5000; decimals: 3; wrap: true; locale: Qt.locale("en_US") }
	DoubleSpinBox { id: down; y: 200; from: 10; to: 0; value: 20 }
	DoubleSpinBox { id: own; y: 200; value: 2.5; textFromValue: (v, l) => v + " m" }
	SearchField {
		id: search
		y: 250
		placeholderText: "find"
		onTextChanged: root.log.push("text " + text)
		onTextEdited: root.log.push("edited")
		onSearchTriggered: root.log.push("search")
		onAccepted: root.log.push("accepted")
	}
	function box(i) { return [i.x, i.y, i.width, i.height, i.visible].join(" ") }
	Component.onCompleted: {
		say("spin", plain.from, plain.to, plain.value, plain.stepSize, plain.decimals, plain.editable, plain.wrap, plain.displayText, plain.implicitWidth, plain.implicitHeight, plain.rightPadding, plain.inputMethodHints)
		plain.value = 3.14159
		say("rounded", plain.value, plain.displayText, plain.contentItem.text)
		plain.decimals = 0
		say("no decimals", plain.value, plain.displayText)
		plain.decimals = 4
		say("four", plain.value, plain.displayText)
		plain.value = -4
		plain.decimals = 2
		let r = [plain.value]
		for (let v of [2.675, 1.005, 1.115, 0.125, 500]) { plain.value = v; r.push(plain.value + "=" + plain.displayText) }
		plain.to = 2
		say("values", r.join(" "), plain.value, plain.modified)
		say("validator", plain.validator.bottom, plain.validator.top, plain.validator.decimals, down.validator.bottom, down.validator.top)
		r = []
		for (let i = 0; i < 12; i++) { tenth.increase(); r.push(tenth.displayText) }
		say("tenths", r.join(" "), tenth.value)
		for (let i = 0; i < 25; i++) tenth.decrease()
		say("back", tenth.value, tenth.displayText)
		r = [large.displayText]
		for (let i = 0; i < 5; i++) { large.increase(); r.push(large.displayText) }
		large.decrease()
		large.decrease()
		say("wrap", r.join(" "), large.displayText)
		r = [down.value]
		down.increase()
		r.push(down.value)
		down.decrease()
		down.decrease()
		say("inverted", r.join(" "), down.value)
		say("own", own.displayText, own.contentItem.text, tenth.valueFromText("0,5", Qt.locale("de_DE")))

		say("search", "[" + search.text + "]", search.placeholderText, search.live, search.implicitWidth, search.implicitHeight, search.leftPadding, search.rightPadding, "|", box(search.searchIndicator.indicator), "|", box(search.clearIndicator.indicator), events())
		search.text = "abc"
		say("given", search.contentItem.text, search.leftPadding, search.rightPadding, search.clearIndicator.indicator.visible, events())
		search.contentItem.text = "xyz"
		say("typed", search.text, events())
		search.live = false
		search.contentItem.text = "xy"
		say("not live", search.text, events())
		search.selectAll()
		say("selected", search.selectedText, search.selectionStart, search.selectionEnd, search.cursorPosition)
		search.width = 200
		search.text = ""
		say("emptied", search.clearIndicator.indicator.x, search.clearIndicator.indicator.visible, search.rightPadding, events())
	}
}
