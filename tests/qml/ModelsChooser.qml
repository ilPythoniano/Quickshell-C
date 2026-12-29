// run: 200
import QtQuick
import QtQml.Models
import Qt.labs.qmlmodels as L
Item { id: t; width: 200; height: 400; property var results: []
 property var log: []
 function out(n, r) { let a = []; for (let i = 0; i < r.count; i++) { let o = r.itemAt(i); a.push(o ? o.tag : "null") } results.push(n + " " + a.join(",")) }
 component T: Item { width: 10; height: 10; property string tag }
 ListModel { id: lm; ListElement { kind: "a"; n: 1 } ListElement { kind: "b"; n: 2 } ListElement { kind: "zz"; n: 3 } ListElement { kind: "1"; n: 4 } }
 DelegateChooser { id: ch; role: "kind"
   DelegateChoice { roleValue: "a"; T { tag: "A" + index } }
   DelegateChoice { index: 2; T { tag: "I2" } }
   DelegateChoice { roleValue: 1; T { tag: "one" } }
 }
 DelegateChooser { id: ch0
   DelegateChoice { roleValue: "a"; T { tag: "RV" } }
   DelegateChoice { row: 1; T { tag: "row1" } }
   DelegateChoice { column: 1; T { tag: "col1" } }
   DelegateChoice { index: 0; column: 0; T { tag: "c0" } }
   DelegateChoice { T { tag: "def" } }
 }
 DelegateChooser { id: nest; role: "kind"
   DelegateChoice { roleValue: "a"; DelegateChooser { role: "n"; DelegateChoice { roleValue: 7; T { tag: "never" } } } }
   DelegateChoice { roleValue: "b"; DelegateChooser { role: "n"; DelegateChoice { roleValue: 2; T { tag: "deep" } } } }
   DelegateChoice { T { tag: "def" + index } }
 }
 DelegateChooser { id: num; role: "k"
   DelegateChoice { roleValue: "1"; T { tag: "s1" } }
   DelegateChoice { roleValue: true; T { tag: "true" } }
   DelegateChoice { roleValue: 2; T { tag: "n2" } }
   DelegateChoice { roleValue: undefined; T { tag: "undef" } }
 }
 DelegateChooser { id: md; role: "modelData"
   DelegateChoice { roleValue: "x"; T { tag: "mx" } }
   DelegateChoice { roleValue: 1; T { tag: "m1" } }
 }
 Repeater { id: r1; model: lm; delegate: ch }
 Repeater { id: r2; model: lm; delegate: ch0 }
 Repeater { id: r3; model: lm; delegate: nest }
 Repeater { id: r4; model: [{k: 1}, {k: "1"}, {k: true}, {k: "2"}, {k: 2.0}, {z: 1}, {k: "true"}]; delegate: num }
 Repeater { id: r5; model: ["x", "y"]; delegate: md }
 Repeater { id: r6; model: 3; delegate: md }
 Repeater { id: r7; model: ["a", "y"]; delegate: ch0 }
 Repeater { id: r8; model: [o1, o2]; delegate: ch }
 QtObject { id: o1; property string kind: "a" } QtObject { id: o2; property string kind: "q" }
 ListView { id: lv; width: 200; height: 100; model: lm; delegate: ch }
 GridView { id: gv; width: 200; height: 100; model: lm; delegate: ch }
 Instantiator { id: ins; model: lm; delegate: ch; onObjectAdded: (i, o) => t.log.push(i + o.tag) }
 DelegateModel { id: dm; model: lm; delegate: ch }
 Repeater { id: r9; model: dm }
 // literal choosers, the other module, choices written as a list
 Repeater { id: s1; model: lm; delegate: DelegateChooser { role: "n"
   DelegateChoice { roleValue: 1; delegate: T { tag: "n1" + model.kind } }
   DelegateChoice { roleValue: "3"; delegate: Component { T { tag: "n3" + kind } } } } }
 Repeater { id: s2; model: lm; L.DelegateChooser { role: "kind"; choices: [L.DelegateChoice { roleValue: "b"; T { tag: "lb" } }, L.DelegateChoice { T { tag: "ld" } }] } }
 ListView { id: slv; width: 200; height: 100; model: lm; delegate: DelegateChooser { DelegateChoice { index: 1; T { tag: "l1" } } DelegateChoice { T { tag: "l*"; height: 20 } } } }
 GridView { id: sgv; width: 200; height: 300; model: lm; delegate: DelegateChooser { DelegateChoice { index: 1; T { tag: "g1" } } DelegateChoice { T { tag: "g*" } } } }
 PathView { id: spv; width: 200; height: 100; model: 3; delegate: DelegateChooser { DelegateChoice { index: 1; T { tag: "p1" } } DelegateChoice { T { tag: "p*" } } } path: Path { startX: 0; startY: 0; PathLine { x: 100; y: 0 } } }
 Instantiator { id: sin; model: [o2, o1]; delegate: DelegateChooser { role: "kind"; DelegateChoice { roleValue: "a"; QtObject { property string tag: "ia" } } DelegateChoice { QtObject { property string tag: "i*" + modelData.kind } } } }
 DelegateModel { id: sdm; model: ["x", "y"]; DelegateChooser { role: "modelData"; DelegateChoice { roleValue: "x"; T { tag: "dx" } } DelegateChoice { T { tag: "d*" + modelData } } } }
 Repeater { id: s3; model: sdm }
 ObjectModel { id: om; T { tag: "o1" } T { tag: "o2" } }
 Repeater { id: s4; model: om; delegate: ch }
 DelegateChooser { id: conv; role: "k"
   DelegateChoice { roleValue: false; T { tag: "false" } }
   DelegateChoice { roleValue: "word"; T { tag: "word" } }
   DelegateChoice { roleValue: 1.5; T { tag: "1.5" } }
   DelegateChoice { roleValue: "7 "; T { tag: "7sp" } }
   DelegateChoice { roleValue: null; T { tag: "nul" } }
   DelegateChoice { roleValue: ""; T { tag: "empty" } }
   DelegateChoice { roleValue: "x"; index: 9; T { tag: "x9" } }
 }
 Repeater { id: s5; model: [{k: true}, {k: "false"}, {k: 0}, {k: "1.5"}, {k: 7}, {k: null}, {k: ""}, {k: "0"}, {k: "x"}, {k: "x"}, {k: "WORD"}]; delegate: conv }
 Component.onCompleted: { let a = []
  out("r1", r1); out("r2", r2); out("r3", r3); out("r4", r4); out("r5", r5); out("r6", r6); out("r7", r7); out("r8", r8); out("r9", r9)
  results.push("ins " + log.join())
  lv.forceLayout(); gv.forceLayout()
  for (let v of [lv, gv]) { let a = []; for (let i = 0; i < 4; i++) { let o = v.itemAtIndex(i); a.push(o ? o.tag + "@" + o.x + "," + o.y : "null") } results.push(v.count + " " + a.join(" ") + " h" + v.contentHeight) }
  
  out("s1", s1); out("s2", s2); out("s3", s3); out("s4", s4); out("s5", s5)
  slv.forceLayout(); sgv.forceLayout()
  for (let v of [slv, sgv]) { let a = []; for (let i = 0; i < 4; i++) { let o = v.itemAtIndex(i); a.push(o ? o.tag + "@" + o.x + "," + o.y : "null") } results.push(v.count + " " + a.join(" ")) }
  a = []; for (let i = 0; i < spv.children.length; i++) if (spv.children[i].tag) a.push(spv.children[i].tag); results.push("spv " + spv.count + " " + a.sort().join())
  results.push("sin " + sin.objectAt(0).tag + sin.objectAt(1).tag)
  lm.setProperty(0, "kind", "b"); out("live", r1)
  lm.insert(0, {kind: "a", n: 9}); out("ins", r1)
  lm.remove(0); out("rem", r1)
  ch.role = "n"; out("role", r1)
  results.push("def " + ch0.choices[4].row + ch0.choices[4].index + ch0.choices[4].column + ch0.choices[4].roleValue + ch0.role + "|" + ch0.choices.length)
  results.push(String(ch instanceof Component))
  results.push(typeof ch.createObject)
 }
}
