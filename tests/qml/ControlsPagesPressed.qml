import QtQuick
import QtQuick.Controls
Item {
	id: top
	width: 400; height: 300
	property var results: []
	property var marks: []
	PageIndicator { id: p; currentIndex: 1; delegate: Rectangle { implicitWidth: 20; implicitHeight: 20; property string says: index + " " + pressed + " " + modelData; Component.onCompleted: marks.push(says) } }
	Component.onCompleted: { p.count = 3; results.push(p.implicitWidth + " " + p.implicitHeight); p.count = 4; results.push(String(p.implicitWidth)); p.count = 2; results.push(marks.join(", ")) }
}
