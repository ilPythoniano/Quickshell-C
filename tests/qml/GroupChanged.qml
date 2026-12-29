// Handlers for a property that is made of members, such as `font`.
import QtQuick
import QtQuick.Controls
Item {
	property var results: []
	function n(s) { if (results[results.length - 1] !== s || s !== "ss") results.push(s) } // Qt tells of a source size twice
	Text { id: t; text: "a"; onFontChanged: n("font") ; font.pixelSize: 10 }
	TextInput { id: ti; onFontChanged: n("ti") ; }
	TextEdit { id: te; onFontChanged: n("te") }
	TextMetrics { id: tm; onFontChanged: n("tm") }
	FontMetrics { id: fm; onFontChanged: n("fm") }
	Label { id: lb; onFontChanged: n("lb") }
	Button { id: bt; onFontChanged: n("bt") }
	Image { id: im; onSourceSizeChanged: n("ss") }
	MouseArea { id: ma; drag.onActiveChanged: n("da") }
	DragHandler { id: dh; onCentroidChanged: n("c"); onActiveTranslationChanged: n("at"); onPersistentTranslationChanged: n("pt") }
	HoverHandler { id: hh; onPointChanged: n("p") }
	PinchHandler { id: ph; onCentroidChanged: n("pc"); onActiveTranslationChanged: n("pat"); onPersistentTranslationChanged: n("ppt") }
	property alias face: aliased.font
	Text { id: aliased; onFontChanged: n("inside") }
	onFaceChanged: n("alias")
	Connections { target: t; function onFontChanged() { n("connected") } }
	Component.onCompleted: {
		results.length = 0
		t.font.pixelSize = 20; t.font.bold = true; ti.font.bold = true; te.font.bold = true; tm.font.bold = true; fm.font.bold = true; lb.font.bold = true; bt.font.bold = true
		im.sourceSize = Qt.size(3, 4); n("one"); im.sourceSize.width = 5; 
		aliased.font.bold = true; aliased.font.pixelSize = 9; face.italic = true
		t.font = Qt.font({pixelSize: 11, italic: true})
	}
}
