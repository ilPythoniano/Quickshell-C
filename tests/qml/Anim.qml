import QtQuick
Item {
	id: root
	property var results: []
	property int checks
	function log(s) { results.push(String(s)) }
	function watch(a, n) {
		a.started.connect(() => log(n + " started r=" + a.running)); a.stopped.connect(() => log(n + " stopped r=" + a.running))
		a.finished.connect(() => log(n + " finished r=" + a.running)); a.runningChanged.connect(() => log(n + " running=" + a.running))
		a.pausedChanged.connect(() => log(n + " paused=" + a.paused))
	}
	property real v: 0
	property color c
	property int iv: 0
	NumberAnimation { id: a; target: root; property: "v"; from: 1; to: 5; duration: 100000 }
	NumberAnimation { id: a0; target: root; property: "v"; to: 7; duration: 0 }
	NumberAnimation { id: a3; target: root; property: "v"; from: 1; to: 5; duration: 100000; loops: 3; alwaysRunToEnd: true }
	NumberAnimation { id: cs; target: root; property: "v"; from: 0; to: 10; duration: 100000; easing.type: Easing.CosineCurve }
	NumberAnimation { id: ci; target: root; property: "iv"; from: 0; to: 5; duration: 100000; easing.type: Easing.CosineCurve }
	ColorAnimation { id: cc; target: root; property: "c"; from: "#80ff0000"; to: "#0000ff"; duration: 100000; easing.type: Easing.CosineCurve }
	PropertyAnimation { id: cp; target: root; property: "c"; from: "red"; to: "#4010fe"; duration: 100000; easing.type: Easing.CosineCurve }
	RotationAnimation { id: ra; target: root; from: 350; to: 10; direction: RotationAnimation.Shortest; duration: 1000; easing.type: Easing.CosineCurve }
	SequentialAnimation { id: seq
		ScriptAction { script: root.log("s1") }
		PropertyAction { target: root; property: "v"; value: 42 }
		ScriptAction { script: { root.log("s2 v=" + root.v) } }
		NumberAnimation { target: root; property: "v"; to: 50; duration: 100000 }
		ScriptAction { script: root.log("s3 v=" + root.v) }
	}
	ParallelAnimation { id: par; NumberAnimation { id: pc; target: root; property: "v"; to: 3; duration: 100 } NumberAnimation { target: root; property: "x"; to: 9; duration: 200 } ScriptAction { script: root.log("ps") } }
	SequentialAnimation { id: empty }
	SequentialAnimation { id: onlyScripts; loops: 2; ScriptAction { script: root.log("e") } }
	Item { id: b; property real q: 1; Behavior on q { id: bh; NumberAnimation { id: ba; duration: 100000 } }
		property real w: 1; Behavior on w { NumberAnimation { duration: 0 } } 
		onQChanged: root.log("q " + q) }
	Item { id: vs; NumberAnimation on x { id: va; from: 5; to: 9; duration: 100000 } NumberAnimation on y { id: vb; running: false; to: 3 } }
	NumberAnimation { id: early; running: true; target: root; property: "z"; from: 2; to: 3; duration: 100000; onStarted: root.log("early started") ; onRunningChanged: root.log("early run " + running) }
	Component.onCompleted: {
		log("completed early.running=" + early.running + " z=" + z + " va=" + va.running + " x=" + vs.x + " vb=" + vb.running)
		watch(a, "a"); a.start(); log("v=" + v); a.complete(); log("v=" + v)
		a.start(); a.stop(); log("v=" + v); a.start(); a.pause(); log(a.running + " " + a.paused); a.restart(); log(a.running + " " + a.paused); a.resume(); a.pause(); a.stop(); log(a.running + " " + a.paused)
		watch(a0, "a0"); a0.start(); log("v=" + v)
		watch(a3, "a3"); a3.start(); a3.complete(); log("a3 v=" + v + " " + a3.running); a3.stop(); log("a3 " + a3.running); a3.complete(); a3.start(); log("a3 again " + a3.running); a3.complete(); a3.complete(); a3.complete(); log("a3 v=" + v + " " + a3.running)
		cs.start(); log("cs " + v); cs.complete(); log("cs end " + v)
		ci.start(); log("ci " + iv); ci.stop(); cc.start(); log("cc " + c); cc.stop(); cp.start(); log("cp " + c); cp.complete(); log("cp " + c);
		ra.start(); log("ra " + rotation); ra.stop()
		ra.direction = RotationAnimation.Clockwise; ra.start(); log("ra " + rotation); ra.stop()
		ra.direction = RotationAnimation.Counterclockwise; ra.start(); log("ra " + rotation); ra.stop()
		ra.direction = RotationAnimation.Numerical; ra.start(); log("ra " + rotation); ra.stop()
		watch(seq, "seq"); seq.start(); log("after start v=" + v); seq.complete(); log("v=" + v)
		watch(par, "par"); par.start(); log("pc.running " + pc.running); par.complete(); log("v=" + v + " x=" + x)
		watch(empty, "empty"); empty.start(); watch(onlyScripts, "os"); onlyScripts.start()
		ba.runningChanged.connect(() => log("ba " + ba.running)); ba.started.connect(() => log("ba started")); ba.finished.connect(() => log("ba fin")); ba.stopped.connect(() => log("ba stop"))
		b.q = 5; log("q=" + b.q + " t=" + bh.targetValue + " " + ba.running + " " + bh.targetProperty.name); b.q = 6; log("q=" + b.q); ba.complete(); log("q=" + b.q + " " + ba.running); b.q = 6; log(ba.running)
		bh.enabled = false; b.q = 9; log("q=" + b.q); bh.enabled = true; b.q = 10; bh.enabled = false; b.q = 11; log("q=" + b.q + " " + ba.running)
		b.w = 4; log("w=" + b.w)
		a.loops = 0; a.start(); log("loops0 " + a.running + " v=" + v)
	}
}
