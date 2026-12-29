import QtQuick
import QtQuick.Controls
// Driven by tests/test_controls.c, after ControlsMouse.qml.
Item {
	id: root
	width: 400; height: 400
	property string log
	function say(s) { log += s + ";" }
	MonthGrid {
		width: 140; height: 120; month: 1; year: 2024; locale: Qt.locale("it_IT") // the first cell is Monday, January 29th
		delegate: Item { required property var model; property string s: model.day }
		onPressed: d => root.say("p" + d.getDate()); onReleased: d => root.say("r" + d.getDate()); onClicked: d => root.say("c" + d.getDate())
	}
	SwipeDelegate {
		id: sd; x: 0; y: 130; width: 200; height: 40; text: "row"
		swipe.right: Rectangle { width: 60; height: 40; anchors.right: parent.right; property bool hit: false; MouseArea { anchors.fill: parent; onClicked: root.say("under") } }
		onClicked: root.say("click")
		swipe.onCompleted: root.say("done"); swipe.onOpened: root.say("opened"); swipe.onClosed: root.say("closed")
	}
	property real pos: sd.swipe.position
	property bool complete: sd.swipe.complete
	SearchField { id: sf; x: 0; y: 180; width: 200; height: 30; onAccepted: root.say("accepted " + text) }
	property string query: sf.text
	property bool finding: sf.activeFocus
	DoubleSpinBox { id: ds; x: 0; y: 220; width: 140; height: 30; from: 0; to: 1; stepSize: 0.25; decimals: 2; onValueModified: root.say("v" + value) }
	property real amount: ds.value
	SpinBox { id: ed; x: 0; y: 260; width: 140; height: 30; from: 0; to: 999; value: 5; editable: true }
	property int typed: ed.value
	property bool editing: ed.activeFocus
	property bool elsewhere: false
	onElsewhereChanged: sf.forceActiveFocus()
	Item {
		x: 220; y: 0; width: 160; height: 120
		TableView { id: tv; anchors.fill: parent; anchors.topMargin: 20; model: ListModel { ListElement { a: 1 } ListElement { a: 2 } } delegate: Rectangle { implicitWidth: 60; implicitHeight: 20 } }
		HorizontalHeaderView { id: hh; width: 160; height: 20; syncView: tv; model: ["one"] }
	}
	function up() { return [ds.up.indicator.mapToItem(root, 3, 3).x, ds.up.indicator.mapToItem(root, 3, 3).y, ds.down.indicator.mapToItem(root, 3, 3).x, ds.down.indicator.mapToItem(root, 3, 3).y] }
	property var spots: []
	Timer { interval: 20; running: true; onTriggered: root.spots = root.up() }
}
