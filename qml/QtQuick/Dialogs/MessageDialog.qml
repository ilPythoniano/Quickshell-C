import QtQuick
import QtQuick.Controls
import QtQuick.NativeDialogs

NativeDialog {
	id: control
	enum StandardButton { NoButton = 0, Ok = 0x400, Save = 0x800, SaveAll = 0x1000, Open = 0x2000, Yes = 0x4000, YesToAll = 0x8000, No = 0x10000, NoToAll = 0x20000, Abort = 0x40000, Retry = 0x80000, Ignore = 0x100000, Close = 0x200000, Cancel = 0x400000, Discard = 0x800000, Help = 0x1000000, Apply = 0x2000000, Reset = 0x4000000, RestoreDefaults = 0x8000000 }
	enum ButtonRole { InvalidRole = -1, AcceptRole, RejectRole, DestructiveRole, ActionRole, HelpRole, YesRole, NoRole, ResetRole, ApplyRole }
	property string text
	property string informativeText
	property string detailedText
	property int buttons: MessageDialog.Ok
	property bool __details: false
	signal buttonClicked(int button, int role)
	__byRole: true
	onWanted: on => {
		if (!on) { box.close(); return }
		__details = false
		box.parent = __host()
		if (box.parent) box.open()
		else { console.warn("MessageDialog: no item to show it in"); Qt.callLater(close) }
	}
	function __hit(b) {
		for (let row of bar.__table) {
			if (bar.standardButton(row[0]) !== b) continue
			buttonClicked(row[0], row[2])
			__pressed(row[0], row[2])
			return
		}
	}
	property Dialog __box: Dialog {
		id: box
		parent: null
		title: control.title
		modal: control.modality !== Qt.NonModal
		anchors.centerIn: parent
		closePolicy: Popup.CloseOnEscape
		padding: 12
		width: Math.min(parent ? parent.width : 480, Math.max(320, Math.min(480, implicitWidth)))
		onRejected: control.close() // Escape; after a button there is nothing left to close
		contentItem: Column {
			spacing: 12
			Label { width: parent.width; text: control.text; visible: text !== ""; wrapMode: Text.Wrap }
			Label { width: parent.width; text: control.informativeText; visible: text !== ""; wrapMode: Text.Wrap }
			Button { text: control.__details ? "Hide Details..." : "Show Details..."; visible: control.detailedText !== ""; onClicked: control.__details = !control.__details }
			Label { width: parent.width; text: control.detailedText; visible: control.__details && text !== ""; wrapMode: Text.Wrap }
		}
		footer: DialogButtonBox {
			id: bar
			standardButtons: control.buttons
			onClicked: b => control.__hit(b)
		}
	}
}
