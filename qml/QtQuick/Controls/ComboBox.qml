import QtQuick
import QtQuick.NativeControls

NativeCombo {
	id: control
	__scope: true
	enum ImplicitContentWidthPolicy { ContentItemImplicitWidth, WidestText, WidestTextWhenCompleted }
	property int implicitContentWidthPolicy: ComboBox.ContentItemImplicitWidth
	property real __widest: 0
	readonly property real __ch: contentItem ? contentItem.implicitHeight : 0
	property bool hoverEnabled: true
	property bool wheelEnabled: false
	property bool mirrored: false
	readonly property bool hovered: hoverEnabled && hover.hovered
	property bool visualFocus: false
	property string textRole
	property string valueRole
	property string displayText: currentText
	property bool editable: false
	property string editText: currentText
	property bool flat: false
	property bool down: pressed || (popup ? popup.visible : false)
	property Component delegate
	property Item indicator
	property Item __part
	readonly property bool __parted: Ctl.part(control, "__part", indicator)
	property Popup popup
	readonly property string currentText: __rev >= 0 ? textAt(currentIndex) : ""
	readonly property var currentValue: __rev >= 0 ? valueAt(currentIndex) : undefined
	readonly property int highlightedIndex: __hi
	readonly property bool pressed: area.pressed && area.containsMouse
	readonly property var delegateModel: model
	readonly property real implicitIndicatorWidth: indicator ? indicator.implicitWidth : 0
	readonly property real implicitIndicatorHeight: indicator ? indicator.implicitHeight : 0
	property int __hi: -1
	property bool __ready: false
	property Item __view // what lists the entries in the popup
	signal activated(int index)
	signal highlighted(int index)
	signal accepted()
	focusPolicy: Qt.StrongFocus
	activeFocusOnTab: true
	spacing: 0
	leftPadding: padding + (mirrored && indicator && indicator.visible ? indicator.width + spacing : 0)
	rightPadding: padding + (!mirrored && indicator && indicator.visible ? indicator.width + spacing : 0)
	implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, __wide + leftPadding + rightPadding)
	readonly property real __wide: !__ready || implicitContentWidthPolicy === ComboBox.ContentItemImplicitWidth ? implicitContentWidth
		: implicitContentWidthPolicy === ComboBox.WidestText ? __measure(__rev, font) : __widest
	TextMetrics { id: metrics }
	function __measure(rev, font) { // the widest entry, as the content item would show it
		let w = 0, pad = contentItem && contentItem.leftPadding !== undefined ? contentItem.leftPadding + contentItem.rightPadding : 0
		metrics.font = font
		for (let i = 0; i < count; i++) {
			metrics.text = textAt(i)
			w = Math.max(w, Math.ceil(metrics.advanceWidth))
		}
		return w + pad
	}
	onImplicitContentWidthPolicyChanged: if (__ready) __widest = __measure()
	implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, __ch + topPadding + bottomPadding, implicitIndicatorHeight + topPadding + bottomPadding)

	function textAt(i) {
		let t = __data(i, textRole)
		return t === undefined || t === null || typeof t === "object" ? "" : String(t)
	}
	function valueAt(i) { return __data(i, valueRole) }
	function indexOfValue(v) {
		for (let i = 0; i < count; i++) if (valueAt(i) === v) return i
		return -1
	}
	function find(text, flags) {
		let how = flags === undefined ? 16 : flags
		let fold = s => how & 16 ? s : s.toLowerCase()
		let want = fold(text)
		for (let i = 0; i < count; i++) {
			let s = fold(textAt(i)), kind = how & 15 // Qt.MatchExactly 0, MatchContains 1, MatchStartsWith 2, MatchEndsWith 3, MatchFixedString 8, MatchCaseSensitive 16
			if (kind === 1 ? s.includes(want) : kind === 2 ? s.startsWith(want)
				: kind === 3 ? s.endsWith(want) : kind ? s === want : textAt(i) === text) return i
		}
		return -1
	}
	function __pick(i) {
		Ctl.write(control, "currentIndex", i)
		activated(i)
	}
	function incrementCurrentIndex() { if (currentIndex < count - 1) __pick(currentIndex + 1) }
	function decrementCurrentIndex() { if (currentIndex > 0) __pick(currentIndex - 1) }
	function __light(i) {
		if (i === __hi) return
		__hi = i
		if (i >= 0) highlighted(i)
	}
	function __step(to) { // the keyboard
		to = Math.max(0, Math.min(count - 1, to))
		if (popup && popup.visible) __light(to)
		else if (to !== currentIndex) __pick(to)
	}
	function __toggle(accept) {
		if (!popup) return
		if (!popup.visible) { popup.open(); return }
		if (accept && __hi >= 0) __pick(__hi)
		popup.close()
	}
	function __entry(item) { return __view.indexAt(item.x + item.width / 2, item.y + item.height / 2) }
	function __clicked(item) {
		__hi = __entry(item)
		__toggle(true)
	}
	function __hovered(item) { __light(__entry(item)) }
	function __find(item) {
		if (!item) return null
		if (item.delegate !== undefined && item.contentItem) return item
		for (let k of item.children) {
			let v = __find(k)
			if (v) return v
		}
		return null
	}
	function __adopt() { // a popup of the user's own lists `delegateModel` without saying how
		if (popup) popup.__combo = control
		__view = popup ? __find(popup.contentItem) : null
		if (__view && !__view.delegate) __view.delegate = Qt.binding(() => control.delegate)
	}
	HoverHandler { id: hover; enabled: control.hoverEnabled }
	onPopupChanged: if (__ready) __adopt()
	Component.onCompleted: {
		__adopt()
		__ready = true
		__widest = __measure()
		__loaded()
	}
	Connections {
		target: control.popup
		function onAboutToShow() {
			control.__adopt()
			control.__hi = control.currentIndex
			let v = control.__view // no height, no entries; and most have the height of their entries
			if (v && !v.implicitHeight) Ctl.write(v, "implicitHeight", 1)
		}
		function onClosed() { control.__hi = -1 }
	}
	Connections { // a list that grows while it is laid out leaves out the last entries
		target: control.__view
		function onHeightChanged() { Qt.callLater(control.__relay) }
	}
	function __relay() { if (__view) __view.forceLayout() }
	Keys.onPressed: e => {
		let open = popup && popup.visible, at = open ? __hi : currentIndex
		if (e.key === Qt.Key_Down) __step(at + 1)
		else if (e.key === Qt.Key_Up) __step(at - 1)
		else if (e.key === Qt.Key_Home) __step(0)
		else if (e.key === Qt.Key_End) __step(count - 1)
		else if (e.key === Qt.Key_Space) __toggle(true)
		else if (open && (e.key === Qt.Key_Return || e.key === Qt.Key_Enter)) __toggle(true)
		else if (open && e.key === Qt.Key_Escape) popup.close()
		else return
		e.accepted = true
	}
	MouseArea {
		id: area
		anchors.fill: parent
		onPressed: control.forceActiveFocus()
		onReleased: if (containsMouse) control.__toggle(false)
		onWheel: w => {
			w.accepted = control.wheelEnabled && !(control.popup && control.popup.visible)
			if (w.accepted) control.__step(control.currentIndex + (w.angleDelta.y > 0 ? -1 : 1))
		}
	}
	delegate: ItemDelegate {
		required property int index
		width: ListView.view ? ListView.view.width : implicitWidth
		text: control.textAt(index)
		font.weight: control.currentIndex === index ? Font.DemiBold : Font.Normal
		highlighted: control.highlightedIndex === index
		hoverEnabled: control.hoverEnabled
	}
	indicator: Item {
		x: control.mirrored ? control.padding : control.width - width - control.padding
		y: control.topPadding + (control.availableHeight - height) / 2
		implicitWidth: 20
		implicitHeight: 10
		Rectangle { x: 5; y: 4; width: 6; height: 2; rotation: 45; color: control.palette.buttonText }
		Rectangle { x: 9; y: 4; width: 6; height: 2; rotation: -45; color: control.palette.buttonText }
	}
	contentItem: Text {
		topPadding: 4
		leftPadding: 4 - control.padding
		rightPadding: 4 - control.padding
		bottomPadding: 4
		text: control.editable ? control.editText : control.displayText
		font: control.font
		color: control.palette.buttonText
		elide: Text.ElideRight
		verticalAlignment: Text.AlignVCenter
	}
	background: FusionPanel {
		control: control
		implicitWidth: 120
		implicitHeight: 24
		visible: !control.flat || control.down
	}
	popup: Popup {
		id: list
		width: control.width
		height: Math.min(contentItem.implicitHeight + 2, __room - topMargin - bottomMargin)
		topMargin: 6
		bottomMargin: 6
		padding: 1
		contentItem: ListView {
			clip: true
			implicitHeight: contentHeight
			model: control.delegateModel
			currentIndex: control.highlightedIndex
			highlightRangeMode: ListView.ApplyRange
			highlightMoveDuration: 0
			ScrollBar.vertical: ScrollBar {}
		}
		background: Rectangle {
			color: list.palette.window
			border.color: Qt.darker(control.palette.window, 1.4)
		}
	}
}
