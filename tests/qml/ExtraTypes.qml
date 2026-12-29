// run: 400
import QtQuick
Item { id: root; width: 400; height: 300
 property var results: []
 property var sides: []
 function s(n, f) { try { results.push(n + " = " + String(f())) } catch (e) { results.push(n + " ! " + e) } }
 Item { id: it; Accessible.role: Accessible.Slider; Accessible.name: "vol"; Accessible.description: "d"; Accessible.onIncreaseAction: root.sides.push("inc")
  LayoutMirroring.enabled: true; LayoutMirroring.childrenInherit: true; EnterKey.type: Math.abs(-5) }
 Item { id: plain }
 Component { id: comp; Item {} }
 Flipable { id: f; width: 40; height: 30; property real a: 0; onSideChanged: root.sides.push(side)
  front: Rectangle { id: fr; anchors.fill: parent } back: Rectangle { id: bk; anchors.fill: parent }
  transform: Rotation { origin.x: 20; axis { x: 0; y: 1; z: 0 } angle: f.a } }
 FontInfo { id: fi } FontInfo { id: fi2; font.pixelSize: 23; font.bold: true }
 PinchArea { id: pa; width: 10; height: 10; pinch.target: it; pinch.maximumScale: 4; pinch.dragAxis: Pinch.XAndYAxis; onPinchStarted: (e) => {} }
 MultiPointTouchArea { id: mp; width: 10; height: 10; maximumTouchPoints: 3; onPressed: (p) => {}
  touchPoints: [TouchPoint { id: tp }] }
 PinchHandler { id: ph; target: null; xAxis.enabled: false; scaleAxis.maximum: 3; onScaleChanged: {} }
 Row { id: row; spacing: 2
  Repeater { id: rep; model: 4; Rectangle { required property int index; width: index == 1 ? 0 : 10; height: 10; visible: index != 2 || root.all
   property string pos: Positioner.index + "," + Positioner.isFirstItem + "," + Positioner.isLastItem } } }
 property bool all: false
 function rowPos() { var r = []; for (var i = 0; i < 4; i++) r.push(rep.itemAt(i).pos); return r.join(" ") }
 Timer { interval: 40; running: true; onTriggered: {
  var e = {Front: Flipable.Front, Back: Flipable.Back, Software: GraphicsInfo.Software, OpenGL: GraphicsInfo.OpenGL, Vulkan: GraphicsInfo.Vulkan, Null: GraphicsInfo.Null, D12: GraphicsInfo.Direct3D12, VR: GraphicsInfo.VulkanRhi, GLSL: GraphicsInfo.GLSL, Rhi: GraphicsInfo.RhiShader, OC: GraphicsInfo.OfflineCompilation, SB: GraphicsInfo.ShaderByteCode, XP: GraphicsInfo.OpenGLCompatibilityProfile, SE: GraphicsInfo.SurfaceFormatOpenGLES, PX: Pinch.XAxis, PXY: Pinch.XAndYAxis, Btn: Accessible.Button, PB: Accessible.PushButton, CC: Accessible.ColorChooser, BQ: Accessible.BlockQuote, UR: Accessible.UserRole, Pol: Accessible.Polite, Ass: Accessible.Assertive}
  for (var k in e) root.results.push(k + " = " + e[k])
  var acc = ["role","name","description","id","ignored","labelledBy","labelFor","checkable","checked","editable","expandable","expanded","focusable","focused","multiLine","readOnly","selected","selectable","pressed","checkStateMixed","defaultButton","passwordEdit","selectableText","searchEdit"]
  s("Acc set", () => acc.map((p) => it.Accessible[p]))
  s("Acc def", () => acc.map((p) => plain.Accessible[p]))
  s("Acc roles", () => { var r = []; for (var i = 0; i < 0x88; i++) { var o = comp.createObject(root), m = o.Accessible; m.role = i; var t = acc.filter((p) => m[p] === true); if (t.length) r.push(i + ":" + t.join("+")) } return r.join(" ") })
  s("Acc explicit", () => { var m = comp.createObject(root).Accessible; m.focusable = false; m.role = Accessible.CheckBox; return [m.focusable, m.checkable] })
  it.Accessible.increaseAction(); s("Acc ann", () => it.Accessible.announce("x", Accessible.Polite))
  s("Acc html", () => it.Accessible.stripHtml("a <b>c</b> d"))
  s("LM", () => [it.LayoutMirroring.enabled, it.LayoutMirroring.childrenInherit, plain.LayoutMirroring.enabled])
  s("EK", () => [it.EnterKey.type, plain.EnterKey.type])
  s("Pos none", () => [plain.Positioner.index, plain.Positioner.isFirstItem, plain.Positioner.isLastItem])
  s("Row", () => rowPos())
  s("App", () => [typeof Application.name, typeof Application.version, typeof Application.font.pixelSize, Application.layoutDirection, Application.supportsMultipleWindows, Application.arguments.length >= 0, Application.styleHints === Qt.styleHints])
  s("App set", () => { Application.displayName = "dn"; Application.version = "1.2"; return [Application.displayName, Application.version, Qt.application.version] })
  s("flip", () => [f.side, fr.opacity, fr.enabled, bk.opacity, bk.enabled, bk.width, fr.parent === f, bk.parent === f])
  for (let a of [89, 91, 180, 269, 271, -100, 0]) { f.a = a; s("side@" + a, () => [f.side, fr.opacity, fr.enabled, fr.visible, bk.opacity, bk.enabled, bk.visible]) }
  f.a = 180; s("side again", () => f.side); s("back point", () => { var p = bk.mapToItem(f, 5, 5); return [Math.round(p.x), Math.round(p.y)] })
  s("sides", () => sides)
  for (let o of [fi, fi2]) s("fi", () => [o.pixelSize, o.pointSize, o.italic, o.weight, o.bold, o.fixedPitch, o.style, o.styleName, o.family.length > 0, o.variableAxes.length])
  s("pinch", () => ["minimumScale","maximumScale","minimumRotation","maximumRotation","dragAxis","minimumX","maximumX","minimumY","maximumY","active"].map((p) => pa.pinch[p]))
  s("pinch target", () => [pa.pinch.target === it, pa.enabled])
  s("mp", () => [mp.minimumTouchPoints, mp.maximumTouchPoints, mp.mouseEnabled, mp.touchPoints.length, tp.pressed, tp.x, tp.y])
  s("ph", () => ["minimumScale","maximumScale","activeScale","persistentScale","minimumRotation","maximumRotation","rotation","activeRotation","persistentRotation","minimumPointCount","maximumPointCount","active","enabled","target"].map((p) => ph[p]))
  ph.minimumRotation = -9; ph.maximumRotation = 8; ph.minimumScale = 0.5; s("ph alias", () => [ph.rotationAxis.minimum, ph.rotationAxis.maximum, ph.scaleAxis.minimum]); ph.rotationAxis.minimum = -7; s("ph alias back", () => ph.minimumRotation)
  s("ph.tr", () => [ph.translation.x, ph.activeTranslation.y, ph.persistentTranslation.x])
  for (let a of ["xAxis","yAxis","scaleAxis","rotationAxis"]) s("ph." + a, () => [ph[a].enabled, ph[a].minimum, ph[a].maximum, ph[a].activeValue])
  root.all = true; late.start() } }
 Timer { id: late; interval: 40; onTriggered: s("Row all", () => rowPos()) }
}
