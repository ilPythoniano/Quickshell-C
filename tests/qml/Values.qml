import QtQuick
QtObject {
	id: root
	property rect r: Qt.rect(1, 2, 30, 40)
	property string z: "a\u0000b"
	property var results: [r.left, r.right, r.top, r.bottom, r.x, z.length, String(root.objectName === ""), typeof root.objectName, Qt.MatchExactly, Qt.MatchContains, Qt.MatchStartsWith, Qt.MatchFixedString, Qt.MatchCaseSensitive, Qt.MatchRegularExpression, Qt.MatchWildcard, Qt.MatchRecursive, Qt.MatchWrap, Qt.MatchEndsWith, String(r), String(Qt.point(1,2)), String(Qt.size(1.5,2)), Qt.vector2d(3,4).length(), String(Qt.vector3d(1,2,3)), Qt.vector2d(1,2).plus(Qt.vector2d(1,1)).x, Qt.rgba(1,0,0,.5).hslHue, String(Qt.colorEqual("red", "#ff0000")), JSON.stringify(Qt.point(1,2)), Qt.formatDateTime(new Date(2020,1,3,4,5,6), "ddd dd MMM yyyy hh:mm:ss ap"), Qt.locale("en_US").dayName(1), Number(1234.5).toLocaleString(Qt.locale("en_US"), "f", 2)]
}
