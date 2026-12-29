import Quickshell
import QtQuick
import QtQuick.Window
ShellRoot {
	FloatingWindow {
		id: f
		implicitWidth: 300; implicitHeight: 200
		Item { id: it; anchors.fill: parent
			Rectangle { id: sh; x: 10; y: 20; width: 100; height: 50; transform: Shear { xFactor: .5; yFactor: .25; origin.x: 5; origin.y: 7 } }
			Rectangle { id: sa; x: 10; y: 20; width: 100; height: 50; transform: Shear { xAngle: 20; yAngle: 10 } }
			Text { id: t; text: Screen.width + "x" + Screen.height + " " + Screen.name + " " + Screen.desktopAvailableWidth + " " + Screen.virtualX + " " + Screen.orientation + " " + Screen.primaryOrientation + " " + Screen.devicePixelRatio }
		}
		onFullscreenChanged: console.log("fullscreen", fullscreen, width, height)
		onMaximizedChanged: console.log("maximized", maximized)
		onClosed: console.log("closed")
	}
	Window { id: w; width: 220; height: 120; title: "w"; minimumWidth: 100; visible: true
		onClosing: e => { console.log("closing"); e.accepted = n++ > 0 }
		property int n: 0
		onVisibilityChanged: console.log("visibility", visibility, visible)
	}
	property int step: 0
	Timer { running: true; repeat: true; interval: 400; onTriggered: {
		const p = (i, x, y) => { const r = i.mapToItem(it, x, y); return r.x.toFixed(3) + "," + r.y.toFixed(3) }
		switch (step++) {
		case 0: console.log(t.text, p(sh, 0, 0), p(sh, 100, 50), p(sa, 100, 50), f.fullscreen, w.visibility); f.fullscreen = true; break
		case 1: f.fullscreen = false; break
		case 2: w.showFullScreen(); break
		case 3: console.log(w.visibility, w.width); w.showNormal(); break
		case 4: w.close(); break
		case 5: console.log(w.visible); w.close(); break
		case 6: console.log(w.visible, w.visibility); w.show(); break
		case 7: console.log(w.visible, w.visibility); w.hide(); break
		case 8: Qt.quit()
		}
	} }
}
