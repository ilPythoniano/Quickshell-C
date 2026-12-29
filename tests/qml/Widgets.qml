import QtQuick
import Quickshell.Widgets

// Expected values follow from upstream's marginwrapper.cpp and wrapper.cpp; each line says why.
Item {
	id: top
	property var results: []
	function geo(i) { return [i.x, i.y, i.width, i.height].join(",") }
	function imp(i) { return i.implicitWidth + "x" + i.implicitHeight }
	component Box: Rectangle { implicitWidth: 40; implicitHeight: 20 }

	WrapperItem { id: plain; Box { id: plainBox } }
	WrapperItem { id: marg; margin: 5; extraMargin: 2; leftMargin: 10; Box { id: margBox } }
	WrapperItem { id: big; width: 100; height: 60; margin: 5; Box { id: bigBox } }
	WrapperItem { id: fixed; width: 100; height: 61; topMargin: 10; bottomMargin: 30; resizeChild: false; Box { id: fixedBox } }
	WrapperItem { id: over; implicitWidth: 77; Box {} }
	WrapperRectangle { id: rect; border.width: 3; margin: 4; extraMargin: 1; Box { id: rectBox } }
	WrapperRectangle { id: rect0; Box {} }
	WrapperRectangle { id: rectOut; border.width: 3; contentInsideBorder: false; Box {} }
	WrapperMouseArea { id: area; margin: 6; Box { id: areaBox } }
	WrapperItem { id: two; margin: 1; child: b2; Box { id: b1 } Box { id: b2; implicitWidth: 50 } }
	WrapperItem { id: inline; margin: 1; child: Box { implicitWidth: 60 } }
	WrapperItem { id: none; child: null; Box { id: noneBox } }
	Box { id: loose; implicitWidth: 90 }
	ClippingWrapperRectangle { id: clip; border.width: 2; margin: 3; Box { id: clipBox } }
	ClippingWrapperRectangle { id: clipOut; border.width: 2; contentUnderBorder: true; Box { id: clipOutBox } }
	ClippingRectangle { id: cr; radius: 6; topLeftRadius: 2; Box { id: crBox } }
	IconImage { id: icon; implicitSize: 24 }
	IconImage { id: wide; implicitSize: 24; width: 50 }

	Component.onCompleted: {
		let r = []
		r.push("plain " + imp(plain) + " " + geo(plainBox)) // no margins: the child's implicit size, at 0,0
		r.push("margin " + imp(marg) + " " + geo(margBox)) // left 10+2, the others 5+2: 40+19, 20+14
		r.push("read " + [marg.leftMargin, marg.topMargin, marg.margin, marg.extraMargin]) // getters include extraMargin
		r.push("resize " + imp(big) + " " + geo(bigBox)) // implicit 50x30, child fills 100x60 minus the margins
		r.push("fixed " + geo(fixedBox)) // x: half of 60; y: round(41 * 10/40) = 10
		r.push("override " + imp(over)) // width overridden, height from the child
		r.push("rect " + imp(rect) + " " + geo(rectBox) + " " + rect.extraMargin) // border 3 + extra 1 + margin 4 on each side
		r.push("rect0 " + imp(rect0) + " " + rect0.border.width) // border.width is set to 0
		r.push("rectOut " + imp(rectOut)) // border not added
		r.push("area " + imp(area) + " " + geo(areaBox)) // like WrapperItem
		r.push("two " + imp(two) + " " + (two.child === b2) + " " + b1.parent) // explicit child, the other one is unparented
		r.push("inline " + imp(inline) + " " + inline.children.length) // reparented into the wrapper
		r.push("none " + none.child + " " + imp(none)) // null selects no child
		r.push("clip " + imp(clip) + " " + clip.width + "x" + clip.height + " " + geo(clipBox) + " " + geo(clip.contentItem)) // upstream's implicitWidth alias reads the content's 46x26; the item itself is 4 larger, for the border
		r.push("clipOut " + imp(clipOut) + " " + geo(clipOutBox) + " " + clipOut.contentInsideBorder) // border takes no room
		r.push("cr " + [cr.radius, cr.topLeftRadius, cr.bottomRightRadius, cr.border.width, cr.color, cr.contentItem.children.length, crBox.parent === cr.contentItem]) // defaults: border 0, white
		r.push("icon " + [imp(icon), icon.actualSize, icon.backer.sourceSize.width, wide.actualSize, icon.source == ""]) // smaller side

		plainBox.implicitWidth = 55
		r.push("grow " + imp(plain) + " " + geo(plainBox)) // follows the child
		marg.leftMargin = undefined
		r.push("reset " + imp(marg) + " " + marg.leftMargin) // back to margin 5 + extra 2
		over.implicitWidth = undefined
		r.push("unset " + imp(over)) // back to the child's
		fixed.resizeChild = true
		r.push("resizeChild " + geo(fixedBox)) // 100 wide, 61 - 40 high, at the top margin
		big.width = 200
		r.push("wider " + geo(bigBox)) // 200 - 10
		rect.border.width = 1
		r.push("border " + imp(rect)) // 1 + 1 + 4 on each side
		plain.child = loose
		r.push("child " + imp(plain) + " " + (loose.parent === plain) + " " + plainBox.parent + " " + geo(plainBox)) // the old child is unparented and zeroed
		plain.child = null
		r.push("null " + plain.child + " " + loose.parent + " " + imp(plain)) // upstream keeps the last implicit size
		plain.child = undefined
		r.push("default " + (plain.child === plainBox) + " " + imp(plain)) // the declared child again
		clip.margin = 0
		r.push("clipMargin " + clip.width + "x" + clip.height) // 40 + 2 * 2
		inline.child.destroy()
		results = r
		later.start()
	}
	Timer {
		id: later
		interval: 20
		onTriggered: top.results = top.results.concat(["destroyed " + inline.child + " " + inline.children.length]) // no default child to fall back to
	}
}
