// `var` declares a local variable, whatever the object calls its properties.
import QtQuick
import "loader/vars.js" as Vars
Item {
	id: root
	property var results: []
	property string name: "root"
	property int n: 3
	property int sum: { var n = 10; for (var width = 0; width < 3; width++) n += width; return n }
	signal said(string name)
	width: 7
	function data2() { return "method" }
	function local() { var name = "local"; return name + this.width }
	onSaid: { var width = name; var data2 = width + "!"; results.push(data2 + arguments.length + this.name) }
	onNChanged: { if (n > 4) return; var n2 = n; { var name = n2 } results.push("n " + name) }
	Component.onCompleted: {
		var name = "x", width = 100
		var results2 = results
		var fresh
		results.push(typeof fresh)
		function height() { return "inner" }
		results.push(name + width + height())
		results.push(root.name + root.width + root.height)
		said("hey")
		results.push(root.width + data2() + root.name + sum + root.n)
		n = 4
		n = 5
		results.push(local() + root.name)
		results.push(Vars.show() + root.name + root.width)
	}
}
