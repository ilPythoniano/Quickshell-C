// More changes and reads of one value in a single handler than any loop limit: not a binding loop.
import QtQuick
Item { id: root; width: 400; height: 400; property var results: []; function log(s) { results.push(String(s)) }
property int src: 0
property int a: 0
property int dbl: a * 2
property int trig: src
onTrigChanged: { let bad = 0; for (let i = 1; i <= 400; i++) { a = i; if (dbl != i * 2) bad++ } log("stale reads " + bad) }
Component.onCompleted: { src = 1; log("dbl " + dbl + " a " + a) }
}
