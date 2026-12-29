import QtQuick
import QtQuick.Effects
Rectangle {
	id: r
	width: 440; height: 330; color: "#ffffff"
	property var results: []
	component Src: Item { width: 80; height: 80; Rectangle { x: 15; y: 15; width: 50; height: 50; color: "#c0392b"; radius: 8 } Rectangle { x: 30; y: 30; width: 20; height: 20; color: "#2ecc71" } }
	Src { id: s1; x: 10; y: 10; visible: false }
	MultiEffect { source: s1; anchors.fill: s1; blurEnabled: true; blur: 1; blurMax: 32 }
	Src { id: s2; x: 110; y: 10; visible: false }
	MultiEffect { source: s2; anchors.fill: s2; blurEnabled: true; blur: 0.5; blurMax: 16 }
	Src { id: s3; x: 210; y: 10; visible: false }
	MultiEffect { source: s3; anchors.fill: s3; shadowEnabled: true; shadowBlur: 0.5; shadowHorizontalOffset: 6; shadowVerticalOffset: 8; shadowColor: "#000000" }
	Src { id: s4; x: 310; y: 10; visible: false }
	MultiEffect { source: s4; anchors.fill: s4; colorization: 0.7; colorizationColor: "#3366ff" }
	Src { id: s5; x: 10; y: 110; visible: false }
	MultiEffect { source: s5; anchors.fill: s5; saturation: -1 }
	Src { id: s6; x: 110; y: 110; visible: false }
	MultiEffect { source: s6; anchors.fill: s6; brightness: 0.3; contrast: 0.4 }
	Src { id: s7; x: 210; y: 110; visible: false }
	Item { id: m; width: 80; height: 80; layer.enabled: true; visible: false; Rectangle { anchors.fill: parent; anchors.margins: 10; radius: 30; color: "black" } }
	MultiEffect { source: s7; anchors.fill: s7; maskEnabled: true; maskSource: m }
	Src { id: s8; x: 310; y: 110; visible: false }
	MultiEffect { source: s8; anchors.fill: s8; maskEnabled: true; maskSource: m; maskInverted: true }
	RectangularShadow { x: 25; y: 225; width: 60; height: 60; radius: 10; blur: 20; spread: 2; color: "#800000ff"; offset.x: 4; offset.y: 4 }
	Src { x: 110; y: 210; opacity: 0.5; layer.enabled: true }
	Src { x: 210; y: 210; layer.enabled: true; layer.effect: MultiEffect { blurEnabled: true; blur: 0.25; blurMax: 64 } }
	Src { id: s9; x: 310; y: 210; visible: false }
	MultiEffect { source: s9; anchors.fill: s9; shadowEnabled: true; shadowOpacity: 0.6; shadowBlur: 1; shadowScale: 1.1; shadowColor: "purple" }
	Timer { interval: 400; running: true; onTriggered: r.grabToImage(g => results.push("saved " + g.saveToFile("out.png"))) }
}
