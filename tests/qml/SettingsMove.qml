// run: 1200
// Objects sharing a file, moving between categories and files.
import QtQuick
import QtCore
Item { id: root; property var results: []; property var sig: []; property var cr
	property string dir: StandardPaths.writableLocation(StandardPaths.GenericConfigLocation)
	Settings { id: w; location: root.dir + "/w.ini"; property int inGeneral: 1; onCategoryChanged: root.sig.push("cat") }
	Settings { id: z; location: w.location; category: "Abc"; property int q: 1 }
	Component { id: cc; Settings { property int q: 5; property int only: 1 } }
	Timer { interval: 700; running: true; onTriggered: { const r = root.results
		z.setValue("only", 8); z.setValue("q", 3); r.push("setValue does not touch the property " + z.q)
		cr = cc.createObject(root, {location: w.location, category: "Abc"}); r.push("created " + cr.q + " " + cr.only + " " + z.q)
		cr.q = 6; cr.category = "Other"; r.push("moved " + cr.q + z.value("q") + cr.value("q")); cr.q = 7; cr.category = "Abc"; r.push("back " + cr.q + cr.value("q") + w.value("Other/q"))
		cr.location = root.dir + "/other.ini"; r.push("elsewhere " + cr.q + cr.value("q"))
		w.category = "zz"; r.push(root.sig.join() + w.value("inGeneral")); cr.q = 8; cr.destroy() } }
	Settings { id: o; location: root.dir + "/other.ini"; category: "Abc" }
	Timer { interval: 850; running: true; onTriggered: { root.results.push("destroyed " + z.value("q") + o.value("q") + z.value("only")) } }
}
