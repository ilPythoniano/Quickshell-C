// run: 500
import QtQuick
import QtQuick.Controls.Fusion
Item {
	id: top
	width: 800
	height: 600
	property var results: []
	property var log: []
	property bool want: false
	Item {
		id: host
		x: 100; y: 50; width: 200; height: 100
		Popup {
			id: p
			x: 10; y: (parent.height - height) / 2
			onAboutToShow: top.log.push("aboutToShow " + visible)
			onOpened: top.log.push("opened " + visible + " " + p.opened)
			onAboutToHide: top.log.push("aboutToHide " + visible)
			onClosed: top.log.push("closed " + visible + " " + p.opened)
			onVisibleChanged: top.log.push("visible " + visible)
			Rectangle { id: child; implicitWidth: 50; implicitHeight: 30 }
		}
		Popup { id: many; padding: 10; Item { implicitWidth: 50 } Item { implicitWidth: 60 } }
		Popup { id: sized; x: -300; width: 120; height: 40; margins: 6; contentItem: Item { implicitWidth: 5 } background: Rectangle { implicitWidth: 90 } }
		Popup { id: bound; visible: top.want; modal: true; exit: Transition { NumberAnimation { property: "opacity"; to: 0; duration: 60 } } }
		Popup { id: mid; anchors.centerIn: parent; width: 40; height: 20; visible: true }
	}
	Flickable {
		width: 100; height: 50; contentWidth: 100; contentHeight: 200
		ScrollBar.vertical: ScrollBar { id: bar; policy: ScrollBar.AlwaysOn; contentItem: Rectangle { implicitWidth: 10; implicitHeight: 4 } }
		contentY: 50
	}
	function at(q) { let m = q.contentItem.mapToItem(top, 0, 0); return Math.round(m.x) + "," + Math.round(m.y) }
	function flush(n) { results.push(n + ": " + log.join("; ")); log = [] }
	Timer { interval: 60; running: true; onTriggered: {
		results.push("defaults " + [p.visible, p.opened, p.modal, p.dim, p.focus, p.closePolicy, p.padding, p.margins, bound.dim, p.parent === host])
		results.push("enums " + [Popup.NoAutoClose, Popup.CloseOnPressOutside, Popup.CloseOnPressOutsideParent, Popup.CloseOnReleaseOutside, Popup.CloseOnReleaseOutsideParent, Popup.CloseOnEscape])
		results.push("implicit " + [p.implicitWidth, p.implicitHeight, p.width, p.height, p.contentItem.width, many.implicitWidth, many.implicitHeight, sized.implicitWidth])
		results.push("start " + [mid.visible, mid.opened, at(mid)])
		p.open(); top.flush("open"); results.push("at " + at(p) + " y " + p.y)
		host.x = 130; results.push("moved " + at(p))
		p.close(); top.flush("close")
		sized.open(); results.push("sized " + [at(sized), sized.contentItem.width, sized.background.width, sized.background.height])
		top.want = true; results.push("bound " + [bound.visible, bound.opened])
		top.want = false; results.push("leaving " + [bound.visible, bound.opened])
		let c = bar.contentItem
		results.push("bar " + [bar.implicitWidth, c.x, c.y, c.width, c.height].map(v => Math.round(v * 100) / 100))
	} }
	Timer { interval: 300; running: true; onTriggered: {
		results.push("left " + [bound.visible, bound.opened])
		top.want = true; results.push("again " + bound.visible)
	} }
}
