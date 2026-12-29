// run: 320
import QtQuick
import QtQml.Models
Item { id: t; width: 200; height: 400; property var results: []
 property int made: 0
 component T: Item { width: 10; height: 10; property string tag; property int serial; Component.onCompleted: serial = ++t.made }
 ListModel { id: lm; ListElement { kind: "a"; n: 1 } ListElement { kind: "a"; n: 2 } ListElement { kind: "b"; n: 3 } }
 DelegateChooser { id: ch; role: "kind"
   DelegateChoice { roleValue: "a"; T { tag: "A" + index + model.n } }
   DelegateChoice { roleValue: "b"; T { tag: "B" + index + model.n } }
 }
 DelegateChooser { id: ne; role: "kind"
   DelegateChoice { roleValue: "a"; DelegateChooser { role: "n"; DelegateChoice { roleValue: 1; T { tag: "n1" } } DelegateChoice { T { tag: "n*" } } } }
 }
 Repeater { id: r; model: lm; delegate: ch }
 Repeater { id: r2; model: lm; delegate: ne }
 ListView { id: lv; width: 200; height: 100; model: lm; delegate: ch }
 GridView { id: gv; width: 200; height: 300; model: lm; delegate: ch }
 Instantiator { id: ins; model: lm; delegate: ch }
 DelegateModel { id: dm; model: lm; delegate: ch }
 Repeater { id: r3; model: dm }
 property var log: []
 Connections { target: r; function onItemAdded(i, o) { t.log.push("+" + i) } function onItemRemoved(i, o) { if (o) t.log.push("-" + i) } }
 function s(o) { return o ? o.tag + "#" + (o.serial > last ? "new" : "old") : "nul" }
 property int last: 0
 function show(n) { lv.forceLayout(); gv.forceLayout(); let a = []
  for (let v of [r, r2, r3]) { let b = []; for (let i = 0; i < v.count; i++) b.push(s(v.itemAt(i))); a.push(b.join()) }
  for (let v of [lv, gv]) { let b = []; for (let i = 0; i < v.count; i++) b.push(s(v.itemAtIndex(i))); a.push(b.join()) }
  let b = []; for (let i = 0; i < 3; i++) b.push(s(ins.objectAt(i))); a.push(b.join())
  results.push(n + " | " + a.join(" | ")); last = made }
 Component.onCompleted: { log = []; show("start")
  lm.setProperty(1, "n", 5); show("n")
  lm.setProperty(0, "kind", "b"); show("a->b")
  lm.set(2, {kind: "a", n: 8}); show("b->a")
  lm.setProperty(2, "kind", "none"); show("none")
  lm.setProperty(2, "kind", "b"); show("back")
  lm.get(1).kind = "b"; show("get")
  results.push(log.join())
  log = []; ch.role = "n"; show("role"); ch.role = "kind"; show("role back")
  results.push(log.join())
  busy.setProperty(0, "kind", "b"); results.push("busy " + busy.count + rb.count + rb.itemAt(0).tag)
  ld.item.go(); results.push("gone " + (ld.item === null))
 }
 // a handler that changes the model while a row is being replaced, one that takes the view away, one inside the delegate itself
 property var seen: []
 ListModel { id: busy; ListElement { kind: "a"; n: 1 } ListElement { kind: "a"; n: 2 } ListElement { kind: "b"; n: 3 } }
 Repeater { id: rb; model: busy; delegate: ch; onItemRemoved: (i, o) => { t.seen.push(i); if (t.seen.length == 1) busy.remove(1) } }
 Loader { id: ld; sourceComponent: Item { function go() { m2.setProperty(0, "kind", "b") }
   ListModel { id: m2; ListElement { kind: "a"; n: 1 } ListElement { kind: "a"; n: 2 } }
   Repeater { model: m2; delegate: ch; onItemRemoved: ld.active = false } } }
 ListModel { id: sm; ListElement { kind: "a"; n: 1 } ListElement { kind: "b"; n: 2 } }
 Repeater { id: rs; model: sm; delegate: DelegateChooser { role: "kind"
   DelegateChoice { roleValue: "a"; T { tag: "self" + n; function flip() { model.kind = "b"; return "ok" } } }
   DelegateChoice { roleValue: "b"; T { tag: "other" + n } } } }
 ListModel { id: pm; ListElement { kind: "a"; n: 1 } ListElement { kind: "zz"; n: 2 } ListElement { kind: "b"; n: 3 } }
 PathView { id: pv; width: 200; height: 100; model: pm; delegate: ch; path: Path { startX: 0; startY: 0; PathLine { x: 100; y: 0 } } }
 function paths(n) { let b = []; for (let i = 0; i < pv.children.length; i++) if (pv.children[i].tag) b.push(pv.children[i].tag); results.push(n + " " + b.sort().join()) }
 Timer { interval: 60; running: true; onTriggered: { t.paths("pv"); pm.setProperty(0, "kind", "b"); results.push(rs.itemAt(0).flip()); results.push([0, 1].map(i => rs.itemAt(i).tag).join()) } }
 Timer { interval: 140; running: true; onTriggered: { t.paths("pv b"); pm.setProperty(1, "kind", "a") } }
 Timer { interval: 220; running: true; onTriggered: t.paths("pv all") }
}
