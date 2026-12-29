import QtQuick
import QtQuick.Layouts
// Geometry dump, compared line by line with the output of a real Qt (tests/qml/Layouts.expected).
Item {
	id: root
	width: 400; height: 300
	component R: Rectangle { width: 30; height: 20 }
	component I: Item { implicitWidth: 40; implicitHeight: 24 }
	Column { objectName: "col"; spacing: 4; padding: 3; R {} R { visible: false } R { width: 50 } R { height: 0 } }
	Column { objectName: "col2"; leftPadding: 7; topPadding: 2; R { x: 5 } R { anchors.right: parent.right } R { width: 60 } }
	Row { objectName: "row"; x: 100; spacing: 5; R {} R { y: 4 } R { width: 10; height: 40 } }
	Row { objectName: "rowrtl"; width: 200; layoutDirection: Qt.RightToLeft; spacing: 5; R {} R { width: 10 } }
	Grid { objectName: "grid"; columns: 3; spacing: 2; Repeater4 {} R {} R { width: 50 } R {} R {} R { height: 33 } }
	Grid { objectName: "grid2"; rows: 2; flow: Grid.TopToBottom; rowSpacing: 1; columnSpacing: 9; horizontalItemAlignment: Grid.AlignHCenter; verticalItemAlignment: Grid.AlignVCenter; R {} R { width: 10; height: 8 } R {} }
	Flow { objectName: "flow"; width: 100; spacing: 6; R {} R {} R {} R { width: 90 } R {} }
	RowLayout { objectName: "rl1"; width: 300; height: 50; R {} I { Layout.fillWidth: true } I { Layout.fillWidth: true; Layout.preferredWidth: 80 } R { Layout.alignment: Qt.AlignTop } }
	RowLayout { objectName: "rl2"; width: 100; spacing: 2; I { Layout.fillWidth: true } I { Layout.fillWidth: true; Layout.minimumWidth: 35 } I { Layout.fillWidth: true; implicitWidth: 100 } }
	RowLayout { objectName: "rl3"; width: 301; I { Layout.fillWidth: true; Layout.maximumWidth: 50 } I { Layout.fillWidth: true } I { Layout.fillWidth: true; Layout.margins: 6 } }
	RowLayout { objectName: "rl4"; I {} I { Layout.leftMargin: 10 } I { visible: false } }
	RowLayout { objectName: "rl5"; width: 400; I {} Item { Layout.fillWidth: true } I {} }
	RowLayout { objectName: "rl6"; width: 200; I { Layout.fillWidth: true; Layout.horizontalStretchFactor: 1 } I { Layout.fillWidth: true; Layout.horizontalStretchFactor: 3 } }
	RowLayout { objectName: "rl7"; width: 400; height: 60; I {} I { Layout.fillHeight: true } }
	RowLayout { objectName: "rl8"; width: 60; I {} I {} }
	ColumnLayout { objectName: "cl1"; width: 200; height: 200; R {} I { Layout.fillHeight: true; Layout.fillWidth: true } RowLayout { I { Layout.fillWidth: true } I {} } R { Layout.alignment: Qt.AlignHCenter } }
	ColumnLayout { objectName: "cl2"; anchors.left: parent.left; anchors.right: parent.right; I { Layout.fillWidth: true } I { Layout.alignment: Qt.AlignRight } }
	ColumnLayout { objectName: "cl3"; height: 151; spacing: 0; I { Layout.fillHeight: true } I { Layout.fillHeight: true } }
	GridLayout { objectName: "gl1"; columns: 2; width: 300; I {} I { Layout.fillWidth: true } I { Layout.columnSpan: 2; Layout.fillWidth: true } I {} I {} }
	GridLayout { objectName: "gl2"; I { Layout.row: 1; Layout.column: 1 } I { Layout.row: 0; Layout.column: 0; implicitWidth: 70 } }
	GridLayout { objectName: "gl3"; columns: 3; rowSpacing: 3; columnSpacing: 8; I { Layout.rowSpan: 2; implicitHeight: 80 } I {} I {} I {} I {} }
	StackLayout { objectName: "sl"; width: 90; height: 80; currentIndex: 1; I {} I {} }
	Item { objectName: "anch"; width: 101; height: 77
		R { anchors.centerIn: parent } R { anchors.fill: parent; anchors.margins: 5; anchors.leftMargin: 0 }
		R { id: q; anchors.right: parent.right; anchors.bottom: parent.bottom; anchors.rightMargin: 3 }
		R { anchors.right: q.left; anchors.verticalCenter: q.verticalCenter; height: 7 } R { anchors.left: parent.left; anchors.right: q.left }
		R { anchors.horizontalCenter: parent.horizontalCenter; anchors.horizontalCenterOffset: 4 } R { anchors.left: parent.left; anchors.horizontalCenter: parent.horizontalCenter } }
	component Repeater4: Item { width: 12; height: 12 }
	Item { objectName: "crect"; R { x: 5; y: 6 } R { x: 50; visible: false } property string cr: [childrenRect.x, childrenRect.y, childrenRect.width, childrenRect.height].join() }
	property var results: []
	property int checks: 0
	function dump() {
		const n = x => String(Math.round(x * 100) / 100)
		for (const g of root.children) {
			let s = g.objectName + " " + n(g.width) + "x" + n(g.height) + " i" + n(g.implicitWidth) + "x" + n(g.implicitHeight)
			for (const c of g.children) s += " | " + n(c.x) + "," + n(c.y) + " " + n(c.width) + "x" + n(c.height) + (c.visible ? "" : " hidden")
			if (g.cr) s += " cr " + g.cr
			results.push(s); checks++
		}
	}
	Timer { interval: 30; running: true; onTriggered: root.dump() }
}
