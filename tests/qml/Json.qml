import QtQml
import Quickshell.Io

// Driven by tests/test_json.c, which sets `dir` and calls step(n), letting the loop run after each step.
QtObject {
	id: root
	property string dir
	property var results: []
	property int checks: 0
	property int steps: 9
	property int updates: 0
	property var atStart
	component Item: JsonObject {
		property string name: "none"
		property int n: 7
	}
	function eq(name, got, want) {
		checks++;
		const g = JSON.stringify(got), w = JSON.stringify(want);
		if (g !== w) results = results.concat([name + ": got " + g + ", want " + w]);
	}
	function taken() { const n = updates; updates = 0; return n; }

	// Reads in.json: every type, conversions, nesting.
	property FileView input: FileView {
		path: root.dir + "/in.json"
		blockLoading: true
		onAdapterUpdated: root.updates++
		JsonAdapter {
			id: a
			property int i: 1
			property int fromStr
			property int rounded
			property int keepInt: 42
			property real r: 0.5
			property bool b
			property bool notB: true
			property string s: "default"
			property string nullStr: "x"
			property string numStr
			property color c: "red"
			property url u
			property date when
			property var v: ({ old: 1 })
			property var same: ({ k: [1, 2] })
			property int bound: root.steps * 2
			readonly property int fixed: 3
			property int missing: 11
			property list<int> ints: [9, 9, 9]
			property list<string> strs
			property list<var> vars
			property JsonObject sub: JsonObject {
				property int deep: 1
				property JsonObject more: JsonObject { property string t: "t0" }
			}
			property Item made
			property Item gone: Item {}
			property list<Item> items: [Item { name: "first" }]
			property list<JsonObject> objs
			property int sameChanged
			onSameChanged: sameChanged++
			function method() { return 1; }
			signal custom()
		}
	}
	// Writes out.json as soon as anything changes.
	property FileView output: FileView {
		id: out
		path: root.dir + "/out.json"
		printErrors: false
		watchChanges: true
		onFileChanged: reload()
		onAdapterUpdated: { root.updates++; writeAdapter(); }
		adapter: JsonAdapter {
			id: o
			property int x
			property int y
			property real z: 0.1
			property var v
			property url u: "file:///a b"
			property color c: "#80ff0000"
			property string s: "\"\\/\u0001\u007fè\n"
			property list<Item> items
			property list<string> none
			property JsonObject sub: JsonObject { property int q: 1 }
			property JsonObject empty: null
			property QtObject other: QtObject {}
			property int zero: 0
			property alias al: o.zero
		}
	}
	property FileView lazy: FileView {
		path: root.dir + "/lazy.json"
		preload: false
		adapter: JsonAdapter { id: l; property int n; onNChanged: if (n == 5) root.lazy.setText('{"n": 6}') }
	}
	property FileView nested: FileView { // a handler replaces the contents while they are being loaded
		id: nest
		path: root.dir + "/nested.json"
		blockWrites: true
		adapter: JsonAdapter {
			id: ne
			property int first
			property int second
			onFirstChanged: if (first == 1) nest.setText('{"first": 2, "second": 20}')
		}
	}
	property FileView bare: FileView { path: root.dir + "/in.json" }
	Component.onCompleted: atStart = [a.i, a.s, a.sub.more.t, a.items.length]
	property var oldItem

	function step(n) {
		switch (n) {
		case 0:
			eq("blockLoading fills at startup", atStart, [5, "text", "t1", 3]);
			eq("no updates while loading", taken(), 0);
			eq("scalars", [a.i, a.fromStr, a.rounded, a.r, a.b, a.notB, a.s, a.nullStr, a.numStr],
				[5, 12, 3, 2.25, true, false, "text", "", "1.5"]);
			eq("refused conversions", [a.keepInt, a.missing, a.fixed], [42, 11, 3]);
			eq("values", [a.c.toString(), a.u.toString(), a.when.getTime(), a.v], ["#0000ff", "http://x/y", 1000, { n: [1, { z: null }] }]);
			eq("equal var is not set again", a.sameChanged, 1); // once for the declaration
			eq("binding does not replace the loaded value", a.bound, 77);
			eq("lists", [a.ints, a.strs, a.vars], [[1, 2, 3], ["a", "5"], [1, "b", { c: 2 }]]);
			eq("nested", [a.sub.deep, a.sub.more.t], [2, "t1"]);
			eq("created object", [a.made.name, a.made.n], ["new", 7]);
			eq("null object", a.gone, null);
			eq("object list", [a.items.length, a.items[0].name, a.items[0].n, a.items[1].name, a.items[2]], [3, "one", 7, "two", null]);
			eq("plain objects", [a.objs.length, a.objs[0] !== null], [1, true]);
			eq("preload: false still loads", l.n, 0);
			bare.writeAdapter();
			break;
		case 1:
			eq("lazy", l.n, 6);
			eq("newer contents win over an interrupted load", [ne.first, ne.second], [2, 20]);
			a.i++; eq("change", taken(), 1);
			a.i = a.i; eq("no change", taken(), 0);
			a.sub.deep++; eq("nested change", taken(), 1);
			a.sub.more.t = "z"; eq("deeper change", taken(), 1);
			a.items[1].name = "zwei"; eq("list element change", taken(), 1);
			a.made.n++; eq("created object change", taken(), 1);
			a.ints = [4]; eq("list change", taken(), 1);
			a.made = null; eq("object replaced", taken(), 1);
			oldItem = a.items[1];
			o.x = 1; o.y = 2;
			eq("own writes do not come back", [o.x, o.y, taken()], [1, 2, 2]);
			break;
		case 2:
			eq("still both", [o.x, o.y, taken()], [1, 2, 0]);
			eq("file", JSON.parse(out.text()).y, 2);
			o.v = { b: [], B: {}, a: [1, [2]], u: undefined, f: () => 1, d: new Date(0), i: Infinity };
			break;
		case 3: // out.json was replaced from outside
			eq("external change", [o.x, o.y, o.items.length, o.items[0].name, o.items[0].n, o.sub.q], [10, 20, 2, "i0", 7, 5]);
			taken();
			oldItem = o.items[1];
			o.items[1].n = 99;
			eq("loaded element is tracked", taken(), 1);
			break;
		case 4: // shrunk to one
			eq("shrunk", [o.items.length, o.items[0].name], [1, "j0"]);
			eq("dropped object is destroyed", oldItem, null);
			break;
		case 5: { // malformed
			eq("malformed input keeps the values", [o.x, o.items.length], [10, 1]);
			const c = {}; c.self = c; c.ok = 1;
			taken();
			o.v = c;
			break;
		}
		case 6:
			eq("cyclic", JSON.parse(out.text()).v, { ok: 1, self: null });
			o.v = [0.0001, 0.001, 1e-7, 1e21, 1.5e20, 12345678901234567, -0, 123456.789, 1.7976931348623157e308, 0.00012, -2.5, 1.25e19];
			break;
		case 7:
			o.x = 1000;
			input.setText('{"items": null, "ints": null, "sub": 5, "strs": {}, "same": {"k": [1, 2]}, "v": null}');
			break;
		case 8:
			eq("equal var again", a.sameChanged, 1);
			eq("mismatched lists and objects", [a.items.length, a.ints, a.sub.deep, a.strs, a.v], [0, [4], 3, ["a", "5"], null]);
			break;
		}
	}
}
