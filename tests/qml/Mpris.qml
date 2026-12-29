import QtQml
import Quickshell.Services.Mpris

QtObject {
	id: root
	property var results: []
	property var trace: []
	property int count: Mpris.players.values.length
	property var p: null
	property real shown: p ? p.position : -1
	property int shownRuns: 0
	onShownChanged: shownRuns++
	function pick(name) { p = Mpris.players.values.find(x => x.dbusName.endsWith(name)) ?? null; return p !== null }
	function run(code) { return String(eval(code)) }
	function note(s) { trace.push(s + ":" + p.trackTitle + "/" + p.uniqueId + "/" + p.length) }
	function names() {
		return [MprisPlaybackState.toString(MprisPlaybackState.Stopped), MprisPlaybackState.toString(1), MprisPlaybackState.toString(2), MprisPlaybackState.toString(9),
			MprisLoopState.toString(0), MprisLoopState.toString(MprisLoopState.Track), MprisLoopState.toString(2), MprisLoopState.toString(-1)].join()
	}
	property Connections c: Connections {
		target: root.p
		function onTrackChanged() { root.note("track") }
		function onTrackTitleChanged() { root.note("title") }
		function onUniqueIdChanged() { root.note("uid") }
		function onPostTrackChanged() { root.note("post") }
	}
}
