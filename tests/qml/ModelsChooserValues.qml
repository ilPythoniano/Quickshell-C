import QtQuick
Item { id: t; property var results: []
 property var vals: [true, false, 0, 1, 2, 1.5, "", "0", "1", "2", " 1 ", "1.5", "1.50", "true", "false", "TRUE", "x", "#ff0000", "red", null, [1], ["x"], new Date(0), Qt.rgba(1,0,0,1), Qt.point(1,2), "1,2", "0x1", "1e0"]
 Repeater { id: r; model: t.vals; delegate: DelegateChooser { DelegateChoice { roleValue: cur.v; Item { } } } }
 QtObject { id: cur; property var v }
 Component.onCompleted: { for (let i = 0; i < vals.length; i++) { cur.v = vals[i]; r.model = 0; r.model = vals; let a = []; for (let k = 0; k < vals.length; k++) if (r.itemAt(k)) a.push(k); results.push(i + ": " + a.join()) } }
}
