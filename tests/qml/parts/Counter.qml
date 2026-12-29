import QtQuick
QtObject {
	id: me
	property int n: spec.a; property var spec: ({ a: 2 }); property var log: []
	property QtObject inner: QtObject { id: hidden; property int v: 7 }
	function bump() { me.n += hidden.v; return me.n }
	function where() { return typeof hidden + " " + typeof outside }
	onNChanged: log.push("n" + n + " " + hidden.v)
}
