import QtQuick
import Quickshell

Scope {
	id: root
	property var results: []
	property var log: []
	function r(...v) { results.push(v.join(" ")) }
	ScriptModel { id: sm; values: ["a", "b", "c"]; onValuesChanged: root.log.push("v" + values.length) }
	Item { Repeater { id: rep; model: sm; Item { required property var modelData; required property int index; property string tag: modelData.id ?? modelData } onItemAdded: (i, it) => root.log.push("+" + i); onItemRemoved: (i) => root.log.push("-" + i) } }
	LazyLoader { id: ll; property int k: 4; Item { width: 7 } }
	LazyLoader { id: l2; loading: true; component: Item { width: 9 } }
	LazyLoader { id: l3; active: true; Item { width: 11 } }
	PersistentProperties { id: pp; reloadableId: "p"; property int n: 3; onLoaded: root.log.push("loaded"); onReloaded: root.log.push("reloaded") }
	SystemClock { id: ck; precision: SystemClock.Minutes }
	SystemClock { id: cks; property int ticks: 0; onDateChanged: ticks++ }
	EasingCurve { id: ec; curve.type: Easing.InQuad }
	ElapsedTimer { id: et }
	Item { id: ta; x: 5; Item { id: tb; x: 7 } }
	TransformWatcher { id: tw; a: ta; b: tb; property int n: 0; onTransformChanged: n++ }
	property alias keep: pp.n
	Component { id: comp; QtObject { property int z: 5 } }
	Timer { interval: 60; running: true; onTriggered: root.go() }
	Timer { interval: 1150; running: true; onTriggered: { root.r("ticks", cks.ticks >= 1 && cks.ticks <= 3); root.r("late", root.log.join(" ")) } }
	function tags() { const o = []; for (let i = 0; i < rep.count; i++) o.push(rep.itemAt(i).tag + rep.itemAt(i).index); return o.join(" ") }
	function go() {
		r("sm", tags(), log.join(" ")); log = [];
		sm.values = ["c", "a", "x"]; r("sm2", tags(), log.join(" ")); log = [];
		sm.values = [{ id: 1, w: 1 }, { id: 2, w: 1 }]; r("sm3", tags()); log = [];
		sm.objectProp = "id"; const keep = rep.itemAt(1); sm.values = [{ id: 2, w: 5 }, { id: 3 }]; r("sm4", tags(), log.join(" "), keep === rep.itemAt(0), keep.modelData.w); log = [];
		sm.objectProp = ""; sm.comparisonMode = ObjectComparison.Structure; sm.values = [{ id: 3 }, { id: 2, w: 5 }]; r("sm5", tags(), log.join(" ")); log = [];
		r("ll", String(ll.item), ll.active, ll.loading); ll.active = true; r("ll2", ll.item.width, ll.active); ll.active = false; r("ll3", String(ll.item), ll.active); r("l2", l2.item.width, l2.active, l2.loading, "l3", l3.item.width);
		r("pp", pp.n, ck.seconds, ck.date.getSeconds(), ck.date.getMilliseconds(), ck.minutes === new Date().getMinutes());
		r("ec", ec.valueAt(0.5), ec.interpolate(0.5, 10, 20)); r("et", et.elapsed() > 0.03 && et.elapsed() < 5, et.elapsedMs() >= 30);
		const n = tw.n; ta.x = 9; const n1 = tw.n; tb.x = 1; r("tw", n1 - n, tw.n - n1);
		r("qs", Quickshell.hasVersion(0, 2), Quickshell.hasVersion(9, 0), Quickshell.iconPath("foo"), Quickshell.iconPath("foo", "bar"), Quickshell.iconPath("nope-no-icon", true) === "", Quickshell.env("QS_NOPE") === null, Quickshell.screens.length, Quickshell.processId > 0);
		r("app", DesktopEntries.byId("one").name, DesktopEntries.byId("ONE").comment, JSON.stringify(DesktopEntries.byId("sub-two").command), DesktopEntries.heuristicLookup("twoclass").id, String(DesktopEntries.byId("hid")), DesktopEntries.applications.values.map(a => a.id).join());
		const e = DesktopEntries.byId("one"); r("act", e.actions.length, e.actions[0].name, JSON.stringify(e.categories), e.noDisplay, e.runInTerminal);
		Quickshell.execDetached(["sh", "-c", "echo ok > \"$XDG_RUNTIME_DIR/det\""]); Quickshell.execDetached({ command: ["touch", "det2"], workingDirectory: Quickshell.env("XDG_RUNTIME_DIR") });
		r("dir", Quickshell.dataDir.endsWith("/quickshell/by-shell/tid"), Quickshell.statePath("x").endsWith("/tid/x"));
	}
}
