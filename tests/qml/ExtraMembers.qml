// run: 100
// Handlers, views and positioners at rest.
import QtQuick
Item { id: root; width: 300; height: 200
 property var results: []
 property var ev: []
 function s(n, f) { try { var v = f(); results.push(n + " = " + (v !== null && typeof v == "object" ? JSON.stringify(v) : String(v))) } catch (e) { results.push(n + " ! " + e) } }
 Item { id: b; Rectangle { x: 5; y: 7; width: 20; height: 30 } }
 Row { id: row; layoutDirection: Qt.RightToLeft; onPositioningComplete: ev.push("rowdone"); Item { width: 5; height: 5 } }
 Column { id: col; onPositioningComplete: ev.push("coldone"); Item { width: 5; height: 5 } } Flow { id: flow } Grid { id: grid }
 DragHandler { id: dh } HoverHandler { id: hh } TapHandler { id: th } PointHandler { id: pt } WheelHandler { id: wh }
 Flickable { id: fl; width: 50; height: 50; contentWidth: 200; contentHeight: 300; }
 ListView { id: lv; width: 50; height: 100; model: 30; cacheBuffer: 0; displayMarginBeginning: 40; displayMarginEnd: 40; delegate: Item { width: 5; height: 20; Component.onCompleted: root.n++ } property int k }
 property int n: 0
 GridView { id: gv }
 AnimatedImage { id: ai }
 Shortcut { id: sc; sequence: "Ctrl+Shift+a" } Shortcut { id: sc2; sequence: StandardKey.Copy } Shortcut { id: sc3; sequences: ["Ctrl+B", "F5"] }
 MouseArea { id: ma; onHoveredChanged: {} }
 Text { id: tx; text: "Hello"; onContentSizeChanged: ev.push("cs") }
 Timer { interval: 40; running: true; onTriggered: {
  for (let o of [["row",row],["flow",flow],["grid",grid],["lv",lv],["gv",gv]]) s(o[0], () => [o[1].layoutDirection, o[1].effectiveLayoutDirection])
  for (let o of [["dh",dh,"centroid"],["hh",hh,"point"],["wh",wh,"point"]]) for (let p of ["id","velocity","scenePressPosition","sceneGrabPosition","modifiers","pressure","rotation","ellipseDiameters","pressedButtons","device","uniqueId"]) s(o[0] + "." + p, () => { var v = o[1][o[2]][p]; return p == "device" || p == "uniqueId" ? typeof v + (v === null) : v })
  s("dh.translation", () => dh.translation); s("dh axes", () => [dh.xAxis.activeValue, dh.yAxis.activeValue, dh.snapMode, dh.minimumPointCount, dh.maximumPointCount]); s("snap", () => [DragHandler.NoSnap, DragHandler.SnapAuto, DragHandler.SnapIfPressedOutsideTarget, DragHandler.SnapAlways])
  s("pt.translation", () => pt.translation); s("wh", () => [wh.blocking, wh.activeTimeout])
  s("lv", () => [lv.displayMarginBeginning, lv.displayMarginEnd, lv.delegateModelAccess, gv.displayMarginEnd, gv.delegateModelAccess]); lv.contentY = 100; lv.forceLayout()
  s("lv2", () => { var r = []; for (var i = 3; i < 12; i++) r.push(+(lv.itemAtIndex(i) !== null)); return r.join("") + (lv.itemAtIndex(15) !== null) })
  s("lvenum", () => [ListView.LeftToRight, ListView.RightToLeft, ListView.VerticalTopToBottom, ListView.VerticalBottomToTop, GridView.LeftToRight, GridView.VerticalBottomToTop])
  s("ai", () => [ai.loops, ai.finishBehavior, AnimatedImage.Infinite, AnimatedImage.FinishAtInitialFrame, AnimatedImage.FinishAtFinalFrame])
  s("sc", () => [sc.portableText, sc.nativeText, sc2.portableText, sc3.portableText])
  s("std", () => { var r = []; for (var k of ["WhatsThis","AddTab","NextChild","FindNext","FindPrevious","Replace","Bold","MoveToNextWord","MoveToEndOfDocument","SelectNextPage","SelectStartOfLine","DeleteEndOfWord","InsertLineSeparator","SaveAs","FullScreen","Deselect","Preferences"]) { sc2.sequence = StandardKey[k]; r.push(StandardKey[k] + ":" + sc2.portableText) } return r.join(" ") })
  s("combo", () => { var r = []; for (var k of ["ctrl+alt+shift+pgup","Meta+Space","shift+Escape","Ctrl+K, Ctrl+c","Alt+F4","Ctrl++","Delete"]) { sc2.sequence = k; r.push(sc2.portableText) } return r.join(" ") })
  row.layoutDirection = Qt.LeftToRight; lv.layoutDirection = Qt.RightToLeft; s("dir", () => [row.effectiveLayoutDirection, lv.effectiveLayoutDirection])
  dh.persistentTranslation = Qt.vector2d(3, 4); s("persist", () => [dh.persistentTranslation.x, dh.persistentTranslation.y])
  s("ev", () => ["cs", "coldone", "rowdone"].map((x) => ev.includes(x))) } }
}
