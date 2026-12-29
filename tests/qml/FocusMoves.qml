import QtQuick
Item {
	id: root
	property var results: []
	focus: true
	FocusScope { id: s1; Item { id: box; Item { id: in1 } } Item { id: in2 } }
	FocusScope { id: s2; Item { id: in3 } }
	Component { id: c; Item {} }
	property Item late
	function t(n) { results.push(n + " " + [s1, s2, box, in1, in2, in3].map(x => (x.focus ? "f" : "-")).join(" ")) }
	Component.onCompleted: {
		in1.forceActiveFocus(); t("in1")
		box.parent = s2; t("box to s2")
		s2.forceActiveFocus(); t("s2")
		s1.forceActiveFocus(); t("s1")
		in3.focus = true; t("in3")
		box.parent = s1; t("box back")
		in1.focus = true; t("in1 again")
		in1.parent = null; t("in1 out")
		in1.parent = box; t("in1 in")
		late = c.createObject(s2); late.forceActiveFocus(); t("late")
		late.parent = s1; t("late moved")
		late.destroy()
		again.start()
	}
	Timer { id: again; interval: 30; onTriggered: { t("destroyed"); s1.forceActiveFocus(); t("s1"); s2.forceActiveFocus(); t("s2") } }
}
