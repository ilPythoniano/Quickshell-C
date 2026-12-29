import QtQuick
import QtQuick.Controls

Menu {
	id: menu
	property Item editor
	readonly property bool __chosen: !!editor && editor.selectedText.length > 0
	readonly property bool __writes: !!editor && !editor.readOnly
	Action { text: "Undo"; enabled: !!menu.editor && menu.editor.canUndo; onTriggered: menu.editor.undo() }
	Action { text: "Redo"; enabled: !!menu.editor && menu.editor.canRedo; onTriggered: menu.editor.redo() }
	MenuSeparator { }
	Action { text: "Cut"; enabled: menu.__writes && menu.__chosen; onTriggered: menu.editor.cut() }
	Action { text: "Copy"; enabled: menu.__chosen; onTriggered: menu.editor.copy() }
	Action { text: "Paste"; enabled: !!menu.editor && menu.editor.canPaste; onTriggered: menu.editor.paste() }
	Action { text: "Delete"; enabled: menu.__writes && menu.__chosen; onTriggered: menu.editor.remove(menu.editor.selectionStart, menu.editor.selectionEnd) }
	MenuSeparator { }
	Action { text: "Select All"; enabled: !!menu.editor && menu.editor.length > 0; onTriggered: menu.editor.selectAll() }
}
