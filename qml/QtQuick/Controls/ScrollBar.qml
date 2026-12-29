import QtQuick
import QtQuick.NativeControls

Control {
	id: control
	enum Policy { AsNeeded, AlwaysOff, AlwaysOn }
	enum SnapMode { NoSnap, SnapAlways, SnapOnRelease }
	property Item __flick // set by the attached form
	property int orientation: Qt.Vertical
	property int policy: ScrollBar.AsNeeded
	property int snapMode: ScrollBar.NoSnap
	property bool interactive: true
	property real stepSize: 0
	property real minimumSize: horizontal ? height / width : width / height
	property real size: !__flick ? 0 : horizontal ? __flick.visibleArea.widthRatio : __flick.visibleArea.heightRatio
	property real position: !__flick ? 0 : horizontal ? __flick.visibleArea.xPosition : __flick.visibleArea.yPosition
	property bool active: pressed || hovered || (__flick ? (horizontal ? __flick.movingHorizontally : __flick.movingVertically) : false)
	readonly property bool pressed: area.pressed
	readonly property bool horizontal: orientation === Qt.Horizontal
	readonly property bool vertical: !horizontal
	readonly property real visualSize: Math.max(0, Math.min(1, Math.max(size, minimumSize || 0)))
	readonly property real visualPosition: size >= 1 ? 0 : Math.max(0, Math.min(1 - visualSize, position / (1 - size) * (1 - visualSize)))
	padding: 2
	__fx: horizontal ? visualPosition : 0
	__fy: horizontal ? 0 : visualPosition
	__fw: horizontal ? visualSize : 1
	__fh: horizontal ? 1 : visualSize
	visible: policy !== ScrollBar.AlwaysOff
	readonly property bool __edge: __flick && parent === __flick // elsewhere it is placed by hand
	x: __edge && !horizontal ? parent.width - width : 0
	y: __edge && horizontal ? parent.height - height : 0
	width: __edge && horizontal ? __flick.width : implicitWidth
	height: __edge && !horizontal ? __flick.height : implicitHeight
	function __to(p) {
		p = Math.max(0, Math.min(1 - size, p))
		Ctl.write(control, "position", p)
		if (!__flick) return
		if (horizontal) Ctl.write(__flick, "contentX", __flick.originX + p * __flick.contentWidth)
		else Ctl.write(__flick, "contentY", __flick.originY + p * __flick.contentHeight)
	}
	function increase() { __to(position + (stepSize || 0.1)) }
	function decrease() { __to(position - (stepSize || 0.1)) }
	MouseArea {
		id: area
		property real grab
		anchors.fill: parent
		enabled: control.interactive
		preventStealing: true
		function at(m) { return control.horizontal ? (m.x - control.leftPadding) / Math.max(1, control.availableWidth) : (m.y - control.topPadding) / Math.max(1, control.availableHeight) }
		function track(m) {
			let room = 1 - control.visualSize
			if (room > 0) control.__to((at(m) - grab) / room * (1 - control.size))
		}
		onPressed: m => {
			let d = at(m) - control.visualPosition
			grab = d >= 0 && d <= control.visualSize ? d : control.visualSize / 2
			track(m)
		}
		onPositionChanged: m => track(m)
	}
	contentItem: Rectangle {
		implicitWidth: control.interactive ? 6 : 2
		implicitHeight: control.interactive ? 6 : 2
		radius: Math.min(width, height) / 2
		opacity: control.policy === ScrollBar.AlwaysOn || (control.active && control.size < 1) ? 0.75 : 0
		color: control.pressed ? control.palette.dark : control.palette.mid
		Behavior on opacity { NumberAnimation { duration: 200 } }
	}
}
