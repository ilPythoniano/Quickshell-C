// up to: .2%, the edges of enlarged frames are filtered a little differently
import QtQuick
Rectangle {
	id: r
	width: 260; height: 130; color: "#ffffff"
	property var results: []
	property string who: ""
	property string sheet: "data:image/svg+xml;utf8,<svg xmlns='http://www.w3.org/2000/svg' width='80' height='60'><rect width='20' height='20' fill='red'/><rect x='20' width='20' height='20' fill='lime'/><rect x='40' width='20' height='20' fill='blue'/><rect x='60' width='20' height='20' fill='black'/><rect y='20' width='20' height='20' fill='orange'/><rect x='20' y='20' width='20' height='20' fill='purple'/><rect x='40' y='20' width='20' height='20' fill='teal'/><circle cx='70' cy='30' r='8' fill='brown'/><rect y='40' width='20' height='20' fill='gold'/></svg>"
	component S: AnimatedSprite { source: r.sheet; frameWidth: 20; frameHeight: 20; frameCount: 9; running: false; interpolate: false }
	Row { x: 5; y: 5; spacing: 5; Repeater { model: 9; S { required property int index; currentFrame: index } } }
	Row { x: 5; y: 30; spacing: 5; Repeater { model: 6; S { required property int index; frameX: 60; frameCount: 6; currentFrame: index } } }
	Row { x: 5; y: 55; spacing: 5; Repeater { model: 4; S { required property int index; frameCount: 4; frameY: 20; reverse: true; currentFrame: index } } }
	Row { x: 120; y: 55; spacing: 5; Repeater { model: 4; S { required property int index; frameCount: 4; currentFrame: index; opacity: 0.5 } } }
	S { x: 5; y: 82; width: 80; height: 40; currentFrame: 7 }
	S { x: 95; y: 82; width: 40; height: 40; currentFrame: 1; smooth: false }
	Timer { interval: 400; running: true; onTriggered: r.grabToImage(g => results.push("saved " + g.saveToFile("out.png"))) }
}
