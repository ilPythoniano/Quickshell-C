import QtQuick
import QtQuick.Particles

Item {
	id: root
	property var results: []
	function dump(name, o, props) {
		for (const p of props.split(" ")) {
			let v = o[p], s
			if (/source$|Table$/i.test(p)) s = "url " + v
			else if (v === undefined) s = "undefined"
			else if (v === null) s = "null"
			else if (typeof v === "number") s = "n " + Math.round(v * 1000) / 1000
			else if (typeof v === "boolean") s = "b " + v
			else if (/source$|Table$/.test(p)) s = "url " + v
			else if (typeof v === "string") s = "s " + v
			else if (typeof v === "function") s = "f"
			else if (v.length !== undefined) s = "l " + v.length
			else s = "o"
			results.push(name + "." + p + " " + s)
		}
	}
	ParticleSystem {
		id: sys; running: false
		Emitter { id: em; enabled: false }
		TrailEmitter { id: tr; enabled: false }
		ImageParticle { id: ip; groups: ["x", "y"] }
		ItemParticle { id: itp; groups: "solo" }
		Age { id: age }
		Attractor { id: att }
		Friction { id: fr }
		Gravity { id: gr }
		Turbulence { id: tu }
		Wander { id: wa }
		GroupGoal { id: gg }
		SpriteGoal { id: sg }
		Affector { id: af }
		ParticleGroup { id: pg; name: "pg" }
	}
	ParticleSystem { id: sys2 }
	PointDirection { id: pd }
	AngleDirection { id: ad }
	TargetDirection { id: td }
	CumulativeDirection { id: cd; PointDirection {} PointDirection {} }
	EllipseShape { id: es }
	RectangleShape { id: rs }
	LineShape { id: ls }
	MaskShape { id: ms }
	Gravity { id: g2; magnitude: 30 }
	Gravity { id: g3; acceleration: 12 }
	property int pausedN: 0
	property int runningN: 0
	Connections { target: sys2; function onPausedChanged() { ++root.pausedN } function onRunningChanged() { ++root.runningN } }
	Component.onCompleted: {
		dump("sys", sys, "running paused empty start stop restart pause resume reset")
		dump("sys2", sys2, "running paused empty")
		const e = "group shape enabled startTime emitRate lifeSpan lifeSpanVariation maximumEmitted size endSize sizeVariation velocity acceleration velocityFromMovement burst pulse width height"
		dump("em", em, "system " + e)
		dump("tr", tr, e + " follow emitRatePerParticle emitShape emitHeight emitWidth")
		dump("ip", ip, "system groups source sprites status colorTable sizeTable opacityTable colorVariation redVariation greenVariation blueVariation alpha alphaVariation rotation rotationVariation rotationVelocity rotationVelocityVariation autoRotation xVector yVector spritesInterpolate entryEffect")
		results.push("ip.color " + ip.color)
		dump("itp", itp, "groups fade delegate freeze unfreeze take give")
		const a = "groups whenCollidingWith enabled once shape "
		dump("age", age, "system " + a + "lifeLeft advancePosition")
		dump("att", att, a + "strength pointX pointY affectedParameter proportionalToDistance")
		dump("fr", fr, a + "factor threshold")
		dump("gr", gr, a + "magnitude acceleration angle")
		dump("tu", tu, a + "strength noiseSource")
		dump("wa", wa, a + "pace xVariance yVariance affectedParameter")
		dump("gg", gg, a + "goalState jump")
		dump("sg", sg, a + "goalState jump systemStates")
		dump("af", af, a + "relative position velocity acceleration")
		dump("pg", pg, "system name duration durationVariation randomStart to")
		dump("pd", pd, "x y xVariation yVariation")
		dump("ad", ad, "angle magnitude angleVariation magnitudeVariation")
		dump("td", td, "targetX targetY targetItem targetVariation proportionalMagnitude magnitude magnitudeVariation")
		dump("cd", cd, "directions")
		dump("es", es, "fill"); dump("rs", rs, "fill"); dump("ls", ls, "mirrored"); dump("ms", ms, "source")
		dump("g2", g2, "magnitude acceleration"); dump("g3", g3, "magnitude acceleration")
		results.push("enums " + [Emitter.InfiniteLife, TrailEmitter.ParticleSize, ImageParticle.Null, ImageParticle.Ready, ImageParticle.Loading, ImageParticle.Error, ImageParticle.None, ImageParticle.Fade, ImageParticle.Scale,
			Attractor.Constant, Attractor.Linear, Attractor.Quadratic, Attractor.InverseLinear, Attractor.InverseQuadratic, Attractor.Position, Attractor.Velocity, Attractor.Acceleration, Wander.Position, Wander.Velocity, Wander.Acceleration].join(" "))
		results.push("groups " + JSON.stringify(ip.groups) + JSON.stringify(itp.groups))
		em.system = null; results.push("no system " + em.system); em.system = sys; results.push("system " + (em.system === sys))
		ip.color = "red"; ip.alpha = .5; ip.colorVariation = .25; results.push("ip " + ip.color + " " + ip.alpha + " " + ip.colorVariation)
		em.endSize = 4; em.emitRate = 2.5; em.lifeSpan = Emitter.InfiniteLife; results.push("em " + em.endSize + " " + em.emitRate + " " + em.lifeSpan)
		sys2.pause(); results.push("paused " + sys2.paused + sys2.running); sys2.resume(); results.push("resumed " + sys2.paused + sys2.running)
		sys2.pause(); sys2.stop(); results.push("stopped " + sys2.paused + sys2.running); sys2.start(); sys2.restart(); results.push("restarted " + sys2.paused + sys2.running + pausedN + runningN)
		pg.name = "other"; pg.to = {a: 1, b: 2}; results.push("pg " + pg.name + JSON.stringify(pg.to))
	}
}
