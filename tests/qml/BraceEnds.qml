// A closing brace ends a binding even without a newline or a semicolon.
import QtQuick
Item { id: root; property var results: []
	property var f: () => { return 1 } property int a: 5
	property var g: function() { return 2 } property int b: 6
	property var o: ({ x: 1 }) ; property int c: 7
	property int d: { return 3 } property int e: 8
	property var h: [() => { return 4 }] ; property int i: 9
	Item { id: k; objectName: { return "k" } visible: false }
	Component.onCompleted: { results.push([f(), a, g(), b, o.x, c, d, e, h[0](), i, k.objectName, k.visible].join()) }
}
