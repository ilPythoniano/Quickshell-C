// run: 1500
import QtQuick
Item {
	id: root
	property var results: []
	property string sheet: "data:image/svg+xml;utf8,<svg xmlns='http://www.w3.org/2000/svg' width='40' height='20'><rect width='10' height='10' fill='red'/><rect x='10' width='10' height='10' fill='lime'/><rect x='20' width='10' height='10' fill='blue'/><rect x='30' width='10' height='10' fill='black'/></svg>"
	property var log: []
	AnimatedSprite { id: d }
	AnimatedSprite { id: a; source: root.sheet; frameCount: 4; frameWidth: 10; frameHeight: 10; frameDuration: 60; loops: 2; interpolate: false; onFinished: root.log.push("fin " + running + currentFrame); onRunningChanged: root.log.push("run " + running) }
	AnimatedSprite { id: b; source: root.sheet; frameCount: 4; frameWidth: 10; frameHeight: 10; frameDuration: 60; loops: 1; finishBehavior: AnimatedSprite.FinishAtFinalFrame; onFinished: root.log.push("finb " + currentFrame) }
	AnimatedSprite { id: c; source: root.sheet; frameCount: 4; frameWidth: 10; frameHeight: 10; running: false; width: 50 }
	AnimatedSprite { id: e; source: root.sheet; frameCount: 4; frameWidth: 10; frameHeight: 10; frameRate: 20; reverse: true; paused: false }
	SpriteSequence { id: s; width: 10; height: 10; interpolate: false
		Sprite { name: "one"; source: root.sheet; frameCount: 2; frameWidth: 10; frameHeight: 10; frameDuration: 50; to: { "two": 1 } }
		Sprite { name: "two"; source: root.sheet; frameCount: 2; frameX: 20; frameWidth: 10; frameHeight: 10; frameDuration: 50; to: { "two": 1 } }
		Sprite { name: "three"; source: root.sheet; frameCount: 1; frameWidth: 10; frameHeight: 10; frameDuration: 50; to: { "one": 1 } }
		onCurrentSpriteChanged: root.log.push("cur " + currentSprite)
	}
	Sprite { id: sp }
	function p(n, o, k) { results.push(n + " " + k.map(x => String(o[x])).join()) }
	Component.onCompleted: {
		p("d", d, ["running", "interpolate", "source", "reverse", "frameSync", "frameCount", "frameHeight", "frameWidth", "frameX", "frameY", "frameRate", "frameDuration", "loops", "paused", "currentFrame", "finishBehavior", "implicitWidth", "implicitHeight"])
		p("sp", sp, ["name", "source", "reverse", "frameSync", "frameCount", "frameHeight", "frameWidth", "frameX", "frameY", "frameRate", "frameRateVariation", "frameDuration", "frameDurationVariation"])
		p("s", s, ["running", "interpolate", "goalSprite", "currentSprite", "implicitWidth"])
		p("c", c, ["implicitWidth", "implicitHeight", "currentFrame", "frameRate", "frameDuration"])
	}
	property int n: 0
	Timer { interval: 700; running: true; onTriggered: {
		root.results.push(root.log.join(";")); root.p("a", a, ["running", "currentFrame"]); root.p("b", b, ["running", "currentFrame"])
		c.advance(); root.p("c", c, ["currentFrame"]); c.advance(2); root.p("c", c, ["currentFrame"]); c.advance(); root.p("c", c, ["currentFrame"]); c.currentFrame = 2; root.p("c", c, ["currentFrame"])
		e.pause(); root.p("e", e, ["running", "paused"]); const f = e.currentFrame; e.resume(); root.p("e", e, ["running", "paused"]); e.stop(); root.p("e", e, ["running", "paused"]); e.start(); root.p("e", e, ["running"])
		g.currentFrame = 7; g.advance(-1); root.p("g", g, ["currentFrame"]); g.frameRate = 10; root.p("g", g, ["frameRate", "frameDuration"]); g.frameRate = undefined; root.p("g", g, ["frameRate", "frameDuration"]); g.start(); g.pause(); g.restart(); root.p("g", g, ["running", "paused", "currentFrame"])
		root.log = []; s.jumpTo("three"); root.p("s", s, ["currentSprite"]); s.goalSprite = "one"; again.start()
	} }
	AnimatedSprite { id: g; source: root.sheet; frameCount: 3; frameWidth: 10; frameHeight: 10; frameDuration: 40; running: false }
	Timer { id: again; interval: 400; onTriggered: { root.results.push(root.log.join(";")); root.p("s", s, ["currentSprite", "goalSprite"]) } }
}
