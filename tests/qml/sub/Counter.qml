import QtQuick
QtObject {
	property int value: 0
	property int extra
	property QtObject sub: QtObject { property int x: 1 }
	signal poked(int v)
}
