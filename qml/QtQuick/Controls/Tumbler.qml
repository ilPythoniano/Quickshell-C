import QtQuick
import QtQuick.NativeControls

Control { // a PathView when it wraps, a ListView when it does not
	id: control
	enum PositionMode { Beginning, Center, End, Visible, Contain, SnapPosition }
	property alias model: core.model
	readonly property alias count: core.count
	property alias currentIndex: core.currentIndex
	property alias visibleItemCount: core.visibleItemCount
	property alias wrap: core.wrap
	property alias flickDeceleration: core.flickDeceleration
	readonly property Item currentItem: count && __view ? __view.currentItem : null
	readonly property bool moving: !!__view && __view.moving
	property Component delegate: Text {
		required property var modelData
		text: modelData
		font: control.font
		color: control.visualFocus ? control.palette.highlight : control.palette.text
		opacity: 1 - Math.abs(Tumbler.displacement) / (control.visibleItemCount / 2)
		horizontalAlignment: Text.AlignHCenter
		verticalAlignment: Text.AlignVCenter
	}
	property NativeTumbler __core: NativeTumbler { id: core }
	property Item __view: contentItem ? contentItem.__view === undefined ? contentItem : contentItem.__view : null
	readonly property real __step: availableHeight / Math.max(1, visibleItemCount)
	function positionViewAtIndex(i, mode) { if (__view) __view.positionViewAtIndex(i, mode) }
	function __lay() { // the size of the items and how far each one is from the middle
		let v = __view, n = count
		if (!v || !n) return
		let ring = v.offset !== undefined, half = Math.floor(visibleItemCount / 2) + (ring && visibleItemCount < n ? 1 : 0)
		let mid = ring ? n - v.offset : __step > 0 ? (v.contentY + v.preferredHighlightBegin) / __step : 0 // the index in the middle
		let near = Math.min(n, 2 * half + 3)
		for (let j = 0; j < near; j++) {
			let i = near === n ? j : Math.round(mid) - half - 1 + j
			if (ring) i = (i % n + n) % n
			let k = v.itemAtIndex(i), d = ring && n < 2 ? 0 : mid - i
			if (k) __tell(k, ring && d > half ? d - n : ring && d < -half ? d + n : d)
		}
	}
	function __rest() { // a ListView whose entries got their size after it was made
		__lay()
		if (__view && __view.offset === undefined && count && !moving) __view.positionViewAtIndex(currentIndex, Tumbler.SnapPosition)
	}
	function __tell(k, d) {
		Ctl.write(k, "width", availableWidth)
		Ctl.write(k, "height", __step)
		k.Tumbler.__set("tumbler", control)
		k.Tumbler.__set("displacement", d)
	}
	function __hand() { // to the view
		if (!__view || currentIndex < 0 || __view.currentIndex === currentIndex) return
		__view.currentIndex = currentIndex
	}
	on__ViewChanged: { __hand(); __rest() }
	on__StepChanged: __rest()
	onAvailableWidthChanged: __lay()
	onCountChanged: __rest()
	onVisibleItemCountChanged: __lay()
	onCurrentIndexChanged: __hand()
	on__Finish: { core.__ready(); __hand(); __rest() }
	focusPolicy: Qt.TabFocus
	activeFocusOnTab: true
	Connections {
		target: control.__view
		ignoreUnknownSignals: true
		function onCurrentIndexChanged() { if (control.count) core.currentIndex = control.__view.currentIndex }
		function onCountChanged() { control.__rest() }
		function onOffsetChanged() { control.__lay() }
		function onContentYChanged() { control.__lay() }
		function onPreferredHighlightBeginChanged() { control.__rest() }
		function onChildrenChanged() { control.__lay() }
	}
	Connections {
		target: control.__view && control.__view.contentItem || null
		function onChildrenChanged() { control.__lay() }
	}
	Keys.onUpPressed: if (__view) __view.decrementCurrentIndex()
	Keys.onDownPressed: if (__view) __view.incrementCurrentIndex()
	contentItem: Item {
		id: body
		readonly property Item __view: hold.item
		implicitWidth: 60
		implicitHeight: 200
		Loader { id: hold; anchors.fill: parent; sourceComponent: core.wrap ? ring : strip }
		Component {
			id: ring
			PathView {
				model: core.model
				delegate: control.delegate
				currentIndex: Math.max(0, core.currentIndex)
				pathItemCount: core.visibleItemCount + 1
				preferredHighlightBegin: 0.5
				preferredHighlightEnd: 0.5
				dragMargin: width / 2
				flickDeceleration: core.flickDeceleration
				highlightMoveDuration: 1000
				clip: true
				path: Path {
					startX: body.width / 2
					startY: -control.__step / 2
					PathLine { x: body.width / 2; y: (core.visibleItemCount + 0.5) * control.__step }
				}
			}
		}
		Component {
			id: strip
			ListView {
				model: core.model
				delegate: control.delegate
				currentIndex: Math.max(0, core.currentIndex)
				snapMode: ListView.SnapToItem
				highlightRangeMode: ListView.StrictlyEnforceRange
				preferredHighlightBegin: (height - control.__step) / 2
				preferredHighlightEnd: (height + control.__step) / 2
				flickDeceleration: core.flickDeceleration
				highlightMoveDuration: 1000
				clip: true
			}
		}
	}
}
