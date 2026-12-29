// run: 13500
// Header, footer and margins when the current item is the first or the last; sections: where the item is seen.
import QtQuick
Item {
	id: root
	property var results: []
	width: 400; height: 400
	function r(...a) { results.push(a.join(" ")) }
	component L: ListView {
		width: 200; height: 100; model: 50; cacheBuffer: 0; highlightMoveVelocity: 5000
		header: Item { width: 100; height: 30 } footer: Item { width: 100; height: 25 }
		highlight: Item { }
		delegate: Item { required property int index; width: 100; height: 40 }
	}
	L { id: z } L { id: a } L { id: b; topMargin: 7; bottomMargin: 9 } L { id: c; verticalLayoutDirection: ListView.BottomToTop } L { id: d; highlightRangeMode: ListView.ApplyRange; preferredHighlightBegin: 20; preferredHighlightEnd: 70 }
	L { id: e; headerPositioning: ListView.OverlayHeader; footerPositioning: ListView.OverlayFooter }
	ListView { id: h; width: 100; height: 100; orientation: ListView.Horizontal; layoutDirection: Qt.RightToLeft; model: 50; highlightMoveVelocity: 5000; header: Item { width: 30; height: 9 } footer: Item { width: 25; height: 9 } delegate: Item { height: 100; width: 40 } }
	GridView { id: g; width: 200; height: 100; cellWidth: 100; cellHeight: 40; model: 50; header: Item { width: 100; height: 30 } footer: Item { width: 100; height: 25 } delegate: Item {} }
	ListView { id: q; width: 200; height: 100; model: ListModel { id: m } highlightMoveVelocity: 5000; section.property: "g"; section.delegate: Item { width: 100; height: 15 } delegate: Item { width: 100; height: 40 } }
	function s(n) { r(n, [a,b,c,d,e,g].map(l => Math.round(l.contentY)).join(), Math.round(h.contentX), "rel", q.currentItem ? Math.round(q.currentItem.y - q.contentY) : -1) }
	property var steps: [30, 0, 49, 30, 29, 10, 9, 1, 0]
	property int k: 0
	Component.onCompleted: { z.currentIndex = 3; z.positionViewAtIndex(0, ListView.Beginning); for (let i = 0; i < 50; i++) m.append({g: "s" + Math.floor(i / 5)}); t.start(); zt.start() }
	Timer { id: t; interval: 1200; repeat: true; triggeredOnStart: true; onTriggered: { if (k) s("to " + steps[k-1]); if (k < steps.length) for (const l of [a,b,c,d,e,g,q,h]) l.currentIndex = steps[k]; else stop(); k++ } }
	Timer { id: zt; interval: 500; onTriggered: { root.r("z", z.contentY); z.currentIndex = 0; zz.start() } } Timer { id: zz; interval: 500; onTriggered: root.r("z", z.contentY) }
}
