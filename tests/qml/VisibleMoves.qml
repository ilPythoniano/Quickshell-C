// A child leaves its parent while the parent is being hidden; the next child must hear of it all the same (Qt skips it).
import QtQuick
Item { id: root; width: 400; height: 400; property var results: []; function log(s) { results.push(String(s)) }
Item { id: o2 }
Item { id: p; Item { id: a; onVisibleChanged: a.parent = o2 } Item { id: b } }
Component.onCompleted: { p.visible = false; log("p " + p.visible + " b " + b.visible) }
}
