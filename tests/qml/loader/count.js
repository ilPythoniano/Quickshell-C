.pragma library
.import "names.js" as Names
let n = 0
function next() { return ++n }
function tagged(s) { return Names.tag(s) }
