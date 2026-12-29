// run: 200
import QtQuick
import QtQuick.Controls.Fusion
Item {
	id: top
	width: 800
	height: 600
	property var results: []
	Page { id: p0 }
	Page { id: p1; width: 200; height: 150; title: "T"; header: ToolBar { id: h1; Label { text: "Hello" } } footer: ToolBar { id: f1 } Rectangle { id: r1; anchors.fill: parent } }
	Page { id: p2; padding: 4; spacing: 3; header: Rectangle { implicitWidth: 80; implicitHeight: 20 } footer: Rectangle { implicitWidth: 300; implicitHeight: 10 } Rectangle { implicitWidth: 50; implicitHeight: 40 } }
	Page { id: p3; header: TabBar { id: tb } contentItem: Rectangle { implicitWidth: 90; implicitHeight: 60 } background: Rectangle { implicitWidth: 100; implicitHeight: 20 } }
	Page { id: p4; width: 100; height: 100; header: Rectangle { visible: false; implicitHeight: 20 } }
	GroupBox { id: g0 }
	GroupBox { id: g1; title: "Hello"; Rectangle { implicitWidth: 100; implicitHeight: 40 } }
	GroupBox { id: g2; title: "A rather long title for it"; width: 200; height: 100; Rectangle { id: r2; anchors.fill: parent } }
	GroupBox { id: g3; spacing: 2; label: Rectangle { implicitWidth: 130; implicitHeight: 10 } background: Rectangle { implicitWidth: 10; implicitHeight: 200 } }
	ToolBar { id: t0 }
	ToolBar { id: t1; position: ToolBar.Footer; ToolButton { text: "Hello" } }
	ToolBar { id: t2; background: Rectangle { implicitWidth: 60; implicitHeight: 50 } }
	ToolSeparator { id: s1 }
	ToolSeparator { id: s2; orientation: Qt.Horizontal }
	ToolSeparator { id: s3; contentItem: Rectangle { implicitWidth: 5; implicitHeight: 30 } }
	MenuSeparator { id: m1 }
	function d(n, o, a) {
		let r = n
		for (let k of a) {
			let v = o
			for (let q of k.split(".")) v = v[q]
			r += " " + k + "=" + (typeof v === "number" ? Math.round(v * 100) / 100 : v)
		}
		results.push(r)
	}
	Timer { interval: 40; running: true; onTriggered: top.report() }
	function report() {
		let size = ["implicitWidth", "implicitHeight", "width", "height", "leftPadding", "rightPadding", "topPadding", "bottomPadding"]
		let box = size.concat("contentItem.x", "contentItem.y", "contentItem.width", "contentItem.height", "availableWidth", "availableHeight")
		let page = box.concat("title", "spacing", "implicitHeaderWidth", "implicitHeaderHeight", "implicitFooterWidth", "implicitFooterHeight", "contentWidth", "contentHeight")
		d("p0", p0, page.concat("header", "footer"))
		d("p1", p1, page.concat("header.x", "header.y", "header.width", "header.height", "footer.y", "footer.width")); d("p2", p2, page.concat("header.y", "footer.y", "footer.width")); d("p3", p3, page); d("p4", p4, page)
		d("r1", r1, ["width", "height"]); d("h1", h1, ["position"]); d("f1", f1, ["position"]); d("tb", tb, ["position", "width"])
		p1.header = null; d("p1 bare", p1, box.slice(2))
		p1.footer.visible = false; d("p1 bare2", p1, box)
		p1.height = 80; d("p1 low", p1, box)
		let grp = box.concat("title", "spacing", "implicitLabelWidth", "implicitLabelHeight", "label.x", "label.y", "label.width", "background.x", "background.y", "background.width", "background.height")
		d("g0", g0, grp); d("g1", g1, grp); d("g2", g2, grp); d("g3", g3, grp); d("r2", r2, ["width", "height"])
		let bar = box.concat("position", "spacing")
		d("t0", t0, bar); d("t1", t1, bar); d("t2", t2, bar)
		d("s1", s1, box.concat("horizontal", "vertical", "orientation")); d("s2", s2, box.concat("horizontal", "vertical")); d("s3", s3, box)
		d("m1", m1, box)
	}
}
