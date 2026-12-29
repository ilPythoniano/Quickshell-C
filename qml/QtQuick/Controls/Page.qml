import QtQuick
import QtQuick.NativeControls

Pane { // a header above the content, a footer below
	id: control
	property string title
	property Item header
	property Item footer
	property Item __headPart
	property Item __footPart
	readonly property bool __headed: Ctl.part(control, "__headPart", header)
	readonly property bool __footed: Ctl.part(control, "__footPart", footer)
	readonly property real implicitHeaderWidth: header && header.visible ? header.implicitWidth : 0
	readonly property real implicitHeaderHeight: header && header.visible ? header.implicitHeight : 0
	readonly property real implicitFooterWidth: footer && footer.visible ? footer.implicitWidth : 0
	readonly property real implicitFooterHeight: footer && footer.visible ? footer.implicitHeight : 0
	readonly property real __above: header && header.visible ? header.height + spacing : 0
	readonly property real __below: footer && footer.visible ? footer.height + spacing : 0
	padding: 0
	implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, contentWidth + leftPadding + rightPadding, implicitHeaderWidth, implicitFooterWidth)
	implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, contentHeight + topPadding + bottomPadding
		+ (implicitHeaderHeight > 0 ? implicitHeaderHeight + spacing : 0) + (implicitFooterHeight > 0 ? implicitFooterHeight + spacing : 0))
	__fy: availableHeight > 0 ? __above / availableHeight : 0
	__fh: availableHeight > 0 ? Math.max(0, availableHeight - __above - __below) / availableHeight : 1
	function __tell(bar, where) { if (bar && bar.position !== undefined) Ctl.write(bar, "position", where) }
	onHeaderChanged: __tell(header, 0)
	onFooterChanged: __tell(footer, 1)
	Component.onCompleted: { __tell(header, 0); __tell(footer, 1) }
	Binding { target: control.header; property: "width"; value: control.width; when: control.header !== null }
	Binding { target: control.footer; property: "width"; value: control.width; when: control.footer !== null }
	Binding { target: control.footer; property: "y"; value: control.height - (control.footer ? control.footer.height : 0); when: control.footer !== null }
}
