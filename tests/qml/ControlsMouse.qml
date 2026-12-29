import QtQuick
import QtQuick.Controls
Item {
	id: top
	width: 800
	height: 300
	property var results: []
	property real vol: 0
	property real val: s.value
	property bool on: c.checked
	property real cy: f.contentY
	Slider { id: s; width: 213; value: top.vol }
	CheckBox { id: c; y: 50; text: "x" }
	Flickable { id: f; y: 100; width: 100; height: 100; contentWidth: 100; contentHeight: 400; ScrollBar.vertical: ScrollBar {} }
	property int want: 0
	property int inside: 0
	property int below: 0
	property bool open1: p1.visible
	property bool open2: p2.visible
	property bool open3: p3.visible
	MouseArea { x: 200; y: 50; width: 200; height: 250; onPressed: top.below++ }
	onWantChanged: if (want > 0 && want < 4) [p1, p2, p3][want - 1].open()
	Popup { id: p1; x: 220; y: 120; width: 60; height: 60; contentItem: MouseArea { onClicked: top.inside++ } }
	Popup { id: p2; x: 220; y: 120; width: 60; height: 60; modal: true; focus: true }
	Popup { id: p3; x: 220; y: 120; width: 60; height: 60; focus: true; closePolicy: Popup.NoAutoClose }
	property bool sw: swi.checked
	property real swp: swi.position
	property int radio: r1.checked ? 1 : r2.checked ? 2 : 0
	property real sy: sv.contentItem.contentY
	property real sbar: sv.ScrollBar.vertical.position
	property int tab: tabs.currentIndex
	property int num: spin.value
	property int mods: 0
	property bool tip: swi.ToolTip.visible
	Switch { id: swi; x: 110; y: 46; text: "s"; ToolTip.visible: hovered; ToolTip.delay: 0; ToolTip.text: "tip" }
	Item { x: 110; y: 76; RadioButton { id: r1; text: "a" } RadioButton { id: r2; x: 45; text: "b"; checked: true } }
	ScrollView { id: sv; x: 110; y: 110; width: 80; height: 50; Rectangle { implicitWidth: 60; implicitHeight: 400 } }
	TabBar { id: tabs; x: 110; y: 165; width: 80; TabButton { text: "a" } TabButton { text: "b" } }
	SpinBox { id: spin; x: 110; y: 190; width: 80; height: 24; onValueModified: top.mods++ }
	property int page: pages.currentIndex
	property real px: pages.contentItem.contentX
	SwipeView { id: pages; x: 110; y: 216; width: 80; height: 40; Item {} Item {} Item {} }
	property int idx: box.currentIndex
	property int hi: box.highlightedIndex
	property int acts: 0
	property int stray: box.stray
	property bool open4: box.popup.visible
	property bool keys: box.activeFocus
	ComboBox { id: box; property int stray: 0; x: 0; y: 220; width: 100; height: 24; model: ["a", "b", "c"]; onActivated: top.acts++
		popup: Popup { y: 24; width: 100; height: 48; padding: 0; contentItem: ListView { model: box.delegateModel; implicitHeight: contentHeight } }
		delegate: ItemDelegate { required property var modelData; height: 16; padding: 0; width: 100; text: modelData; onClicked: box.stray++ } }
	property int chosen: 0
	property int deep: 0
	property int said: 0
	property bool open5: menu.visible
	property bool open6: sub.visible
	property bool open7: dialog.visible
	property int entry: menu.currentIndex
	property real menux: menu.x
	property int shots: 0
	property int downs: 0
	property real pressx: shot.pressX
	Connections { target: top; function onWantChanged() { if (top.want === 4) menu.popup(210, 20); if (top.want === 5) dialog.open(); if (top.want === 6) menu.popup() } }
	Menu {
		id: menu
		width: 80
		MenuItem { text: "a"; onTriggered: top.chosen++ }
		Menu { id: sub; title: "b"; width: 80; MenuItem { text: "c"; onTriggered: top.deep++ } }
		Action { text: "d"; onTriggered: top.chosen += 10 }
	}
	Dialog { id: dialog; x: 210; y: 20; standardButtons: Dialog.Ok | Dialog.Cancel; onAccepted: top.said++; onRejected: top.said += 10 }
	Button { id: shot; x: 330; y: 200; width: 40; height: 24; autoRepeat: true; onClicked: top.shots++; onPressed: top.downs++ }
	property real split1: h1.width
	property real split2: h2.width
	property real split3: h3.width
	property bool resizing: split.resizing
	property int grips: 0
	property bool fillFirst: false
	SplitView {
		id: split
		x: 420; y: 20; width: 200; height: 50
		handle: Rectangle { implicitWidth: 10; property bool over: SplitHandle.hovered; property bool held: SplitHandle.pressed; onOverChanged: split.parent.grips += 1; onHeldChanged: split.parent.grips += 100 }
		Item { id: h1; implicitWidth: 40; SplitView.maximumWidth: 90; SplitView.fillWidth: top.fillFirst }
		Item { id: h2; implicitWidth: 40 }
		Item { id: h3; SplitView.minimumWidth: 30 }
	}
	property bool drawable: false
	property real slid1: drawer.position
	property bool open8: drawer.opened
	property bool shown8: drawer.visible
	property int presses: 0
	property int releases: 0
	property int overs: 0
	property int cancels: 0
	property int clicks: 0
	property int marked: -1
	property int page2: marks.currentIndex
	Overlay.onPressed: presses++
	Overlay.onReleased: releases++
	Connections { target: top.Overlay.overlay; function onPressed() { top.overs++ } }
	MouseArea { x: 640; y: 270; width: 160; height: 30; onCanceled: top.cancels++; onClicked: top.clicks++ }
	Drawer { id: drawer; edge: Qt.BottomEdge; width: 800; height: 200; interactive: top.drawable }
	PageIndicator { id: marks; x: 640; y: 200; count: 3; interactive: true; delegate: Rectangle { implicitWidth: 20; implicitHeight: 20; readonly property bool held: pressed; onHeldChanged: marked = held ? index : -1 } }
	property int spun: reel.currentIndex
	property bool spinning: reel.moving
	property real spin: reel.currentItem.off
	property int slid: strip.currentIndex
	property real slide: strip.currentItem.off
	Tumbler { id: reel; x: 420; y: 90; model: 10; delegate: Item { property real off: Tumbler.displacement } }
	Tumbler { id: strip; x: 500; y: 90; model: 4; delegate: Item { property real off: Tumbler.displacement } }
	property bool bar1: file.visible
	property bool bar2: edit.visible
	property bool bar3: go.visible
	property bool lit1: bar.itemAt(0).highlighted
	property bool lit2: bar.itemAt(1).highlighted
	property int goAt: go.currentIndex
	property int picked: 0
	MenuBar {
		id: bar
		x: 640
		delegate: MenuBarItem { implicitWidth: 40 }
		Menu { id: file; title: "&File"; width: 80; MenuItem { text: "a"; onTriggered: top.picked++ } Menu { id: more; title: "m"; width: 60; MenuItem { text: "c" } } }
		Menu { id: edit; title: "Edit"; width: 80; MenuItem { text: "b"; onTriggered: top.picked += 10 } }
		Menu { id: go; title: "Go"; width: 80; MenuItem { text: "c"; onTriggered: top.picked += 100 } }
	}
}
