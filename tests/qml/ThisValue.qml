// What `this` is in a function called by its bare name.
import QtQuick
import "loader/this.js" as T
Item {
	id: root
	objectName: "root"
	property var results: []
	property var held: function () { return who(this) }
	function who(o) { return o === root ? "root" : o === kid ? "kid" : o === undefined ? "undefined" : o === null ? "null" : o === inner ? "inner" : typeof o }
	function own() { return who(this) }
	function nested() { const f = function () { return who(this) }; const g = () => who(this); return [f(), g()] }
	Item {
		id: kid
		objectName: "kid"
		property var held2: function () { return root.who(this) }
		function mine() { return root.who(this) }
		function run() {
			results.push("own " + own() + " mine " + mine() + " held " + held() + " " + held2())
			results.push("dotted " + root.own() + " " + kid.mine() + " " + root.held())
			results.push("optional " + own?.() + " " + mine?.())
			results.push("nested " + nested())
			results.push("script " + root.who(T.self()) + " " + T.inside(root))
			const f = own, a = [own]
			results.push("detached " + f() + " " + root.who(a) + " " + own.call(kid) + " " + root.own.call(kid))
			results.push("each " + [1].map(own) + " " + [1].map(held))
		}
		Item { id: inner; property string t: root.who(this) + mine(); Component.onCompleted: results.push("in " + root.who(this) + " " + t) }
	}
	Component.onCompleted: { results.push("handler " + who(this)); kid.run(); Qt.callLater(own) }
}
