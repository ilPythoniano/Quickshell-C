import QtQuick

TableView {
	id: control
	property string textRole: !model && syncView ? "display" : ""
	property bool movableColumns: false
	__header: 1
	syncDirection: Qt.Horizontal
	resizableColumns: true
	implicitWidth: syncView ? syncView.width : 0
	implicitHeight: Math.max(1, contentHeight)
	delegate: HorizontalHeaderViewDelegate {}
}
