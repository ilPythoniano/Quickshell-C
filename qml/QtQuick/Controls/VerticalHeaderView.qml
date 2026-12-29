import QtQuick

TableView {
	id: control
	property string textRole: !model && syncView ? "display" : ""
	property bool movableRows: false
	__header: 2
	syncDirection: Qt.Vertical
	resizableRows: true
	implicitWidth: Math.max(1, contentWidth)
	implicitHeight: syncView ? syncView.height : 0
	delegate: VerticalHeaderViewDelegate {}
}
