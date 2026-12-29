// TextEdit driven through its properties and methods.
import QtQuick
Item {
	id: root
	width: 400; height: 300
	property var results: []
	property var log: []
	function r(n, v) { results.push(n + ": " + (typeof v == "object" ? JSON.stringify(v) : v)) }
	function rc(q) { return [q.x, q.y, q.width, q.height].map(x => Math.round(x * 100) / 100).join(",") }
	function st(n, e) { r(n, JSON.stringify(e.text) + " c=" + e.cursorPosition + " s=" + e.selectionStart + "," + e.selectionEnd + " '" + e.selectedText + "' len=" + e.length + " u=" + e.canUndo + " r=" + e.canRedo) }
	function rc1(q) { return [q.x, q.y, q.width, q.height].map(x => Math.round(x * 10) / 10).join(",") }
	TextEdit { id: te; text: "one\ntwo words\nthree" }
	TextEdit { id: tr; textFormat: TextEdit.RichText; text: "<b>bold</b> and <a href='x'>link</a>" }
	TextEdit { id: empe }
	TextEdit { id: ri; textFormat: TextEdit.RichText; text: "<b>bold</b> and <a href='x'>link</a>" }
	TextEdit { id: au; textFormat: TextEdit.AutoText; text: "a <b>b</b>" }
	TextEdit { id: ap; textFormat: TextEdit.AutoText; text: "a < b" }
	TextEdit { id: md; textFormat: TextEdit.MarkdownText; text: "# T\n\nhello **b** [l](http://q)" }
	TextEdit { id: tb; text: "a\tb\n\tc" }
	TextEdit { id: w; width: 80; wrapMode: TextEdit.Wrap; text: "hello wide world and more\nshort\nlast one"; padding: 2 }
	TextEdit { id: tm; text: "abc"; textMargin: 5 }
	TextEdit { id: fx; width: 100; height: 80; text: "a\nb"; verticalAlignment: TextEdit.AlignVCenter; horizontalAlignment: TextEdit.AlignHCenter; onLinkActivated: l => root.log.push(l); onEditingFinished: root.log.push("fin"); onTextChanged: root.log.push("tc"); onContentSizeChanged: root.log.push("cs"); onLineCountChanged: root.log.push("lc") }
	TextEdit { id: hh; width: 60; height: 20; text: "a\nb\nc\nd"; verticalAlignment: TextEdit.AlignBottom }
	TextEdit { id: r2; textFormat: TextEdit.RichText; text: "<p>one</p><p align='center'>two<br/>tre <i>it</i> <u>u</u></p><ul><li>a</li><li>b</li></ul>" }
	TextEdit { id: ro; readOnly: true; text: "hello wide" }
	Component.onCompleted: {
		st("te0", te); r("te", [te.implicitWidth, te.implicitHeight, te.contentWidth, te.contentHeight, te.lineCount, te.baselineOffset]); te.cursorPosition = 6; r("te.c", rc(te.cursorRectangle)); r("te.at", [te.positionAt(0, 20), te.positionAt(500, 20), te.positionAt(0, 500)])
		te.append("four"); st("te.app", te); te.insert(0, "zero\n"); st("te.ins", te); r("te.lc", te.lineCount); te.undo(); st("te.undo", te); te.undo(); st("te.undo2", te); te.redo(); st("te.redo", te)
		te.select(1, 6); st("te.sel", te); te.cursorPosition = 6; te.selectWord(); st("te.word", te); te.moveCursorSelection(0); st("te.mcs", te); te.remove(2, 5); st("te.rem", te); te.text = "new"; st("te.set", te); r("te.gt", te.getText(0, 2)); te.selectAll(); te.insert(1, "Q"); st("te.insel", te); te.clear(); st("te.clr", te)
		te.wrapMode = TextEdit.Wrap; te.width = 60; te.text = "hello wide world"; r("te.w", [te.implicitWidth, te.implicitHeight, te.contentWidth, te.contentHeight, te.lineCount, te.height]); te.horizontalAlignment = TextEdit.AlignRight; te.cursorPosition = 3; r("te.wc", rc(te.cursorRectangle)); te.textMargin = 4; r("te.tm", [rc(te.cursorRectangle), te.implicitHeight, te.contentHeight])
		r("tr", [tr.length, tr.implicitWidth, tr.lineCount, tr.contentHeight]); r("tr.get", tr.getText(0, 8)); r("tr.link", tr.linkAt(tr.width - 3, 5)); tr.cursorPosition = 6; tr.selectWord(); r("tr.sel", tr.selectedText); r("tr.html", tr.text.length > 100)
		r("ri.text", JSON.stringify(ri.text)); r("ri.fmt", JSON.stringify(ri.getFormattedText(0, 7))); r("ri.fmt2", JSON.stringify(ri.getFormattedText(9, 13)))
		r("r2.text", JSON.stringify(r2.text)); r("r2.plain", JSON.stringify(r2.getText(0, r2.length))); r("r2", [r2.length, r2.lineCount, r2.contentWidth, r2.contentHeight]); r2.select(2, 5); r("r2.sel", JSON.stringify(r2.selectedText))
		ri.insert(2, "ZZ"); r("ri.ins", [ri.getText(0, 99), ri.length, ri.cursorPosition]); ri.insert(0, "<i>q</i>"); r("ri.ins2", ri.getText(0, 99)); ri.undo(); ri.undo(); r("ri.un", [ri.getText(0, ri.length), ri.contentWidth, ri.linkAt(ri.contentWidth - 3, 5), JSON.stringify(ri.text)])
		ri.append("<u>x</u>"); r("ri.app", [ri.getText(0, ri.length), ri.lineCount])
		st("ap", ap); r("ap.fmt", ap.getFormattedText(0, 3)); r("au", [au.text, au.length, au.getText(0, 3), au.getFormattedText(0, 3).length > 50]); au.insert(0, "<i>i</i>"); r("au.ins", [au.getText(0, 9), au.length])
		r("md", [md.text, md.length, md.getText(0, md.length), md.lineCount, md.contentHeight, md.contentWidth]); r("md.fmt", JSON.stringify(md.getFormattedText(0, md.length)))
		md.textFormat = TextEdit.PlainText; r("md.pl", md.text)
		r("tb", [0, 1, 2, 3, 4, 5, 6].map(i => rc(tb.positionToRectangle(i)))); r("tb.w", [tb.contentWidth, tb.tabStopDistance]); tb.tabStopDistance = 30; r("tb30", [0, 1, 2, 3, 4, 5, 6].map(i => rc(tb.positionToRectangle(i)))); tb.tabStopDistance = -3; r("tb-3", tb.tabStopDistance)
		r("w", [w.lineCount, w.contentWidth, w.paintedWidth, w.paintedHeight, w.implicitWidth, w.implicitHeight]); r("w.p", [0, 5, 6, 10, 11, 16, 17, 25, 26, 31, 32, 40].map(i => rc(w.positionToRectangle(i)))); r("w.at", [w.positionAt(78, 5), w.positionAt(0, 20), w.positionAt(30, 35), w.positionAt(30, 200)])
		r("tm", [tm.contentWidth, tm.contentHeight, tm.implicitWidth, tm.implicitHeight, tm.baselineOffset, rc(tm.cursorRectangle)]); tm.text = ""; r("tm0", [tm.contentWidth, tm.contentHeight, tm.implicitWidth, tm.implicitHeight])
		r("fx", [fx.contentWidth, fx.contentHeight, fx.implicitWidth, fx.implicitHeight, rc1(fx.cursorRectangle), rc1(fx.positionToRectangle(3)), fx.baselineOffset, fx.positionAt(50, 60), fx.positionAt(60, 3), fx.positionAt(-9, 30), fx.effectiveHorizontalAlignment]); r("hh", [rc(hh.cursorRectangle), hh.baselineOffset, hh.positionAt(0, 10)])
		log = []; fx.append("c"); fx.text = "z"; fx.insert(1, "\n"); fx.undo(); r("log", log); r("fx.enum", [TextEdit.PlainText, TextEdit.RichText, TextEdit.AutoText, TextEdit.MarkdownText]);
		fx.text = "a\r\nb\u2028c\u2029d\u00a0e"; st("nl", fx); fx.text = "x"; fx.append(""); st("app0", fx); fx.text = ""; fx.append("k"); st("appk", fx); fx.readOnly = true; fx.append("r"); fx.insert(0, "s"); fx.remove(0, 1); st("ro", fx); fx.clear(); st("roc", fx)
		r("ro", [ro.cursorVisible, ro.selectByKeyboard, ro.canPaste]); ro.cursorPosition = 7; ro.selectWord(); st("ro.w", ro); ro.readOnly = false; st("ro.off", ro); r("ro.kb", ro.selectByKeyboard); ro.selectByKeyboard = false; r("ro.kb2", ro.selectByKeyboard);
		te.text = "ab"; te.insert(1, "x"); te.insert(2, "y"); te.undo(); st("merge", te); te.text = "abcd"; te.remove(1, 2); te.remove(1, 2); te.undo(); st("merge rm", te)
	}
}
