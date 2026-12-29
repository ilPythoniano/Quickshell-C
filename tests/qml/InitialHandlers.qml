import QtQuick
Item {
	id: root
	property var results: []
	component T: QtObject {
		property int a: 1
		property int b
		property string s: "x"
		property int c: a + 1
		property var log: []
		onAChanged: log.push("a" + a)
		onBChanged: log.push("b" + b)
		onSChanged: log.push("s" + s)
		onCChanged: log.push("c" + c)
		onObjectNameChanged: log.push("n" + objectName)
	}
	component W: Item { property var log: []; onWidthChanged: log.push("w" + width); onVisibleChanged: log.push("v" + visible); onOpacityChanged: log.push("o" + opacity) }
	T { id: t0 }
	T { id: t1; a: 5; b: 3; s: "y"; objectName: "q" }
	T { id: t2; a: root.n; b: 0; s: "x" }
	T { id: t3; property int own: 4; property var l2: []; onOwnChanged: l2.push("own" + own) }
	W { id: w1; width: 5; visible: false; opacity: .5 }
	W { id: w2; width: root.n; onHeightChanged: log.push("h" + height); height: 7 }
	property int n: 9
	property int k: 2
	property var kl: []
	onKChanged: kl.push("k" + k)
	Component.onCompleted: {
		for (const x of [t0, t1, t2, t3, w1, w2]) results.push("" + x.log.sort().join())
		results.push("" + t3.l2.join(), "" + kl.join())
	}
}
