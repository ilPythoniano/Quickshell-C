import QtQuick
import QtQml.Models

// Repeater, Loader, ListModel, Flickable, ListView, GridView: geometry and bookkeeping.
Item {
	id: root
	width: 400; height: 400
	property var results: []
	property var log: []
	function r(n, ...v) { results.push(n + ": " + v.map(x => typeof x === "number" ? +x.toFixed(2) : x).join(" ")) }
	function kids(it) { const o = []; for (const c of it.children) o.push(c.objectName + "@" + c.x + "," + c.y); return o.join(" ") }

	Row {
		id: row; spacing: 2
		Repeater { id: rep; model: 3; Rectangle { required property int index; objectName: "r" + index; width: 10 + index; height: 10 } }
		Rectangle { objectName: "tail"; width: 5; height: 5 }
	}
	property var arr: ["a", "b", "c"]
	Column {
		id: col
		Repeater { id: rep2; model: root.arr; onItemAdded: (i, it) => root.log.push("+" + i + it.objectName); onItemRemoved: (i, it) => root.log.push("-" + i + it.objectName)
			delegate: Rectangle { objectName: modelData + index; width: 10; height: 4 } }
	}
	ListModel { id: lm
		ListElement { name: "one"; n: 1; on: true }
		ListElement { name: "two"; n: 2; on: false }
	}
	Column { id: col2
		Repeater { id: rep3; model: lm; Rectangle { objectName: name + index + (model.on ? "!" : ""); width: n; height: 3; property int twice: n * 2; function bump() { model.n = 50; } } }
	}
	Loader { id: ld1; property int extra: 7; sourceComponent: Rectangle { width: 33; height: 44; property int seen: extra } }
	Loader { id: ld2; width: 100; height: 50; sourceComponent: Rectangle { width: 33; height: 44 } }
	Loader { id: ld3; active: false; sourceComponent: Item { width: 5 } onLoaded: root.log.push("loaded") }
	Loader { id: ld4; sourceComponent: Item { implicitWidth: 12; implicitHeight: 13 } }
	Loader { id: ld5; anchors.fill: row; sourceComponent: Rectangle { } }

	Flickable { id: fl; width: 100; height: 100; contentWidth: 300; contentHeight: 1000; topMargin: 5; Rectangle { id: inner; width: 300; height: 1000 } }
	ListView { id: lv; width: 100; height: 100; spacing: 5; cacheBuffer: 0; model: 50
		delegate: Rectangle { required property int index; objectName: "d" + index; width: 100; height: 20; property bool cur: ListView.isCurrentItem; property var vw: ListView.view }
		header: Rectangle { width: 100; height: 15 }
		footer: Rectangle { width: 100; height: 25 } }
	ListModel { id: lm2 }
	ListView { id: lv2; width: 100; height: 100; cacheBuffer: 0; model: lm2; delegate: Rectangle { objectName: t; width: 100; height: h } }
	ListView { id: lvh; width: 100; height: 20; orientation: ListView.Horizontal; model: ["x", "yy", "zzz"]; delegate: Rectangle { objectName: modelData; width: modelData.length * 10; height: 20 } }
	ListView { id: lvb; width: 100; height: 100; verticalLayoutDirection: ListView.BottomToTop; model: 3; delegate: Rectangle { width: 100; height: 10 } }
	ListView { id: lve; width: 100; height: 100; model: 0; delegate: Item { } }
	GridView { id: gv; width: 100; height: 90; cellWidth: 30; cellHeight: 40; cacheBuffer: 0; model: 20; delegate: Rectangle { width: 28; height: 38 } }

	Timer { interval: 40; running: true; onTriggered: root.go() }
	function go() {
		r("row", kids(row), row.width, row.implicitWidth, rep.count, rep.itemAt(1).objectName, String(rep.itemAt(9)));
		rep.model = 1; r("row1", kids(row), rep.count);
		r("col", kids(col), log.join(" ")); log = [];
		arr = ["z", "b"]; r("col-set", kids(col), log.join(" ")); log = [];
		r("lm", kids(col2), lm.count, lm.get(0).name, lm.get(1).n);
		lm.append({ name: "three", n: 3, on: true }); lm.insert(0, { name: "zero", n: 9, on: false }); r("lm-ins", kids(col2), lm.count);
		lm.setProperty(1, "n", 20); r("lm-set", rep3.itemAt(1).width, rep3.itemAt(1).twice);
		lm.get(2).name = "TWO"; r("lm-get", rep3.itemAt(2).objectName);
		rep3.itemAt(3).bump(); r("lm-write", lm.get(3).n, rep3.itemAt(3).twice);
		lm.move(0, 2, 1); r("lm-move", kids(col2)); lm.remove(1); r("lm-rem", kids(col2)); lm.clear(); r("lm-clear", lm.count, rep3.count);
		r("ld1", ld1.width, ld1.height, ld1.implicitWidth, ld1.item.seen, ld1.status, ld1.progress);
		ld1.item.width = 60; r("ld1b", ld1.width, ld1.implicitWidth);
		r("ld2", ld2.item.width, ld2.item.height, ld2.implicitWidth); r("ld3", String(ld3.item), ld3.status, ld3.width);
		ld3.active = true; r("ld3on", ld3.item.width, ld3.status, log.join(" ")); ld3.active = false; r("ld3off", String(ld3.item), ld3.status, ld3.width);
		r("ld4", ld4.width, ld4.height, ld4.item.width); r("ld5", ld5.item.width === row.width, ld5.item.height === row.height);
		r("fl", fl.contentY, fl.atYBeginning, fl.atYEnd, fl.visibleArea.yPosition, fl.visibleArea.heightRatio, fl.visibleArea.widthRatio, inner.parent === fl.contentItem, fl.children.length);
		fl.contentY = 450; r("fl-mid", fl.contentItem.y, fl.atYBeginning, fl.visibleArea.yPosition); fl.contentY = 900; r("fl-end", fl.atYEnd, fl.visibleArea.yPosition);
		r("lv", lv.count, lv.contentHeight, lv.contentY, lv.originY, lv.currentIndex, lv.currentItem.objectName, lv.currentItem.y, lv.headerItem.y, lv.footerItem.y, lv.currentItem.vw === lv);
		lv.currentIndex = 2; r("lv-cur", lv.currentItem.objectName, lv.currentItem.cur, lv.itemAtIndex(1).cur, lv.indexAt(5, 30), lv.itemAt(5, 30).objectName);
		lv.positionViewAtIndex(30, ListView.Beginning); r("lv-30", lv.contentY, lv.itemAtIndex(30).y, String(lv.itemAtIndex(5)), lv.contentHeight);
		lv.positionViewAtIndex(30, ListView.Center); r("lv-30c", lv.contentY); lv.positionViewAtIndex(30, ListView.End); r("lv-30e", lv.contentY);
		lv.positionViewAtEnd(); r("lv-end", lv.contentY, lv.atYEnd, lv.itemAtIndex(49).y); lv.positionViewAtBeginning(); r("lv-beg", lv.contentY, lv.atYBeginning);
		lv.model = 2; lv.forceLayout(); r("lv-2", lv.count, lv.contentHeight, lv.contentY, lv.currentIndex);
		for (let i = 0; i < 10; i++) lm2.append({ t: "i" + i, h: 10 + i }); lv2.forceLayout();
		r("lv2", lv2.count, lv2.contentHeight, lv2.currentIndex, lv2.itemAtIndex(3).y); lv2.currentIndex = 3;
		lm2.insert(1, { t: "new", h: 40 }); lv2.forceLayout(); r("lv2-ins", lv2.currentIndex, lv2.currentItem.objectName, lv2.itemAtIndex(1).objectName, lv2.itemAtIndex(2).y);
		lm2.remove(0); lv2.forceLayout(); r("lv2-rem", lv2.currentIndex, lv2.currentItem.objectName, lv2.itemAtIndex(1).y); lm2.remove(3); lv2.forceLayout(); r("lv2-remcur", lv2.currentIndex, lv2.currentItem.objectName);
		lm2.clear(); lv2.forceLayout(); r("lv2-clr", lv2.count, lv2.currentIndex, String(lv2.currentItem), lv2.contentHeight);
		r("lvh", lvh.contentWidth, lvh.itemAtIndex(2).x, lvh.contentHeight); r("lvb", lvb.contentY, lvb.itemAtIndex(0).y, lvb.itemAtIndex(2).y, lvb.originY, lvb.contentHeight);
		r("lve", lve.count, lve.currentIndex, String(lve.currentItem), lve.contentHeight);
		r("gv", gv.contentHeight, gv.itemAtIndex(4).x, gv.itemAtIndex(4).y, gv.count, gv.currentIndex, gv.indexAt(65, 45)); gv.positionViewAtIndex(15, GridView.Beginning); r("gv-15", gv.contentY, gv.itemAtIndex(15).y);
		gv.moveCurrentIndexDown(); r("gv-down", gv.currentIndex); gv.moveCurrentIndexRight(); r("gv-right", gv.currentIndex);
	}
}
