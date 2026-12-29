// run: 700
import QtQuick
import QtQml.XmlListModel
// XmlListModel: queries, roles, the order of its signals, and it as the model of a Repeater and a ListView.
Item {
	id: root
	width: 100; height: 400
	property var results: []
	component M: XmlListModel {
		property var log: []
		XmlListModelRole { name: "id"; attributeName: "id" }
		XmlListModelRole { name: "title"; elementName: "title" }
		XmlListModelRole { name: "lang"; elementName: "title"; attributeName: "lang" }
		XmlListModelRole { name: "href"; elementName: "link"; attributeName: "href" }
		XmlListModelRole { name: "d"; elementName: "d" }
		XmlListModelRole { name: "sa"; elementName: "sub/a" }
		XmlListModelRole { name: "sw"; elementName: "sub/b"; attributeName: "w" }
		XmlListModelRole { name: "v"; elementName: "v" }
		XmlListModelRole { name: "k"; elementName: "v"; attributeName: "k" }
		XmlListModelRole { name: "nk"; attributeName: "n:k" }
		onStatusChanged: log.push("s" + status + "/" + count + "/" + progress)
		onProgressChanged: log.push("p" + progress)
		onCountChanged: log.push("c" + count)
		onSourceChanged: if (root.k) log.push("src")
		onQueryChanged: log.push("q")
	}
	Repeater {
		id: all
		model: ["/rss/channel/item", "/rss/channel", "rss/channel", "//item", "/rss/item", "/RSS/channel/item", "/rss/*/item", ""]
		Item {
			required property string modelData
			property alias m: m
			property alias rep: rep
			M { id: m; source: "XmlModelFeed.xml"; query: modelData }
			Repeater { id: rep; model: m; Item { required property var model; required property int index; property string s: index + JSON.stringify(["id", "title", "lang", "href", "d", "sa", "sw", "v", "k", "nk"].map(r => model[r])) } }
		}
	}
	XmlListModel { id: bad; source: "XmlModelBad.xml"; query: "/r/i"; XmlListModelRole { name: "s"; elementName: "s" } XmlListModelRole { name: "a"; attributeName: "a" } }
	Repeater { id: badRep; model: bad; Item { required property string s; required property string a } }
	M { id: dyn; source: "XmlModelFeed.xml"; query: "/rss/channel/item" }
	ListView { id: view; anchors.fill: parent; model: dyn; delegate: Text { required property string title; required property int index; height: 20; text: index + title } }
	XmlListModel { id: none }
	XmlListModelRole { id: lone }
	property int k: 0
	property var steps: [() => dyn.log.push("start " + view.count + " " + view.itemAtIndex(0).text), () => dyn.reload(), () => dyn.query = "/rss/channel", () => dyn.query = "x", () => dyn.roles[1].elementName = "d",
		() => dyn.source = "XmlModelNone.xml", () => { dyn.source = "XmlModelFeed.xml"; dyn.query = "/rss/item"; dyn.reload() }, () => dyn.source = "XmlModelFeed.xml", () => dyn.source = ""]
	function dump() {
		for (let i = 0; i < all.count; i++) {
			const c = all.itemAt(i)
			results.push(c.modelData + " status " + c.m.status + " count " + c.m.count + " error [" + c.m.errorString() + "] " + c.m.log.join(" "))
			for (let k = 0; k < c.rep.count; k++) results.push("  " + c.rep.itemAt(k).s)
		}
		results.push("bad " + bad.count) // its status differs on purpose: ours is Error
		for (let i = 0; i < badRep.count; i++) results.push("  " + badRep.itemAt(i).s + "|" + badRep.itemAt(i).a)
		results.push([none.status, none.count, none.progress, none.source, none.query, none.roles.length].join())
		results.push([lone.name, lone.elementName, lone.attributeName, dyn.roles.length, dyn.roles[2].name].join())
		results.push([XmlListModel.Null, XmlListModel.Ready, XmlListModel.Loading, XmlListModel.Error].join())
	}
	Timer {
		interval: 40; running: true; repeat: true
		onTriggered: {
			if (root.k) results.push("step " + root.k + " " + dyn.log.join(" ") + " view " + view.count)
			dyn.log = []
			if (root.k < steps.length) steps[root.k++]()
			else { running = false; root.dump() }
		}
	}
}
