// run: 1600
import QtQuick
import QtQuick.Particles

// Everything here is emitted without variation; positions are read where time does not matter, or coarsely.
Item {
	id: root
	property var results: []
	property var log: ({})
	property int alive: 0
	property int att: 0
	property int det: 0
	width: 400; height: 300
	function r(v) { return Math.round(v * 100) / 100 }
	function say(k, v) { log[k] = v }
	function places() { const c = s1.children[0].children, a = []; for (let i = 0; i < c.length; ++i) a.push([r(c[i].x), r(c[i].y), c[i].visible, c[i].opacity, c[i].on].join(",")); return a.sort().join(" ") }
	function near(a, b, e) { return Math.abs(a - b) <= e }

	ParticleSystem { // a burst of delegates that stand still
		id: s1; x: 10; y: 20
		property var log: []
		onEmptyChanged: log.push(empty)
		ItemParticle { groups: ["still"]; fade: false
			delegate: Rectangle { id: d; width: 10; height: 6; property bool on: false
				ItemParticle.onAttached: { on = true; ++root.att; ++root.alive }
				ItemParticle.onDetached: { ++root.det; --root.alive } } }
		Emitter { id: e1; group: "still"; x: 30; y: 40; enabled: false; lifeSpan: 500; size: 20; endSize: 10
			onEmitParticles: ps => { for (let i = 0; i < ps.length; ++i) { const p = ps[i]
				if (!i) root.say("first", [ps.length, p.initialX, p.initialY, p.initialVX, p.initialAX, root.r(p.lifeSpan), p.startSize, p.endSize, p.red, p.alpha, p.rotation, p.autoRotate, p.update].join(" "))
				p.initialX = 5 + i * 10 } } }
	}
	ParticleSystem { id: s2 // directions and shapes, zero sized
		Item { id: target; x: 100; y: 0; width: 20; height: 10 }
		Emitter { enabled: false; id: dA; group: "a"; velocity: AngleDirection { angle: 90; magnitude: 50 } acceleration: PointDirection { x: 3; y: 4 } onEmitParticles: ps => root.v("angle", ps[0]) }
		Emitter { enabled: false; id: dT; group: "a"; x: 10; velocity: TargetDirection { targetX: 30; targetY: 40; magnitude: 10 } onEmitParticles: ps => root.v("target", ps[0]) }
		Emitter { enabled: false; id: dP; group: "a"; velocity: TargetDirection { targetX: 30; targetY: 40; magnitude: 2; proportionalMagnitude: true } onEmitParticles: ps => root.v("prop", ps[0]) }
		Emitter { enabled: false; id: dI; group: "a"; x: 10; y: 5; velocity: TargetDirection { targetItem: target; magnitude: 1; proportionalMagnitude: true } onEmitParticles: ps => root.v("item", ps[0]) }
		Emitter { enabled: false; id: dC; group: "a"; velocity: CumulativeDirection { PointDirection { x: 5; y: 6 } AngleDirection { angle: 0; magnitude: 7 } } onEmitParticles: ps => root.v("sum", ps[0]) }
		Emitter { enabled: false; id: dL; group: "a"; width: 100; height: 50; shape: LineShape {} onEmitParticles: ps => root.say("line", ps.every(p => root.near(p.initialY * 2, p.initialX, .01) && p.initialX >= 0 && p.initialX <= 100)) }
		Emitter { enabled: false; id: dE; group: "a"; width: 100; height: 50; shape: EllipseShape { fill: false } onEmitParticles: ps => root.say("ellipse", ps.every(p => root.near(Math.pow((p.initialX - 50) / 50, 2) + Math.pow((p.initialY - 25) / 25, 2), 1, .01))) }
		Emitter { enabled: false; id: dR; group: "a"; width: 100; height: 50; shape: RectangleShape { fill: false } onEmitParticles: ps => root.say("rect", ps.every(p => root.near(p.initialX % 100, 0, .01) || root.near(p.initialY % 50, 0, .01))) }
		Emitter { enabled: false; id: dB; group: "a"; onEmitParticles: ps => root.v("burst at", ps[0]) }
	}
	function v(k, p) { say(k, [p.initialX, p.initialY, p.initialVX, p.initialVY, p.initialAX, p.initialAY].map(r).join(" ")) }
	ParticleSystem { id: s3 // affectors, one group each
		property int seen: 0
		Emitter { enabled: false; id: aA; group: "age"; lifeSpan: 5000 }
		Age { groups: ["age"]; lifeLeft: 100; once: true; onAffected: (x, y) => { ++s3.seen; root.say("aged", s3.seen + " " + root.r(x) + " " + root.r(y)) } }
		Emitter { enabled: false; id: aG; group: "grav"; lifeSpan: 5000 }
		Gravity { groups: ["grav"]; magnitude: 100; angle: 90 }
		Emitter { enabled: false; id: aF; group: "fric"; lifeSpan: 5000; velocity: PointDirection { x: 100 } }
		Friction { groups: ["fric"]; factor: 2; threshold: 30 }
		Emitter { enabled: false; id: aT; group: "attr"; lifeSpan: 5000; x: 100 }
		Attractor { groups: ["attr"]; pointX: 50; pointY: 0; strength: 2; proportionalToDistance: Attractor.Constant; affectedParameter: Attractor.Position }
		Emitter { enabled: false; id: aS; group: "set"; lifeSpan: 5000 }
		Affector { groups: ["set"]; relative: false; velocity: PointDirection { x: 7; y: 8 } }
		Emitter { enabled: false; id: aJ; group: "goal"; lifeSpan: 5000; x: 3 }
		GroupGoal { groups: ["goal"]; goalState: "landed"; jump: true }
		ParticleGroup { name: "landed" }
		Emitter { enabled: false; id: aH; group: "hop"; lifeSpan: 5000; x: 4 }
		ParticleGroup { name: "hop"; duration: 100; to: { "end": 1 } }
		ParticleGroup { name: "end" }
		Affector { groups: ["grav"]; onAffectParticles: ps => root.p("grav", ps) }
		Affector { groups: ["fric"]; onAffectParticles: ps => root.p("fric", ps) }
		Affector { groups: ["attr"]; onAffectParticles: ps => root.p("attr", ps) }
		Affector { groups: ["set"]; onAffectParticles: ps => root.p("set", ps) }
		Affector { groups: ["landed"]; onAffectParticles: ps => root.p("landed", ps) }
		Affector { groups: ["end"]; onAffectParticles: ps => root.p("end", ps) }
	}
	property var last: ({})
	function p(k, ps) { const p = ps[0]; last[k] = {n: ps.length, x: p.x, y: p.y, vx: p.vx, vy: p.vy, left: p.lifeLeft, size: p.currentSize} }
	ParticleSystem { id: s4 // a steady flow and a capped one
		property int n: 0
		property int m: 0
		Emitter { emitRate: 100; lifeSpan: 300; onEmitParticles: ps => s4.n += ps.length }
		Emitter { group: "past"; startTime: 1000; emitRate: 100; property int n: 0; onEmitParticles: ps => { if (!n) root.say("startTime", root.near(ps.length, 100, 3)); n += ps.length } }
		Emitter { group: "ever"; lifeSpan: Emitter.InfiniteLife; maximumEmitted: 7; emitRate: 200; property int n: 0; onEmitParticles: ps => root.say("infinite", n += ps.length) }
		Emitter { group: "cap"; emitRate: 100; lifeSpan: 200; maximumEmitted: 5; onEmitParticles: ps => s4.m += ps.length }
		Emitter { id: pul; group: "p"; enabled: false; emitRate: 100; property int n: 0; onEmitParticles: ps => n += ps.length }
		TrailEmitter { id: trail; group: "tail"; follow: "lead"; emitRatePerParticle: 50; lifeSpan: 100; property int n: 0; property int bad: 0
			onEmitFollowParticles: (ps, f) => { n += ps.length; for (const p of ps) if (!root.near(p.initialX, 77, .01)) ++bad } }
		Emitter { id: lead; group: "lead"; enabled: false; lifeSpan: 400; x: 77 }
	}
	Timer { interval: 100; running: true; onTriggered: { e1.burst(4); dA.burst(1); dT.burst(1); dP.burst(1); dI.burst(1); dC.burst(1); dL.burst(20); dE.burst(20); dR.burst(20); dB.burst(1, 33, 44)
		aA.burst(1); aG.burst(1); aF.burst(1); aT.burst(1); aS.burst(1); aJ.burst(2); aH.burst(1); lead.burst(2); pul.pulse(300) } }
	Timer { interval: 350; running: true; onTriggered: {
		root.say("mid", [root.alive, s1.empty, s1.children.length].join(" ") + " " + root.places()) } }
	Timer { interval: 1500; running: true; onTriggered: {
		const l = root.last, z = (k, f) => root.results.push(k + " " + (l[k] ? l[k].n + " " + f(l[k]) : "none"))
		for (const k of Object.keys(root.log).sort()) root.results.push(k + ": " + root.log[k])
		root.results.push("delegates " + root.att + " " + root.det + " " + root.alive + " " + s1.log.join(" "))
		z("grav", q => root.near(q.vy, 140, 15) + " " + root.r(q.vx) + " " + root.near(q.y, 98, 20)); z("fric", q => root.near(q.vx, 30, 1) + " " + q.vy)
		z("attr", q => root.near(q.x, 97.2, .4)); z("set", q => root.r(q.vx) + " " + root.r(q.vy)); z("landed", q => root.r(q.x)); z("end", q => root.r(q.x))
		root.results.push("flow " + root.near(s4.n, 150, 12) + " cap " + root.near(s4.m, 40, 8) + " pulse " + root.near(pul.n, 30, 5) + " trail " + root.near(trail.n, 40, 8) + " " + trail.bad + " " + s4.empty + s3.empty + s2.empty)
	} }
}
