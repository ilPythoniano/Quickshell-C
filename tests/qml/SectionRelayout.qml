// A delegate's section handler lays the list out again while the sections are being renewed.
import QtQuick
Item { id: root; width: 400; height: 400; property var results: []; function log(s) { results.push(String(s)) }
ListModel { id: m; Component.onCompleted: for (let i = 0; i < 300; i++) append({s: "x"}) }
property bool armed: false
ListView { id: l; width: 100; height: 40; cacheBuffer: 0; model: m; section.property: "s"; section.delegate: Item { height: 5; width: 5 }
 delegate: Item { height: 10; width: 10; ListView.onSectionChanged: if (root.armed) { root.armed = false; l.height = 2500; l.forceLayout() } } }
Timer { interval: 100; running: true; onTriggered: { root.armed = true; m.setProperty(0, "s", "y"); log("armed " + root.armed + " height " + l.height + " y " + l.itemAtIndex(0).y + " " + l.itemAtIndex(1).y + " " + l.itemAtIndex(2).y) } }
}
