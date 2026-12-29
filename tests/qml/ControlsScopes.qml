import QtQuick
import QtQuick.Controls
Item {
	id: root
	width: 400; height: 400
	property var results: []
	Item { id: outside; focus: true }
	Component { id: probe; Item { } }
	SearchField { id: a } ComboBox { id: b; editable: true; model: ["x"] } SpinBox { id: c } DoubleSpinBox { id: d } Pane { id: e } Page { id: f } Frame { id: g } GroupBox { id: h } ScrollView { id: i } StackView { id: j } SwipeView { id: k } TabBar { id: l } ToolBar { id: m }
	Button { id: n } ItemDelegate { id: o } Slider { id: p } TextField { id: q } TextArea { id: r } Control { id: s } SplitView { id: t } Dial { id: u } ProgressBar { id: v } Switch { id: w } Container { id: x } Tumbler { id: y } PageIndicator { id: z } ToolButton { id: aa } Label { id: bb } DialogButtonBox { id: cc } MenuBar { id: dd } MonthGrid { id: ee } SwipeDelegate { id: ff } Drawer { id: gg } Popup { id: hh }
	Component.onCompleted: {
		const all = { a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p, q, r, s, t, u, v, w, x, y, z, aa, bb, cc, dd, ee, ff }
		for (let name in all) {
			outside.focus = true
			const kid = probe.createObject(all[name])
			kid.focus = true
			results.push(name + " " + (outside.focus ? "scope" : "plain"))
			kid.destroy()
		}
		c.forceActiveFocus(); results.push(String([c.focus, c.contentItem.focus].join()))
		a.forceActiveFocus(); results.push(String([a.focus, c.focus].join())) // our field takes the focus at once, so that typing works
		d.forceActiveFocus(); results.push(String([d.focus, d.contentItem.focus].join()))
		b.forceActiveFocus(); results.push(String([b.focus, b.contentItem.focus].join()))
	}
}
