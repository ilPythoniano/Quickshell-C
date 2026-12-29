import QtQuick
import QtQuick.Layouts
Item { id: r
	property var results: []
	GridLayout { id: a; flow: GridLayout.TopToBottom; rowSpacing: 5; columnSpacing: 5; Repeater { model: 2; Rectangle { implicitWidth: 10; implicitHeight: 10 } } }
	ColumnLayout { id: b; spacing: 5; Rectangle { implicitWidth: 10; implicitHeight: 10 } Repeater { model: 0; Item {} } Rectangle { implicitWidth: 10; implicitHeight: 10 } }
	RowLayout { id: c; spacing: 5; Rectangle { implicitWidth: 10; implicitHeight: 10 } Item {} Rectangle { implicitWidth: 10; implicitHeight: 10 } }
	RowLayout { id: d; spacing: 5; Rectangle { implicitWidth: 10; implicitHeight: 10 } Item { Layout.maximumWidth: 0 } Rectangle { implicitWidth: 10; implicitHeight: 10 } }
	GridLayout { id: e; columns: 2; rowSpacing: 5; columnSpacing: 7; Repeater { model: 3; Rectangle { implicitWidth: 10; implicitHeight: 10 } } }
	Column { id: f; spacing: 5; Repeater { model: 2; Rectangle { width: 10; height: 10 } } Item {} Item { width: 3 } }
	StackLayout { id: s; currentIndex: 1; Repeater { model: 2; Rectangle { objectName: "o" + index; implicitWidth: 10 + index; implicitHeight: 10 } } }
	Component.onCompleted: { for (const k of [a, b, c, d, e, f]) results.push(k.implicitWidth + " " + k.implicitHeight); results.push(s.count + " " + s.implicitWidth + " " + s.children.length) }
}
