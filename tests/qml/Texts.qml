import QtQuick
Item {
	id: r
	property string live
	Component.onCompleted: {
		const n = (x) => Math.round(x * 100) / 100;
		// changes are visible at once
		const s = [n(q.implicitWidth)]; q.text = "Changed text"; s.push(n(q.implicitWidth), n(q.width), n(b.width)); q.font.bold = true; s.push(n(q.contentWidth)); q.font.bold = false;
		q.wrapMode = Text.Wrap; q.width = 50; s.push(q.lineCount, q.height, n(q.contentWidth)); q.width = undefined; s.push(q.lineCount, q.height, n(q.width)); q.text = ""; s.push(n(q.width), q.height); q.padding = 3; s.push(q.height, q.topPadding); q.text = "Hello"; q.padding = 0;
		live = s.join(" ");
	}
	property var results: {
		let a = [];
		const rc = (q) => [q.x, q.y, q.width, q.height].map(v => Math.round(v * 100) / 100).join(",");
		const n = (x) => Math.round(x * 100) / 100;
		const d = (k, t) => a.push(k + ": iw=" + n(t.implicitWidth) + " ih=" + n(t.implicitHeight) + " w=" + n(t.width) + " h=" + n(t.height) + " cw=" + n(t.contentWidth) + " ch=" + n(t.contentHeight) + " pw=" + n(t.paintedWidth) + " bl=" + n(t.baselineOffset) + " lc=" + t.lineCount + " tr=" + t.truncated);
		d("def", a0); d("empty", a1); d("emptypad", a2); d("bottom", a3); d("vc", a4); d("wrapml", a6); d("elide0", a7); d("lh", a8); d("rich", b0); d("lhfix", b1); d("vfit", b3); d("widthOnly", b4);
		a.push("font " + a0.font.family + "|" + a0.font.pixelSize + "|" + a0.font.pointSize + "|" + a0.font.weight + "|" + a0.font.bold);
		a.push("fi " + b3.fontInfo.pixelSize + "|" + b3.fontInfo.pointSize + "|" + b3.fontInfo.family + "|" + b3.fontInfo.weight+ "|" + b3.fontInfo.bold + "|" + b3.fontInfo.italic + "|" + b3.fontInfo.styleName);
		a.push("fam " + a5.font.family + "|" + a5.font.pixelSize + "|" + a5.font.pointSize);
		for (const [k, t] of [["alR", c0], ["alC", c1], ["just", c2], ["left", c4], ["hfit", c5], ["fitwrap", c6], ["fitml", c7], ["styled", c8], ["md", c9], ["richw", d0], ["max", d1], ["any", d2], ["w0", d3], ["rtl", d4], ["bold", d5], ["spc", d6], ["pt", d8], ["copy", d9], ["h0", e0], ["elmlnw", e1], ["pads", e2], ["fam", e3], ["anch", e4], ["autohtml", e5], ["nl", e6], ["under", e7], ["nl2", g0], ["nl3", g1], ["w0wrap", g2], ["rw1", g3], ["rw2", g4], ["rw3", g5], ["elwrap", g6], ["elword", g7], ["mlhard", g8], ["mlh", g9], ["rel", h0], ["md2", h1], ["rfit", h2], ["ralign", h3], ["w0r", h4], ["nlb", h5]]) d(k, t);
		a.push("ha " + [c0, d4, a0].map(t => t.horizontalAlignment + "/" + t.effectiveHorizontalAlignment).join(" ") + " pad " + e2.leftPadding + "," + e2.topPadding + "," + e2.rightPadding);
		a.push("fonts " + [d5, d8, d9, e3].map(t => [t.font.pixelSize, t.font.pointSize, t.font.weight, t.font.bold, t.font.italic].join("|")).join(" "));
		a.push("defaults " + [a0.textFormat, a0.wrapMode, a0.elide, a0.maximumLineCount, a0.lineHeight, a0.lineHeightMode, a0.verticalAlignment, a0.style, a0.fontSizeMode, a0.minimumPixelSize, a0.minimumPointSize, a0.renderType, a0.color, a0.linkColor, a0.styleColor, a0.font.capitalization, a0.font.letterSpacing, a0.font.kerning, a0.hoveredLink].join(" "));
		a.push("link " + c8.linkAt(30, 7) + "|" + c8.linkAt(3, 7) + "|" + a0.linkAt(3, 3));
		a.push("live " + live);
		const m = (k, t) => a.push(k + ": h=" + n(t.height) + " a=" + n(t.ascent) + " d=" + n(t.descent) + " l=" + n(t.leading) + " ls=" + n(t.lineSpacing) + " mxw=" + n(t.maximumCharacterWidth) + " xh=" + n(t.xHeight) + " ul=" + n(t.underlinePosition) + " ol=" + n(t.overlinePosition) + " st=" + n(t.strikeOutPosition) + " lw=" + n(t.lineWidth) + " adv=" + n(t.advanceWidth("Hello")) + " br=" + rc(t.boundingRect("Hello")) + " el=" + t.elidedText("Hello world foo", Text.ElideRight, 50));
		m("fm", f0);
		a.push("tm " + n(t0.advanceWidth) + " " + n(t0.boundingRect.y) + " " + n(t0.boundingRect.height) + " " + t0.elidedText + " " + n(t0.height));
		return a;
	}
	Text { id: a0; text: "Hello world" }
	Text { id: a1 }
	Text { id: a2; padding: 5; leftPadding: 7 }
	Text { id: a3; text: "Hello"; height: 50; verticalAlignment: Text.AlignBottom; topPadding: 3 }
	Text { id: a4; text: "Hello"; height: 51; verticalAlignment: Text.AlignVCenter; font.pixelSize: 15 }
	Text { id: a5; text: "The quick brown fox jumps over"; width: 80; wrapMode: Text.WordWrap; font.pixelSize: 16; font.family: "DejaVu Sans" }
	Text { id: a6; text: "The quick brown fox jumps over"; width: 80; wrapMode: Text.WordWrap; maximumLineCount: 2; elide: Text.ElideRight }
	Text { id: a7; text: "The quick brown fox"; width: 60; elide: Text.ElideRight }
	Text { id: a8; text: "a\nb\nc"; lineHeight: 1.5 }
	Text { id: b0; text: "The <b>quick</b><br>brown"; textFormat: Text.RichText }
	Text { id: b1; text: "a\nb\nc"; lineHeight: 30; lineHeightMode: Text.FixedHeight }
	Text { id: b3; text: "The quick"; width: 200; height: 30; fontSizeMode: Text.VerticalFit; font.pixelSize: 40 }
	Text { id: b4; text: "The quick brown fox"; width: 60 }
	Text { id: c0; text: "Hello\nworld wide"; width: 100; horizontalAlignment: Text.AlignRight }
	Text { id: c1; text: "Hello\nworld wide"; horizontalAlignment: Text.AlignHCenter }
	Text { id: c2; text: "The quick brown fox jumps over"; width: 90; wrapMode: Text.WordWrap; horizontalAlignment: Text.AlignJustify }
	Text { id: c4; text: "The quick brown fox"; width: 70; elide: Text.ElideLeft }
	Text { id: c5; text: "The quick brown fox"; width: 90; fontSizeMode: Text.HorizontalFit; minimumPixelSize: 4; font.pixelSize: 30 }
	Text { id: c6; text: "The quick brown fox jumps"; width: 90; height: 60; fontSizeMode: Text.Fit; wrapMode: Text.WordWrap; minimumPixelSize: 4; font.pixelSize: 40 }
	Text { id: c7; text: "The quick brown fox jumps"; width: 90; fontSizeMode: Text.HorizontalFit; wrapMode: Text.WordWrap; minimumPixelSize: 4; font.pixelSize: 20 }
	Text { id: c8; text: "The <a href='x:y'>quick</a> <b>brown</b>"; textFormat: Text.StyledText }
	Text { id: c9; text: "Some *emphasis* and **bold**"; textFormat: Text.MarkdownText }
	Text { id: d0; text: "The quick <b>brown</b> fox jumps over"; textFormat: Text.RichText; width: 90; wrapMode: Text.WordWrap }
	Text { id: d1; text: "a\nb\nc\nd"; maximumLineCount: 2 }
	Text { id: d2; text: "Donaudampfschiff"; width: 50; wrapMode: Text.WrapAnywhere }
	Text { id: d3; text: "The quick"; width: 0; elide: Text.ElideRight }
	Text { id: d4; text: "\u05e9\u05dc\u05d5\u05dd"; width: 100 }
	Text { id: d5; text: "Hello world"; font.bold: true }
	Text { id: d6; text: "Hello world"; font.letterSpacing: 2; font.wordSpacing: 5 }
	Text { id: d8; text: "Hello world"; font.pointSize: 10; font.italic: true; font.weight: Font.DemiBold }
	Text { id: d9; text: "Hello world"; font: d8.font }
	Text { id: e0; text: "The quick brown fox"; width: 60; height: 5; wrapMode: Text.WordWrap; elide: Text.ElideRight }
	Text { id: e1; text: "The quick brown fox\nsecond line"; width: 60; elide: Text.ElideRight }
	Text { id: e2; text: "Hello world"; padding: 4; leftPadding: 10; topPadding: 0; width: 50; elide: Text.ElideRight }
	Text { id: e3; text: "Hello world"; font { family: "DejaVu Sans Mono"; pixelSize: 14; bold: true } }
	Item { width: 70; height: 40; Text { id: e4; text: "The quick brown fox"; anchors.fill: parent; wrapMode: Text.WordWrap; verticalAlignment: Text.AlignVCenter } }
	Text { id: e5; text: "one<br>two <i>three</i>" }
	Text { id: e6; text: "a\n" }
	Text { id: e7; text: "Hello"; font.underline: true; color: "red"; opacity: 0.5 }
	Text { id: g0; text: "a\n\n" }
	Text { id: g1; text: "a\nb\n"; verticalAlignment: Text.AlignBottom; height: 90 }
	Text { id: g2; text: "The quick"; width: 0; wrapMode: Text.WordWrap }
	Text { id: g3; text: "The <b>quick</b>"; textFormat: Text.RichText; width: 90; wrapMode: Text.WordWrap }
	Text { id: g4; text: "The quick <b>brown</b> fox"; textFormat: Text.RichText; width: 60 }
	Text { id: g5; text: "The quick<br>brown"; textFormat: Text.RichText; width: 90 }
	Text { id: g6; text: "The quick brown fox jumps"; width: 60; wrapMode: Text.WordWrap; elide: Text.ElideRight }
	Text { id: g7; text: "Donaudampfschiff"; width: 60; wrapMode: Text.WordWrap; elide: Text.ElideRight }
	Text { id: g8; text: "The quick brown fox\nsecond"; width: 60; maximumLineCount: 3; elide: Text.ElideRight }
	Text { id: g9; text: "The quick brown fox\nsecond line is long"; width: 60; height: 40; elide: Text.ElideRight }
	Text { id: h0; text: "The quick brown fox jumps"; textFormat: Text.RichText; width: 60; elide: Text.ElideRight; maximumLineCount: 1; wrapMode: Text.WordWrap }
	Text { id: h1; text: "# Title\n\nbody text"; textFormat: Text.MarkdownText; width: 200 }
	Text { id: h2; text: "The quick brown"; textFormat: Text.RichText; width: 60; height: 20; fontSizeMode: Text.Fit; font.pixelSize: 30 }
	Text { id: h3; text: "Hello"; width: 100; height: 40; horizontalAlignment: Text.AlignRight; font.pixelSize: 14 }
	Text { id: h4; text: "The <b>quick</b>"; textFormat: Text.RichText; width: 0; wrapMode: Text.WordWrap }
	Text { id: h5; text: "\n" }
	Text { id: q; text: "Hello" }
	Item { id: b; width: q.implicitWidth + 10 }
	FontMetrics { id: f0; font.pixelSize: 17 }
	TextMetrics { id: t0; text: "Hello world"; elide: Text.ElideRight; elideWidth: 40 }
}
