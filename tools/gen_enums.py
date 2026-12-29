#!/usr/bin/env python3
"""gen_enums.py: asks the installed Qt for the enum values that tools/parity/missing.md lists as missing and writes src/enums_extra.h."""
import re, subprocess, os, tempfile
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
mod = typ = None
want = {}
for l in open(os.path.join(root, "tools/parity/missing.md")):
    if m := re.match(r"### (\S+)", l): mod = m[1]
    elif m := re.match(r"- \*\*(\w+)( \(attached\))?\*\*", l): typ = m[1]
    elif (m := re.match(r"  - enum values: (.*)", l)) and mod.startswith(("QtQuick", "QtQml")) and typ not in ("Qt", "Gradient"):
        for part in m[1].split("; "):
            want.setdefault(typ, set()).update(re.findall(r"[A-Z]\w*", part.split(":", 1)[-1]))
out = {}
for t, names in sorted(want.items()):
    qml = "import QtQuick\nimport QtQuick.Controls.Fusion\nItem { property var results: [%s].map((v, i) => i + ' ' + v) }\n" % ", ".join(f"{t}.{n}" for n in sorted(names))
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "Enums.qml")
        open(p, "w").write(qml)
        r = subprocess.run(["bash", os.path.join(root, "tests/qt-oracle.sh"), p], capture_output=True, text=True).stdout
    vals = {}
    for l in r.splitlines():
        if m := re.fullmatch(r"(\d+) (-?\d+)", l): vals[sorted(names)[int(m[1])]] = int(m[2])
    print(t, len(names), len(vals))
    if vals: out[t] = vals
with open(os.path.join(root, "src/enums_extra.h"), "w") as f:
    f.write("// enums_extra: rarely used enum values of Qt types, one text so that they cost no relocations. Written by tools/gen_enums.py.\n#pragma once\nstatic const char enums_extra[] =\n")
    for t, v in out.items():
        line = f"    \"\\n#{t}\\n"
        for n, x in sorted(v.items()):
            item = f"{n} {x}\\n"
            if len(line) + len(item) > 210:
                f.write(line + "\"\n")
                line = "    \""
            line += item
        f.write(line + "\"\n")
    f.write("    \"\\n#\";\n")
