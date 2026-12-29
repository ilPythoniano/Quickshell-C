import QtQuick
import QtQuick.NativeControls

Popup {
	id: control
	enum DialogCode { Rejected, Accepted }
	enum StandardButton { NoButton = 0, Ok = 0x400, Save = 0x800, SaveAll = 0x1000, Open = 0x2000, Yes = 0x4000, YesToAll = 0x8000, No = 0x10000, NoToAll = 0x20000, Abort = 0x40000, Retry = 0x80000, Ignore = 0x100000, Close = 0x200000, Cancel = 0x400000, Discard = 0x800000, Help = 0x1000000, Apply = 0x2000000, Reset = 0x4000000, RestoreDefaults = 0x8000000 }
	property string title
	property Item header
	property Item footer
	property int standardButtons: 0
	property int result: 0
	readonly property bool __headed: Ctl.part(__inner, "__headPart", header)
	readonly property bool __footed: Ctl.part(__inner, "__footPart", footer)
	readonly property bool __top: !!header && (header === __plain ? title !== "" : header.visible)
	readonly property bool __bottom: !!footer && (footer === __box ? __box.count > 0 : footer.visible)
	readonly property real implicitHeaderWidth: __top ? header.implicitWidth : 0
	readonly property real implicitHeaderHeight: __top ? header.implicitHeight : 0
	readonly property real implicitFooterWidth: __bottom ? footer.implicitWidth : 0
	readonly property real implicitFooterHeight: __bottom ? footer.implicitHeight : 0
	signal accepted()
	signal rejected()
	signal applied()
	signal reset()
	signal discarded()
	signal helpRequested()
	focus: true
	padding: 6
	__above: __top ? implicitHeaderHeight + spacing : 0
	__below: __bottom ? implicitFooterHeight + spacing : 0
	__least: Math.max(implicitHeaderWidth, implicitFooterWidth)
	function accept() { done(1) }
	function reject() { done(0) }
	function done(r) {
		result = r
		if (r === 1) accepted()
		else if (r === 0) rejected()
		close()
	}
	function __dismissed() { reject() }
	function standardButton(which) { return footer && footer.standardButton ? footer.standardButton(which) : header && header.standardButton ? header.standardButton(which) : null }
	onHeaderChanged: __tell()
	onFooterChanged: __tell()
	onStandardButtonsChanged: __tell()
	Component.onCompleted: __tell()
	function __tell() {
		for (let b of [header, footer]) {
			if (!b) continue
			if (b.position !== undefined) Ctl.write(b, "position", b === header ? 0 : 1)
			if (b.__dialog === undefined) continue
			b.__dialog = control
			if (standardButtons || b === __box) Ctl.write(b, "standardButtons", standardButtons)
		}
	}
	property list<QtObject> __stay: [
		Binding { target: control.header; property: "width"; value: control.width; when: control.header !== null },
		Binding { target: control.footer; property: "width"; value: control.width; when: control.footer !== null },
		Binding { target: control.footer; property: "y"; value: control.height - (control.footer ? control.footer.height : 0); when: control.footer !== null }
	]
	property Item __plain: Label {
		text: control.title
		visible: control.title !== ""
		elide: Label.ElideRight
		font.bold: true
		padding: 6
	}
	property Item __box: DialogButtonBox { visible: count > 0 }
	header: __plain
	footer: __box
}
