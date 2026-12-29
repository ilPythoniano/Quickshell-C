import QtQuick
import QtQuick.Effects
Rectangle { id: r; property var results: []; width: 400; height: 200; color: "#dddddd"
	Rectangle { id: a; x: 40; y: 40; width: 100; height: 60; radius: 10; color: "red"; layer.enabled: true
		layer.effect: MultiEffect { shadowEnabled: true; shadowScale: 1.3; shadowBlur: 0; shadowColor: "black"; shadowOpacity: .6; shadowVerticalOffset: 10; shadowHorizontalOffset: 4 } }
	Rectangle { id: b; x: 230; y: 50; width: 100; height: 60; radius: 10; color: "blue"; layer.enabled: true
		layer.effect: MultiEffect { shadowEnabled: true; shadowScale: .8; shadowBlur: .5; shadowColor: "black"; shadowVerticalOffset: 30 } }
	Timer { interval: 400; running: true; onTriggered: r.grabToImage(g => results.push("saved " + g.saveToFile("out.png"))) }
}
