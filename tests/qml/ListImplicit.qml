// run: 200
import QtQuick
Item { id: top
	property var results: []
	component D: Rectangle { height: 25; width: 10 }
	ListView { id: a; width: 90; implicitHeight: contentHeight; model: 4; delegate: D {} }
	ListView { id: b; width: 90; implicitHeight: contentHeight; model: 4 ; Component.onCompleted: delegate = d }
	Component { id: d; D {} }
	ListView { id: c; width: 90; height: Math.min(contentHeight, 60); model: 4; delegate: D {} }
	Item { visible: false; ListView { id: e; width: 90; implicitHeight: contentHeight; model: 4; delegate: D {} } }
	property var late: null
	ListView { id: f; width: 90; implicitHeight: contentHeight; model: top.late; delegate: D {} }
	Timer { interval: 40; running: true; onTriggered: top.late = 4 }
	Timer { interval: 100; running: true; onTriggered: results = [a, b, c, e, f].map(v => v.height + " " + v.contentHeight + " " + v.count) }
}
