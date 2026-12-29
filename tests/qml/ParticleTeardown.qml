// run: 1300
import QtQuick
import QtQuick.Particles

// Systems and their parts going away, or changing, while particles are alive.
Item {
	id: root
	property var results: []
	property int det: 0
	property int gone: 0
	property int inside: 0
	property var at: []
	property var seen: ({})
	property var a
	property var b
	width: 400; height: 300
	Component { id: ca; ParticleSystem { property alias em: ea
		ImageParticle { groups: ["img"] }
		ItemParticle { delegate: Item { ItemParticle.onDetached: ++root.det; Component.onDestruction: ++root.gone } }
		Emitter { id: ea; enabled: false; lifeSpan: 5000 }
		Gravity { magnitude: 10 } } }
	Component { id: cb; ParticleSystem { id: sb; property alias em: eb
		Emitter { id: eb; enabled: false; lifeSpan: 5000; onEmitParticles: ps => { root.inside += ps.length; sb.destroy() } }
		Affector { onAffectParticles: ps => root.seen.b = true } } }
	ParticleSystem { id: s1
		Item { id: box; x: 50 }
		Emitter { id: mv; enabled: false; lifeSpan: 5000; group: "mv"; onEmitParticles: ps => root.at.push(ps[0].initialX) }
		Emitter { id: g; enabled: false; lifeSpan: 5000; group: "one" }
		Affector { groups: ["one"]; onAffectParticles: ps => root.seen.one = ps.length }
		Affector { groups: ["two"]; onAffectParticles: ps => root.seen.two = ps.length }
		ParticleGroup { id: pg; name: "hop"; duration: 100; to: ({ "end": 1 }) }
		ParticleGroup { name: "end" }
		Emitter { id: h; enabled: false; lifeSpan: 5000; group: "hop" }
		Affector { groups: ["end"]; onAffectParticles: ps => root.seen.end = ps.length }
		Affector { groups: ["hop"]; onAffectParticles: ps => root.seen.hop = ps.length }
	}
	ParticleSystem { id: s2 }
	Component.onCompleted: { a = ca.createObject(root); b = cb.createObject(root) }
	Timer { interval: 100; running: true; onTriggered: { root.a.em.burst(5); root.b.em.burst(3); mv.burst(1); g.burst(2); h.burst(2) } }
	Timer { interval: 400; running: true; onTriggered: {
		root.results.push("live " + root.a.empty + " " + root.det + root.gone)
		root.a.destroy()
		mv.parent = box; mv.burst(1); root.results.push("system kept " + (mv.system === s1))
		g.group = "two"; g.burst(3) } }
	Timer { interval: 700; running: true; onTriggered: {
		mv.parent = s2; root.results.push("system kept " + (mv.system === s1)); mv.system = s2; mv.burst(1)
		pg.name = "other"; root.results.push("name " + pg.name) } }
	Timer { interval: 1200; running: true; onTriggered: {
		root.results.push("gone " + root.gone + " " + (root.a === null) + (root.b === null), "inside " + root.inside + " " + root.seen.b)
		root.results.push("at " + root.at.join(" "), "groups " + [root.seen.one, root.seen.two, root.seen.end].join(" "), "done") } }
}
