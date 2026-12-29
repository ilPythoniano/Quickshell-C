// run: 300
// What destroy() accepts and what it refuses.
import QtQuick
import QtQuick.Controls
Item {
	id: root
	property var results: []
	component Told: Item { property string n; Component.onDestruction: root.results.push("gone " + n) }
	Told { id: fixed; n: "static" }
	property QtObject inProperty: QtObject { }
	Repeater { id: rep; model: 2; delegate: Told { required property int index; n: "row" + index } }
	Loader { id: loader; sourceComponent: Told { n: "loaded" } }
	Component { id: comp; Told { property Told inner: Told { n: "inner" } n: "made"; Told { objectName: "kid"; n: "kid" } } }
	Instantiator { id: inst; model: 1; delegate: QtObject { } }
	ListModel { id: lm; ListElement { a: 1 } }
	Button { id: button }
	function attempt(name, o) { let r = "ok"; try { o.destroy() } catch (e) { r = String(e) } results.push(name + ": " + r) }
	Component.onCompleted: {
		attempt("static", fixed)
		attempt("property", inProperty)
		attempt("row", rep.itemAt(0))
		attempt("loaded", loader.item)
		attempt("instance", inst.objectAt(0))
		attempt("model", lm)
		attempt("content", button.contentItem)
		attempt("background", button.background)
		attempt("component", comp)
		const made = comp.createObject(root)
		attempt("kid", made.children[0])
		attempt("inner", made.inner)
		attempt("made", made)
		attempt("string", Qt.createQmlObject("import QtQuick; Item { }", root))
		attempt("data", root.children[0])
	}
}
