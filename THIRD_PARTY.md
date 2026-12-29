# Third-party work

This project as a whole is distributed under the GNU LGPL, version 3 only (`LICENSE`, which builds on the GPL in `LICENSE-GPL`).
It contains, or is based on, the following.

| What | Where | Copyright and licence |
|---|---|---|
| [Quickshell](https://quickshell.outfoxxed.me) 0.3.2 ([source](https://git.outfoxxed.me/quickshell/quickshell)): types, behaviour and command line reimplemented in C; the QML widgets adapted | everywhere; `qml/Quickshell/` | the Quickshell authors, LGPL-3.0-only |
| [Qt Quick Controls](https://www.qt.io): the Fusion style and several templates, adapted; enum values and property names | `qml/QtQuick/`, `src/qt_enums.h`, `src/enums_extra.h` | The Qt Company Ltd. and others, used under LGPL-3.0-only |
| Locale data, read from Qt, which takes it from Unicode CLDR | `src/locale_data.h` | Unicode, Inc., [Unicode License v3](https://www.unicode.org/license.txt) |
| [QuickJS-ng](https://github.com/quickjs-ng/quickjs) 0.18.0, with changes marked "local change" | `third_party/quickjs/` | MIT, see `third_party/quickjs/LICENSE` |
| Vulkan headers | `third_party/vulkan/` | The Khronos Group Inc., Apache-2.0 or MIT, see `third_party/vulkan/LICENSE.md` |
| Wayland protocol descriptions | `protocols/` | see the `<copyright>` element of each file |

All adapted files were modified in December 2026. The system libraries the program links to or loads at run time are not part of this
repository and keep their own licences.
