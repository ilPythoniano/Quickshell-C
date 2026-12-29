import QtQuick
import QtQuick.NativeControls

Window { // bars above and below the content
	id: control
	property Item menuBar
	property Item header
	property Item footer
	property Item background
	property var locale: Qt.locale()
	property real topPadding: page.above + page.tall(header) // the bars are in the paddings
	property real leftPadding: 0
	property real rightPadding: 0
	property real bottomPadding: page.below
	property alias font: page.font
	property alias palette: page.palette
	default property alias contentData: body.data
	readonly property alias contentItem: body
	readonly property Item __body: body
	readonly property Item activeFocusControl: { let k = Ctl.control(__focused); return k === page ? null : k }
	// The focus moves inside the window without a word from activeFocusItem: whoever has it tells when it loses it. The root
	// keeps activeFocus all the time, so with nobody else around `page` takes its place.
	property int __turn: 0
	readonly property Item __focused: {
		__turn
		let f = activeFocusItem
		if (f) f.activeFocus // to hear of the loss
		return f
	}
	on__FocusedChanged: if (__focused && !__focused.parent) Qt.callLater(__hold)
	function __hold() {
		if (activeFocusItem && !activeFocusItem.parent) page.focus = true
		__turn++
	}
	color: palette.window
	function __tell(bar, where) { if (bar && bar.position !== undefined) Ctl.write(bar, "position", where) }
	onHeaderChanged: __tell(header, 0)
	onFooterChanged: __tell(footer, 1)
	Component.onCompleted: { __tell(header, 0); __tell(footer, 1) }
	NativeControl {
		id: page
		property Item menuPart
		property Item headPart
		property Item footPart
		property int freeMenu: Ctl.lay(control.menuBar)
		property int freeHead: Ctl.lay(control.header)
		property int freeFoot: Ctl.lay(control.footer)
		readonly property bool shown: [Ctl.part(page, "menuPart", control.menuBar), Ctl.part(page, "headPart", control.header), Ctl.part(page, "footPart", control.footer)].length > 0
		function tall(bar) { return bar && bar.visible ? bar.height : 0 }
		readonly property real above: tall(control.menuBar)
		readonly property real below: tall(control.footer)
		readonly property bool laid: {
			for (let [bar, free, z, y] of [[control.menuBar, freeMenu, 2, 0], [control.header, freeHead, 1, above], [control.footer, freeFoot, 1, height - below]]) {
				if (!bar) continue
				if (!bar.z) bar.z = z
				if (free & 1) bar.width = width
				bar.x = 0
				bar.y = y
			}
			return true
		}
		width: control.width
		height: control.height
		background: control.background
		Item {
			id: body
			x: control.leftPadding
			y: control.topPadding
			width: page.width - x - control.rightPadding
			height: page.height - y - control.bottomPadding
		}
	}
}
