import QtQuick
import QtQuick.Layouts
Item { id: root
 property var results: []; property int checks: 0
 component I: Item { implicitWidth: 40; implicitHeight: 24; Layout.fillWidth: true }
 RowLayout { id: a; spacing: 0; I { id: a1; Layout.horizontalStretchFactor: 1 } I { id: a2; Layout.horizontalStretchFactor: 3 } }
 RowLayout { id: b; spacing: 0; I { Layout.horizontalStretchFactor: 1; implicitWidth: 100 } I { Layout.horizontalStretchFactor: 1 } }
 RowLayout { id: c; spacing: 0; I { Layout.horizontalStretchFactor: 2 } I { } }
 RowLayout { id: d; spacing: 0; I { } Item { Layout.fillWidth: true } }
 RowLayout { id: e; spacing: 0; I { Layout.fillWidth: false } I { Layout.fillWidth: false; implicitWidth: 100 } }
 RowLayout { id: f; spacing: 0; Item { Layout.fillWidth: true } Item { Layout.fillWidth: true } I { Layout.fillWidth: false } }
 RowLayout { id: g; spacing: 0; I { Layout.maximumWidth: 60 } I { Layout.maximumWidth: 80 } }
 Timer { interval: 20; running: true; onTriggered: {
  for (const w of [60, 100, 120, 160, 200, 300, 400, 1000]) { let s = w + ":"; for (const r of [a,b,c,d,e,f,g]) { r.width = w; r.ensurePolished(); s += "  " + r.children.map(x => x.x + "+" + x.width).join(" ") } results.push(s); checks++ } } }
}
