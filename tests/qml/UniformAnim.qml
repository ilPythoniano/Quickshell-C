// run: 700
// A uniform of a ShaderEffect moves like any property; the item learns the final value.
import QtQuick
Item {
	property var results: []
	width: 100; height: 100
	ShaderEffect {
		id: e; width: 10; height: 10
		property real t: 0
		UniformAnimator on t { from: 0; to: 1; duration: 50; onFinished: results.push("on " + e.t) }
	}
	ShaderEffect { id: f; property real u: 5 }
	UniformAnimator { id: a; target: f; uniform: "u"; to: 9; duration: 50; onFinished: results.push(uniform + " " + f.u) }
	ListView { id: v; highlightResizeVelocity: 3 }
	Component.onCompleted: {
		results.push([PointerDevice.GrabPassive, PointerDevice.UngrabPassive, PointerDevice.CancelGrabPassive, PointerDevice.OverrideGrabPassive, PointerDevice.GrabExclusive, PointerDevice.UngrabExclusive, PointerDevice.CancelGrabExclusive, v.highlightResizeVelocity].join())
	}
	Timer { interval: 200; running: true; onTriggered: a.start() }
}
