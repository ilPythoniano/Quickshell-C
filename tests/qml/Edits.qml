// TextInput driven through its properties and methods.
import QtQuick
Item {
	id: root
	width: 400; height: 300
	property var results: []
	property var log: []
	function r(n, v) { results.push(n + ": " + (typeof v == "object" ? JSON.stringify(v) : v)) }
	function rc(q) { return [q.x, q.y, q.width, q.height].map(x => Math.round(x * 10) / 10).join(",") }
	function st(n, e) { r(n, JSON.stringify(e.text) + " c=" + e.cursorPosition + " s=" + e.selectionStart + "," + e.selectionEnd + " '" + e.selectedText + "' len=" + e.length + " u=" + e.canUndo + " r=" + e.canRedo) }
	TextInput { id: a; text: "hello wide world" }
	TextInput { id: b; y: 30; width: 60; text: "hello wide world"; padding: 3; cursorPosition: 5 }
	TextInput { id: c; text: "secret"; echoMode: TextInput.Password; onTextEdited: root.log.push("edited"); onTextChanged: root.log.push("changed") }
	TextInput { id: d; text: "150"; validator: IntValidator { bottom: 1; top: 99 } }
	TextInput { id: e; text: "1.5"; validator: DoubleValidator { bottom: 0; top: 10; decimals: 1 } }
	TextInput { id: f; validator: RegularExpressionValidator { regularExpression: /[a-c]+x/ } }
	TextInput { id: m; inputMask: "99-99;_" }
	TextInput { id: m2; inputMask: ">AAA-HH"; text: "abcff" }
	TextInput { id: em; maximumLength: 4; text: "abcdefg" }
	TextInput { id: w; width: 80; wrapMode: TextInput.Wrap; text: "hello wide world and more" }
	TextInput { id: ne; text: "x"; echoMode: TextInput.NoEcho }
	TextInput { id: emp }
	Component.onCompleted: {
		st("a0", a); r("a.iw", a.implicitWidth); r("a.ih", a.implicitHeight); r("a.cw", a.contentWidth); r("a.ch", a.contentHeight)
		r("a.crect", rc(a.cursorRectangle)); r("a.base", a.baselineOffset)
		r("a.p2r0", rc(a.positionToRectangle(0))); r("a.p2r3", rc(a.positionToRectangle(3))); r("a.pAt", [a.positionAt(0), a.positionAt(20), a.positionAt(20, 0, TextInput.CursorOnCharacter), a.positionAt(999)])
		a.select(2, 7); st("a.sel", a); a.select(7, 2); st("a.sel rev", a)
		a.insert(3, "XX"); st("a.ins", a); a.undo(); st("a.undo", a); a.undo(); st("a.undo2", a); a.redo(); st("a.redo", a)
		a.remove(0, 3); st("a.rem", a); a.undo(); st("a.undo3", a)
		a.cursorPosition = 7; a.selectWord(); st("a.word", a); a.deselect(); st("a.desel", a)
		a.selectAll(); st("a.all", a); a.cursorPosition = 3; st("a.cp", a)
		a.moveCursorSelection(9); st("a.mcs", a); a.moveCursorSelection(8, TextInput.SelectWords); st("a.mcsw", a)
		a.moveCursorSelection(1, TextInput.SelectWords); st("a.mcsw2", a)
		a.text = "short"; st("a.set", a); a.clear(); st("a.clear", a); a.undo(); st("a.undo4", a)
		a.ensureVisible(2); r("a.getText", a.getText(1, 3)); r("a.getText rev", a.getText(3, 1)); r("a.rtl", a.isRightToLeft(0, 2))
		a.text = "a😀b"; st("a.emoji", a); a.cursorPosition = 2; r("a.mid", a.cursorPosition); r("a.em rect", rc(a.positionToRectangle(3)))
		a.cursorPosition = -4; st("a.neg", a); a.cursorPosition = 99; st("a.big", a)
		a.text = "l1\nl2"; st("a.nl", a); r("a.nl disp", a.displayText)
		st("b0", b); r("b", [b.implicitWidth, b.implicitHeight, b.contentWidth, b.width, b.leftPadding]); r("b.crect", rc(b.cursorRectangle)); b.cursorPosition = 16; r("b.crect end", rc(b.cursorRectangle)); b.cursorPosition = 0; r("b.crect 0", rc(b.cursorRectangle))
		b.text = "hi"; b.horizontalAlignment = TextInput.AlignRight; r("b.right hi", rc(b.cursorRectangle)); b.horizontalAlignment = TextInput.AlignHCenter; r("b.center hi", rc(b.cursorRectangle))
		b.height = 60; b.verticalAlignment = TextInput.AlignVCenter; r("b.vc", rc(b.cursorRectangle)); b.verticalAlignment = TextInput.AlignBottom; r("b.vb", rc(b.cursorRectangle)); r("b.base", b.baselineOffset)
		r("c.disp", c.displayText); r("c.char", c.passwordCharacter); r("c.delay", c.passwordMaskDelay); c.insert(6, "z"); r("c.disp2", c.displayText); st("c", c); c.select(0, 3); st("c.sel", c); r("log", log)
		r("c.cw", c.contentWidth); c.passwordCharacter = "*"; r("c.disp3", c.displayText); r("c.cw2", c.contentWidth)
		r("d", [d.acceptableInput, d.text]); d.text = "50"; r("d2", d.acceptableInput); d.insert(0, "x"); r("d.ins", [d.text, d.canUndo]); d.insert(0, "1"); r("d.ins1", [d.text, d.canUndo]); d.text = "abc"; r("d3", [d.text, d.acceptableInput]); d.text = ""; r("d4", d.acceptableInput)
		r("e", e.acceptableInput); e.text = "1.55"; r("e2", e.acceptableInput); e.text = "11"; r("e3", e.acceptableInput); e.text = "1e1"; r("e4", e.acceptableInput); e.text = "-1"; r("e5", e.acceptableInput)
		r("f", f.acceptableInput); f.insert(0, "ab"); st("f.ins", f); r("f1", f.acceptableInput); f.insert(2, "q"); st("f.insq", f); f.insert(2, "x"); st("f.insx", f); r("f2", f.acceptableInput)
		st("m", m); r("m.disp", [m.displayText, m.acceptableInput, m.inputMask, m.maximumLength]); m.text = "12"; st("m12", m); r("m.disp12", [m.displayText, m.acceptableInput]); m.insert(3, "3a4"); st("m34", m); r("m.disp34", [m.displayText, m.acceptableInput]); m.text = "1234"; st("m1234", m); r("m.acc", m.acceptableInput); m.remove(0, 1); st("m.rem", m); r("m.disp rem", m.displayText)
		st("m2", m2); r("m2.disp", [m2.displayText, m2.acceptableInput])
		st("em", em); em.insert(0, "z"); r("em.ins", em.text); em.maximumLength = 2; st("em2", em); em.maximumLength = 6; em.insert(1, "12345678"); st("em6", em); r("em.def", a.maximumLength)
		r("w", [w.implicitWidth, w.implicitHeight, w.contentWidth, w.contentHeight, w.height]); r("w.c", rc(w.cursorRectangle)); r("w.at", w.positionAt(10, 20)); r("w.p2r", rc(w.positionToRectangle(12)))
		r("ne", [ne.displayText, ne.text, ne.contentWidth]); st("ne", ne)
		r("emp", [emp.implicitWidth, emp.implicitHeight, emp.contentWidth, emp.contentHeight, emp.acceptableInput, emp.selectByMouse, emp.cursorVisible, emp.canPaste, emp.overwriteMode, emp.autoScroll, emp.activeFocusOnPress, emp.persistentSelection, emp.readOnly, String(emp.color), String(emp.selectionColor), String(emp.selectedTextColor), emp.wrapMode, emp.renderType, emp.mouseSelectionMode, emp.horizontalAlignment, emp.verticalAlignment, emp.inputMethodHints, emp.selectionStart, emp.inputMethodComposing]); r("emp.c", rc(emp.cursorRectangle))
	}
}
