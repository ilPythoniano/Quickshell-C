import QtQuick
import QtQml.Models
Item { id: t; property var results: []
 ListModel { id: lm; ListElement { name: "a"; n: 3 } ListElement { name: "b"; n: 1 } ListElement { name: "c"; n: 2 } ListElement { name: "d"; n: 9 } ListElement { name: "e"; n: 5 } }
 ListModel { id: lm2; ListElement { name: "z" } }
 ItemSelectionModel { id: s; model: lm
  onCurrentChanged: (c, p) => t.results.push("cur " + c.row + " < " + p.row)
  onCurrentRowChanged: (c, p) => t.results.push("curRow " + c.row + " < " + p.row)
  onCurrentColumnChanged: (c, p) => t.results.push("curCol " + c.column + " < " + p.column)
  onSelectionChanged: (a, b) => t.results.push("sel +" + f(a) + " -" + f(b))
  onHasSelectionChanged: t.results.push("has " + hasSelection)
  onCurrentIndexChanged: t.results.push("ci")
  onSelectedIndexesChanged: t.results.push("si " + selectedIndexes.map(i => i.row) + " of " + lm.count)
  property int cr: currentIndex.row; property bool is1: currentIndex === lm.index(1, 0) }
 ItemSelectionModel { id: e }
 function f(a) { let r = []; for (let i = 0; i < a.length; i++) r.push(a[i].top + ".." + a[i].bottom + "x" + a[i].left + ".." + a[i].right); return "[" + r + "]" }
 function g() { let r = s.selectedIndexes.map(i => i.row); return r.join() + " cur " + s.currentIndex.row + " " + s.currentIndex.valid + " sel " + f(s.selection) }
 function p(n, x) { results.push(n + ": " + x) }
 function tr(n, fn) { let v; try { v = fn() } catch (e) { v = "throw " + e } p(n, v) }
 Component.onCompleted: {
  let i = lm.index(1, 0), M = ItemSelectionModel
  p("str", String(i).replace(/0x[^0]\w+/g, "P").replace(/QQml/g, "")); p("inv", String(lm.index(9, 0))); p("type", typeof i); p("keys", Object.keys(i)); 
  p("eq", (i == lm.index(1, 0)) + " " + (i === lm.index(1, 0)) + " " + (i === lm.index(2, 0)) + " " + (lm.index(-1, 0) === e.currentIndex) + " " + (lm.index(9,0) === lm.index(8,0)))
  p("f", [i.row, i.column, i.valid, i.parent.valid, i.parent.row, i.model === lm, i.internalId]); let bad = lm.index(9,0); p("bad", [bad.row, bad.column, bad.valid, bad.model, bad.internalId])
  tr("col1", () => lm.index(1, 1).valid)
  let R = [0, 1].find(r => lm.data(i, r) === "b"); tr("data", () => [lm.data(i, R), lm.data(i, 1 - R), lm.data(i, 2), lm.data(lm.index(-1, 0), R)])
  tr("rc", () => [lm.rowCount(), lm.rowCount(i), lm.columnCount(), lm.hasIndex(1,0), lm.hasIndex(5,0)])
  tr("match", () => [lm.match(lm.index(0,0), R, "c", 1, 0).map(x=>x.row), lm.match(lm.index(3,0), R, "C").map(x=>x.row), lm.match(lm.index(3,0), R, "C", -1, Qt.MatchStartsWith).length])
  tr("enum", () => [M.NoUpdate, M.Clear, M.Select, M.Deselect, M.Toggle, M.Current, M.Rows, M.Columns, M.SelectCurrent, M.ToggleCurrent, M.ClearAndSelect])
  p("init", g()); p("types", s.selectedIndexes.length + " " + s.selection.length)
  s.select(i, M.Select); p("a", g()); s.select(lm.index(3,0), M.Select); p("b", g()); s.select(lm.index(2,0), M.Toggle); p("c", g()); p("r0", String(s.selection[0]).replace(/0x[^0]\w+/g, "P").replace(/QQml/g, "") + " " + Object.keys(s.selection[0]))
  s.select(lm.index(2,0), M.Toggle); p("d", g()); s.select(lm.index(3,0), M.Deselect); p("e", g()); s.select(lm.index(3,0), M.Deselect); p("f", g())
  s.select(lm.index(4,0), M.ClearAndSelect); p("g", g()); s.select(i, M.Select); s.select(i, M.Select); p("h", g())
  s.setCurrentIndex(lm.index(2,0), M.NoUpdate); p("i", g()); s.setCurrentIndex(lm.index(3,0), M.SelectCurrent); p("j", g()); s.setCurrentIndex(lm.index(0,0), M.SelectCurrent); p("k", g())
  s.setCurrentIndex(lm.index(0,0), M.Toggle); p("k2", g())
  p("is", [s.isSelected(i), s.isSelected(lm.index(2,0)), s.isRowSelected(1), s.isColumnSelected(0), s.rowIntersectsSelection(1), s.rowIntersectsSelection(2), s.columnIntersectsSelection(0), s.selectedRows().map(x=>x.row), s.selectedColumns().length, s.isSelected(lm.index(-1,0))])
  tr("isr2", () => s.isRowSelected(1, lm.index(-1,0)))
  p("ref", [s.currentIndex.row, String(s.currentIndex).replace(/0x\w+/g, "P").replace("QQml", "")])
  s.setCurrentIndex(lm.index(2,0), M.ClearAndSelect); s.select(lm.index(4,0), M.Select); p("l", g())
  lm.insert(0, {name: "n", n: 0}); p("ins0", g()); s.select(lm.index(4,0), M.Select); p("m", g()); lm.insert(4, {name: "n", n: 0}); p("ins mid", g())
  lm.remove(0); p("rem0", g() + " bound " + s.cr + s.is1); lm.remove(2); p("rem cur", g()); lm.remove(0, 2); p("rem 2", g()); lm.move(0, 1, 1); p("mv", g())
  s.clearCurrentIndex(); p("ccc", g()); s.setCurrentIndex(lm.index(1,0), M.NoUpdate); s.clearSelection(); p("cs", g()); s.select(lm.index(0,0), M.Select); s.clear(); p("clr", g())
  s.setCurrentIndex(lm.index(1,0), M.Select); s.reset(); p("reset", g()); s.reset(); p("reset2", g())
  s.setCurrentIndex(lm.index(1,0), M.Select); lm.clear(); p("lmclear", g())
  lm.append({name: "x", n: 1}); lm.append({name: "y", n: 1}); lm.append({name: "z", n: 1}); s.select(lm.index(-1,0), M.Select); p("inval", g()); s.select(lm.index(0,0), M.Select|M.Columns); p("cols", g()); s.setCurrentIndex(lm.index(-1,0), M.Clear); p("inv cur", g()); s.setCurrentIndex(lm.index(1,0), M.ClearAndSelect);
  s.model = lm2; p("m2", g()); s.setCurrentIndex(lm2.index(0,0), M.Select); s.model = null; p("null", g()); tr("nosel", () => { e.select(lm.index(0,0), M.Select); return e.hasSelection + " " + e.currentIndex.valid })
  tr("range", () => { s.model = lm; s.select(lm.index(0,0), M.Select); let r = s.selection[0]; return [r.width, r.height, r.valid, r.empty, r.model === lm, r.topLeft.row, r.bottomRight.row, r.parent.valid, r.contains(lm.index(0,0))] })
  tr("sel2", () => { s.select(s.selection, M.Deselect); return g() })
 } }
