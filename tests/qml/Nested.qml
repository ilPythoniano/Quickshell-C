import QtQuick
import QtQml
// Models that change while a view is creating or dropping their rows; run by test_engine. Real Qt loses rows in some of these.
Item {
	id: root
	property var results: []
	property int checks: 0
	function check(what, got, want) {
		checks++
		if (got !== want) results.push(what + ": " + got + ", expected " + want)
	}
	function rows(model, rep, box) { // rows, children and the index of each
		let s = []
		for (let i = 0; i < model.count; i++) s.push(rep.itemAt(i) ? rep.itemAt(i).index : "null")
		return model.count + " " + (box.children.length - 1) + " " + s.join()
	}
	property int made: 0 // stops a runaway view
	component Row: Item { required property int index }

	ListModel { id: grow; ListElement { a: 1 } }
	Item { id: growBox; Repeater { id: growRep; model: grow; delegate: Row { Component.onCompleted: if (grow.count < 3 && root.made++ < 20) grow.insert(0, {a: 9}) } } }

	ListModel { id: two }
	Item { id: boxA; Repeater { id: repA; model: two; delegate: Row {} } }
	Item { id: boxB; Repeater { id: repB; model: two; delegate: Row { Component.onCompleted: if (two.count == 1) two.remove(0) } } }

	ListModel { id: two2 }
	Item { id: boxC; Repeater { id: repC; model: two2; delegate: Row { Component.onCompleted: if (two2.count == 1) two2.remove(0) } } }
	Item { id: boxD; Repeater { id: repD; model: two2; delegate: Row {} } }

	ListModel { id: drop }
	property bool refill: false
	property string seen
	Item {
		id: dropBox
		Repeater {
			id: dropRep
			model: drop
			delegate: Row {}
			onItemRemoved: if (root.refill) { root.refill = false; drop.insert(0, {a: 7}); drop.append({a: 8}); root.seen = root.rows(drop, dropRep, dropBox).replace(/ \d+/, "") } // the dropped are children until their signal is over
		}
	}

	ListModel { id: wipe }
	Item { id: wipeBox; Repeater { id: wipeRep; model: wipe; delegate: Row { Component.onCompleted: if (wipe.count == 3) wipe.clear() } } }

	ListModel { id: shift }
	Item { id: shiftBox; Repeater { id: shiftRep; model: shift; delegate: Row { required property int a; Component.onCompleted: if (a == 3) shift.move(2, 0, 1) } } }

	property int ups: 1
	Item { id: upBox; Repeater { id: upRep; model: root.ups; delegate: Item { Component.onCompleted: if (root.ups < 10) root.ups++ } } }

	ListModel { id: live; ListElement { a: 1 } ListElement { a: 2 } }
	Instantiator { id: inst; model: live; delegate: QtObject {} onObjectRemoved: if (!active) active = true }

	Component.onCompleted: {
		grow.append({a: 2})
		check("grows while creating", rows(grow, growRep, growBox), "4 4 0,1,2,3")
		two.append({a: 1})
		check("second view removes, first", rows(two, repA, boxA), "0 0 ")
		check("second view removes, second", rows(two, repB, boxB), "0 0 ")
		two2.append({a: 1})
		check("first view removes, first", rows(two2, repC, boxC), "0 0 ")
		check("first view removes, second", rows(two2, repD, boxD), "0 0 ")
		for (let i = 0; i < 4; i++) drop.append({a: i})
		refill = true
		drop.remove(1, 2)
		check("refilled while dropping, inside", seen, "4 0,1,2,3")
		check("refilled while dropping", rows(drop, dropRep, dropBox), "4 4 0,1,2,3")
		for (let i = 0; i < 3; i++) wipe.append({a: i})
		check("cleared while creating", rows(wipe, wipeRep, wipeBox), "0 0 ")
		for (let i = 1; i < 4; i++) shift.append({a: i})
		check("moved while creating", rows(shift, shiftRep, shiftBox), "3 3 0,1,2")
		check("moved row", shiftRep.itemAt(0).a, 3)
		check("number grows", ups + " " + upRep.count + " " + (upBox.children.length - 1), "10 10 10")
		inst.active = false
		check("turned on again while dropping", inst.count + " " + (inst.objectAt(1) !== null), "2 true")
	}
}
