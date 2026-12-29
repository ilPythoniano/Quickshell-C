import QtQuick

QtObject { // the `icon` group of the buttons
	property string name
	property url source
	property real width: 16
	property real height: 16
	property color color: "transparent"
	property bool cache: true
	readonly property string file: source != "" ? source : name ? "image://icon/" + name : ""
}
