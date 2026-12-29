import QtQuick

QtObject { // the `up` and `down` groups of a SpinBox
	property Item indicator
	property bool pressed: false
	property bool hovered: false
	readonly property real implicitIndicatorWidth: indicator ? indicator.implicitWidth : 0
	readonly property real implicitIndicatorHeight: indicator ? indicator.implicitHeight : 0
}
