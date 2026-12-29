import QtQuick
import QtQml.Models
Item { id: t; property var results: []
 ListModel { id: lm; ListElement { name: "b10"; n: 3; on: true } ListElement { name: "B2"; n: 1; on: false } ListElement { name: "a"; n: 2; on: true } ListElement { name: "é"; n: 1; on: true } ListElement { name: "b1"; n: 3; on: false } }
 SortFilterProxyModel { id: a; model: lm; sorters: RoleSorter { id: rs; roleName: "n" } filters: ValueFilter { id: vf; roleName: "on"; value: true; enabled: false } }
 ItemSelectionModel { id: s; model: a }
 Repeater { id: rp; model: a; Item { required property int index; required property string name; required property int n; required property var model } }
 function g() { let r = []; for (let i = 0; i < rp.count; i++) { let d = rp.itemAt(i); r.push(d.name + ":" + d.index + d.n) } return r.join() + " sel " + s.selectedIndexes.map(i => i.row).sort() + " cur " + s.currentIndex.row }
 function p(n) { results.push(n + ": " + g()) }
 Component.onCompleted: { let q = a.index(0, 0); p("a"); results.push(String([a.rowCount(), a.mapToSource(q).row, a.mapToSource(q).model === lm, a.mapFromSource(lm.index(0,0)).row, a.mapFromSource(lm.index(0,0)).model === a, a.mapToSource(lm.index(0,0)).valid, a.index(9, 0).valid]))
  s.setCurrentIndex(a.index(2, 0), ItemSelectionModel.Select); s.select(a.index(4, 0), ItemSelectionModel.Select); p("sel")
  lm.setProperty(0, "n", 0); p("sp"); lm.append({name: "new", n: 1, on: true}); p("app"); lm.remove(1); p("rem"); lm.move(0, 3, 1); p("mv"); lm.setProperty(2, "name", "ren"); p("ren"); lm.insert(0, {name: "i0", n: 1, on: false}); p("ins0")
  vf.enabled = true; p("filter"); lm.setProperty(0, "on", true); p("comes"); lm.setProperty(1, "on", false); p("goes"); vf.enabled = false; p("all"); rs.sortOrder = Qt.DescendingOrder; p("desc")
  rp.itemAt(0).model.n = -5; p("write"); results.push([0,1,2,3,4,5].map(i => lm.get(i).n).join())
  a.dynamicSortFilter = false; lm.setProperty(0, "n", 99); p("static"); lm.clear(); p("clr") } }
