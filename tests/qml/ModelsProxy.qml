import QtQuick
import QtQml.Models
Item { id: t; property var results: []
 ListModel { id: lm; ListElement { name: "b10"; n: 3; on: true } ListElement { name: "B2"; n: 1; on: false } ListElement { name: "a"; n: 2; on: true } ListElement { name: "é"; n: 1; on: true } ListElement { name: "b1"; n: 3; on: false } }
 ListModel { id: l2; ListElement { name: "b10" } ListElement { name: "B2" } ListElement { name: "a" } ListElement { name: "é" } ListElement { name: "b1" } ListElement { name: "e" } ListElement { name: "b02" } ListElement { name: "Z" } ListElement { name: "9" } ListElement { name: "10" } }
 component R: QtObject { property int n; property string name }
 function p(n, x) { results.push(n + ": " + x) }
 function g() { let r = []; for (let i = 0; i < rp.count; i++) r.push(rp.itemAt(i).name + ":" + rp.itemAt(i).index); return r.join() }
 Repeater { id: rp; Item { required property int index; required property string name } }
 SortFilterProxyModel { id: a; model: lm; sorters: [RoleSorter { id: rs; roleName: "n" }, StringSorter { id: ss; roleName: "name"; enabled: false }] }
 SortFilterProxyModel { id: f; model: lm; filters: [ValueFilter { id: vf; roleName: "on"; value: true; enabled: false }, RangeFilter { id: rf; roleName: "n" }, RegExpFilter { id: xf; roleName: "name" }, AnyOfFilter { id: an } ] }
 SortFilterProxyModel { id: h; model: lm; sorters: FunctionSorter { id: fs; property int dir: 1; function sort(x: R, y: R): int { return dir * (x.n - y.n) } } }
 SortFilterProxyModel { id: l; model: l2; sorters: StringSorter { id: ls; roleName: "name"; locale: Qt.locale("en_US") } }
 SortFilterProxyModel { id: o; model: lm; filters: AnyOfFilter { ValueFilter { roleName: "n"; value: 2 } RegExpFilter { roleName: "name"; regExp: /^B/ } } }
 Component.onCompleted: {
  rp.model = a; p("a", g()); p("x", [a.dynamicSortFilter, a.recursiveFiltering, a.autoAcceptChildRows, a.sorters.length, a.filters.length, rs.sortOrder, rs.priority, rs.enabled, rs.column, ss.caseSensitivity, ss.ignorePunctuation, ss.numericMode, vf.inverted, vf.column])
  rs.sortOrder = Qt.DescendingOrder; p("desc", g()); rs.sortOrder = Qt.AscendingOrder; ss.enabled = true; p("n+name", g()); rs.enabled = false; p("name", g()); ss.priority = 5; rs.enabled = true; p("prio", g()); rs.priority = 2; p("prio2", g()); a.sorters = []; p("none", g())
  rp.model = f; p("f", g()); vf.enabled = true; p("vf", g()); vf.inverted = true; p("inv", g()); vf.inverted = false; vf.roleName = "n"
  for (let v of [3, "3", 3.4, "3.0", true, "x", null]) { vf.value = v; p(typeof v + v, g()) }
  vf.roleName = "on"; for (let v of [1, 0, 2, "false"]) { vf.value = v; p("on " + typeof v + v, g()) }
  vf.roleName = "nope"; p("nope", g()); vf.roleName = ""; p("norole", g()); vf.enabled = false; rf.minimum = 2; p("min", g()); rf.maximum = 2; p("max", g()); rf.inverted = true; p("rinv", g()); rf.enabled = false; xf.regExp = /1/; p("re", g()); xf.regExp = /B/i; p("re", g())
  rp.model = h; p("fn", g()); fs.dir = -1; p("dir", g()); h.invalidate(); p("invalidate", g())
  rp.model = o; p("any", g()); rp.model = l; p("en", g()); ls.numericMode = true; p("num", g())
 } }
