import QtQuick
Item {
	id: root
	property var results: []
	property int checks
	function log(s) { results.push(String(s)) }
	property bool w1; property bool w2
	property int k: 1
	Item { id: t; width: 10; x: root.k * 10; y: 1; property color col: "red"; property int n: 3; property string s: "a"; property bool flag: root.k > 0
		Behavior on y { id: by; NumberAnimation { duration: 100000 } } }
	Item { id: g
		onStateChanged: root.log("state " + state + " x=" + t.x)
		state: "A"
		states: [
			State { name: "A"; PropertyChanges { target: t; x: 100; n: 7 } StateChangeScript { name: "sa"; script: root.log("script A x=" + t.x) } },
			State { name: "B"; PropertyChanges { t.width: root.k * 5; t.s: "b" } PropertyChanges { target: t; y: 50 } onCompleted: root.log("B completed") },
			State { name: "C"; extend: "A"; PropertyChanges { target: t; width: 77; restoreEntryValues: false } },
			State { name: "D"; PropertyChanges { target: t; explicit: true; x: root.k * 1000 } }
		] }
	StateGroup { id: sg; states: [ State { name: "p"; when: root.w1 }, State { name: "q"; when: !root.w1 && root.w2 } ] onStateChanged: root.log("sg " + state) }
	Item { id: h; property real a: 0; property real b: 0; property real c: 0; property color col: "red"
		states: [ State { name: "on"; PropertyChanges { target: h; a: 10; b: root.k * 20; c: 30; col: "blue" } StateChangeScript { name: "scr"; script: root.log("h script a=" + h.a + " c=" + h.c) } } , State { name: "off"; PropertyChanges { target: h; a: 5 } }]
		transitions: [ Transition { id: tr; from: ""; to: "on"; reversible: true; onRunningChanged: root.log("tr running " + running)
			SequentialAnimation { id: tseq
				NumberAnimation { id: tn; target: h; property: "a"; duration: 100000; easing.type: Easing.CosineCurve }
				ScriptAction { scriptName: "scr" } PropertyAction { target: h; property: "c" } ColorAnimation { duration: 0 } } },
			Transition { from: "on"; to: "off,x"; NumberAnimation { duration: 100000; properties: "a,b" } } ] }
	Item { id: d; states: State { name: "z"; when: root.k > 0; PropertyChanges { target: d; x: 5 } } transitions: Transition { NumberAnimation { duration: 100000; property: "x"; } } }
	Item { id: e; states: State { name: "z"; PropertyChanges { target: e; x: 5 } } transitions: Transition { NumberAnimation { duration: 100000 } } }
	function dump(n) { log(n + ": x=" + t.x + " w=" + t.width + " y=" + t.y + " n=" + t.n + " s=" + t.s) }
	function dh(n) { log(n + ": a=" + h.a + " b=" + h.b + " c=" + h.c + " " + h.col + " " + tr.running) }
	Component.onCompleted: {
		dump("init"); log("d.x " + d.x + " " + d.state); k = 2; dump("k2")
		g.state = "B"; dump("B"); log("by " + by.targetValue); k = 3; dump("B k3"); g.state = ""; dump("none"); k = 4; dump("k4")
		g.state = "C"; dump("C"); g.state = "D"; dump("D"); k = 5; dump("D5"); g.state = "zz"; dump("zz"); g.state = ""; dump("none")
		g.state = "A"; t.x = 3; dump("A+x"); g.state = ""; dump("back"); k = 6; dump("k6")
		w1 = true; w2 = true; w1 = false; w2 = false
		dh("h0"); h.state = "on"; dh("on start"); k = 7; dh("k7"); h.state = "off"; dh("off"); h.state = ""; dh("none"); h.state = "on"; dh("on"); h.state = ""; dh("rev")
		e.state = "z"; log("e.x " + e.x)
	}
}
