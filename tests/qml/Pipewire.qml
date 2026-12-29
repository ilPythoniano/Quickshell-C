import QtQml
import Quickshell.Services.Pipewire
// Driven by tests/test_pipewire.c. The strings are bindings, so they also prove the change signals.
QtObject {
	id: root
	property var results: []
	property string sinkName: "sink-a"
	property bool holdSink: false
	property bool holdGroups: false
	property bool metering: false
	property bool meterOn: true
	property int readyChanges: 0
	property int configuredSignals: 0
	readonly property var sink: Pipewire.nodes.values.find(n => n.name === sinkName) ?? null

	property var tracker: PwObjectTracker { objects: root.holdSink && root.sink ? [root.sink] : [] }
	property var groupTracker: PwObjectTracker { objects: root.holdGroups ? Pipewire.linkGroups.values : [] }
	property var linkTracker: PwNodeLinkTracker { node: root.sink }
	property var meter: PwNodePeakMonitor { node: root.metering ? root.sink : null; enabled: root.meterOn }
	// Without bindings: only the module itself can clear these when the node goes.
	property var pinnedObjects: PwObjectTracker {}
	property var pinnedLinks: PwNodeLinkTracker {}
	property var pinnedMeter: PwNodePeakMonitor { enabled: false }
	// A handler that runs while objects are being held sets another list.
	property bool nesting: false
	property var linkHolder: PwObjectTracker {}
	property var nested: PwObjectTracker {}
	property var nestedHook: Connections {
		target: root.nesting ? Pipewire.linkGroups.values[0] : null
		function onStateChanged() { if (root.nesting) { root.nesting = false; root.nested.objects = [] } }
	}
	readonly property string heldLink: linkHolder.objects.length ? PwLinkState.toString(linkHolder.objects[0].state) : "none"
	readonly property string nestState: nesting + " " + nested.objects.length
	function holdLink(on) { linkHolder.objects = on === "true" ? [Pipewire.links.values[0]] : [] }
	function nest() { nesting = true; nested.objects = [Pipewire.linkGroups.values[0], sink] }
	property var conn: Connections {
		target: Pipewire
		function onReadyChanged() { root.readyChanges++ }
		function onDefaultConfiguredAudioSinkChanged() { root.configuredSignals++ }
	}

	readonly property string ready: String(Pipewire.ready)
	readonly property string nodes: Pipewire.nodes.values.map(n => n.id + "=" + n.name).sort().join(" ")
	readonly property string links: Pipewire.links.values.map(l => l.id).sort().join(" ")
	readonly property string groups: Pipewire.linkGroups.values.map(ends).sort().join(" ")
	readonly property string groupState: Pipewire.linkGroups.values.map(g => PwLinkState.toString(g.state)).join(" ")
	readonly property string tracked: linkTracker.linkGroups.map(ends).sort().join(" ")
	readonly property string trackerNode: linkTracker.node ? linkTracker.node.name : "null"
	readonly property string held: String(tracker.objects.length)
	readonly property string defaultSink: Pipewire.defaultAudioSink ? Pipewire.defaultAudioSink.name : "null"
	readonly property string preferredSink: Pipewire.preferredDefaultAudioSink ? Pipewire.preferredDefaultAudioSink.name : "null"
	readonly property string sinkInfo: !sink ? "null" : [sink.description, sink.isSink, sink.isStream, PwNodeType.toString(sink.type)].join("|")
	readonly property string sinkReady: sink ? String(sink.ready) : "null"
	readonly property string mediaClass: sink ? String(sink.properties["media.class"]) : "null"
	readonly property string volumes: sink ? fmt(sink.audio.volumes) : "null"
	readonly property string volume: sink ? sink.audio.volume.toFixed(3) : "null"
	readonly property string muted: sink ? String(sink.audio.muted) : "null"
	readonly property string channels: sink ? sink.audio.channels.map(c => PwAudioChannel.toString(c)).join(",") : "null"
	readonly property string peaks: meter.peaks.map(p => p.toFixed(1)).join(",") + "/" + meter.peak.toFixed(1)
	readonly property string peakChannels: meter.channels.map(c => PwAudioChannel.toString(c)).join(",")

	readonly property string pinned: [pinnedObjects.objects.length, pinnedLinks.node ? pinnedLinks.node.name : "null",
		pinnedLinks.linkGroups.length, pinnedMeter.node ? pinnedMeter.node.name : "null"].join(" ")

	function pin() { pinnedObjects.objects = [sink, sink]; pinnedLinks.node = sink; pinnedMeter.node = sink }
	function fmt(list) { return list.map(v => v.toFixed(3)).join(",") }
	function ends(g) { return (g.source ? g.source.name : "?") + ">" + (g.target ? g.target.name : "?") }
	function setVolume(v) { sink.audio.volume = Number(v) }
	function setVolumes(v) { sink.audio.volumes = JSON.parse(v) }
	function setMuted(v) { sink.audio.muted = v === "true" }
	function setPreferred(name) { Pipewire.preferredDefaultAudioSink = Pipewire.nodes.values.find(n => n.name === name) ?? null }
	function firstLink() { return String(Pipewire.links.values[0].id) }

	// What pw-dump says, in the format of the properties above.
	function truth(json, what, name) {
		const all = JSON.parse(json).filter(o => o.info)
		const nodes = all.filter(o => o.type === "PipeWire:Interface:Node"), links = all.filter(o => o.type === "PipeWire:Interface:Link")
		const named = id => nodes.find(n => n.id === id).info.props["node.name"]
		const node = nodes.find(n => n.info.props["node.name"] === name)
		switch (what) {
		case "nodes": return nodes.map(n => n.id + "=" + n.info.props["node.name"]).sort().join(" ")
		case "links": return links.map(l => l.id).sort().join(" ")
		case "groups": return [...new Set(links.map(l => named(l.info["output-node-id"]) + ">" + named(l.info["input-node-id"])))].sort().join(" ")
		case "linkState": return links.map(l => l.info.state).join(" ")
		case "meterId": return String(nodes.find(n => n.info.props["media.name"] === "Peak detect")?.id ?? "none")
		case "meterName": return String(nodes.find(n => n.info.props["media.name"] === "Peak detect")?.info.props["node.name"])
		case "id": return node ? String(node.id) : "none"
		case "linear": return node.info.params.Props[0].channelVolumes.map(v => v.toFixed(4)).join(",")
		case "mute": return String(node.info.params.Props[0].mute)
		}
	}
}
