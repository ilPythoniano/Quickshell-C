import QtQuick
import QtQuick.NativeControls

AbstractButton {
	id: control
	property bool highlighted: false
	property var subMenu: null
	property var menu: null
	property Item arrow
	property Item __arrowPart
	readonly property bool __arrowed: Ctl.part(control, "__arrowPart", arrow)
	signal triggered()
	padding: 6
	spacing: 6
	focusPolicy: Qt.NoFocus
	activeFocusOnTab: false
	implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, __ch + topPadding + bottomPadding, implicitIndicatorHeight + topPadding + bottomPadding)
	onHoveredChanged: if (menu) menu.__over(control, hovered)
	onClicked: {
		if (!subMenu) triggered()
		if (menu) menu.__chosen(control)
	}
	contentItem: IconLabel {
		readonly property real forArrow: control.subMenu && control.arrow ? control.arrow.width + control.spacing : 0
		readonly property real forMark: control.checkable && control.indicator ? control.indicator.width + control.spacing : 0
		control: control
		leading: true
		padLeft: control.mirrored ? forArrow : forMark
		padRight: control.mirrored ? forMark : forArrow
		color: control.down || control.highlighted ? control.palette.highlightedText : control.palette.text
	}
	arrow: Item {
		id: tip
		x: control.mirrored ? control.padding : control.width - width - control.padding
		y: control.topPadding + (control.availableHeight - height) / 2
		implicitWidth: 20
		implicitHeight: 10
		width: 20
		visible: !!control.subMenu
		scale: control.mirrored ? -1 : 1
		Repeater {
			model: 4
			Rectangle { x: 8 + index; y: 1 + index; width: 1; height: 8 - 2 * index; color: control.down || control.highlighted ? control.palette.highlightedText : control.palette.text }
		}
	}
	readonly property int checkState: checked ? Qt.Checked : Qt.Unchecked
	indicator: CheckIndicator {
		control: control
		x: control.mirrored ? control.width - width - control.rightPadding : control.leftPadding
		y: control.topPadding + (control.availableHeight - height) / 2
		visible: control.checkable
	}
	background: Rectangle {
		implicitWidth: 200
		implicitHeight: 20
		color: control.palette.highlight
		visible: control.down || control.highlighted
	}
}
