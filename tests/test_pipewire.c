// Pipewire module against a private daemon. pw-dump and pw-metadata tell what the server really holds.
// There is no session manager: the test creates the links and the default device metadata itself.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "host.h"
#pragma GCC diagnostic pop
#include <ftw.h>
#include <math.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>

__attribute__((weak)) void item_set_visual_parent(void* a, void* b) {}

static char dir[64], sock[96];
static pid_t daemon_pid, player_pid;
static int fails, checks;
static QObj* root;

static int rm_entry(const char* p, const struct stat* st, int type, struct FTW* f) { return remove(p); }
static void cleanup(void) {
	if (player_pid > 0) kill(player_pid, SIGKILL);
	if (daemon_pid > 0) kill(daemon_pid, SIGKILL);
	if (*dir) nftw(dir, rm_entry, 8, FTW_DEPTH | FTW_PHYS);
}
static void die(const char* s) { fprintf(stderr, "test_pipewire: %s\n", s), exit(1); }
static void check(bool ok, const char* what, const char* got, const char* want) {
	checks++;
	if (ok) return;
	fails++;
	fprintf(stderr, "FAIL %s: got \"%s\", expected \"%s\"\n", what, got, want);
}

// ---- Processes ------------------------------------------------------------
static void exited(void* ud, int status) { *(int*) ud = status; }
static void daemon_exited(void* ud, int status) { daemon_pid = 0; }
static void player_exited(void* ud, int status) { player_pid = 0; }

#define TOOL(...) tool((const char* const[]) {__VA_ARGS__, NULL})
static char* tool(const char* const* argv) { // runs to completion while our own loop goes on; returns its output
	int out, status = -1;
	setenv("PIPEWIRE_DEBUG", "0", 1);
	pid_t p = spawn(&(SpawnOpts) {.argv = argv, .out = &out});
	unsetenv("PIPEWIRE_DEBUG");
	if (p < 0) die(argv[0]);
	loop_watch_child(p, exited, &status);
	set_nonblock(out);
	Vec(char) text = {0};
	double end = now_ms() + 10000;
	for (bool eof = false; !eof || status == -1;) {
		char buf[4096];
		ssize_t n = eof ? -1 : read(out, buf, sizeof buf);
		for (ssize_t i = 0; i < n; i++) vec_push(&text, buf[i]);
		if (n == 0) eof = true;
		if (n <= 0) loop_iterate(5);
		if (now_ms() > end) kill(p, SIGKILL), die("a PipeWire tool hangs");
	}
	close(out);
	vec_push(&text, 0);
	if (status) fails++, fprintf(stderr, "FAIL %s %s: exit status %d: %s\n", argv[0], argv[1] ? argv[1] : "", status, text.d);
	return text.d;
}
static void do_tool(char* out) { free(out); }

// ---- QML ------------------------------------------------------------------
static char* prop(const char* name) {
	JSValue v = obj_get(root, name);
	char* s = js_cstr(v);
	JS_FreeValue(js, v);
	return s;
}
static char* call3(const char* fn, const char* a, const char* b, const char* c) {
	JSValue f = obj_get(root, fn), self = obj_js(root), args[] = {js_str(a), js_str(b), js_str(c)};
	JSValue r = js_callv(f, self, 3, args);
	char* s = js_cstr(r);
	for (int i = 0; i < 3; i++) JS_FreeValue(js, args[i]);
	JS_FreeValue(js, r);
	JS_FreeValue(js, self);
	JS_FreeValue(js, f);
	return s;
}
static void call(const char* fn, const char* a) { free(call3(fn, a, "", "")); }
static void expect_in(double ms, const char* name, const char* want) { // waits for the property
	double end = now_ms() + ms;
	char* s = prop(name);
	while (strcmp(s, want) && now_ms() < end) {
		loop_iterate(10);
		free(s);
		s = prop(name);
	}
	check(!strcmp(s, want), name, s, want);
	free(s);
}
static void expect(const char* name, const char* want) { expect_in(5000, name, want); }
static char* truth(const char* what, const char* node) {
	char *d = TOOL("pw-dump", "--no-colors"), *s = call3("truth", d, what, node);
	free(d);
	return s;
}
static void expect_truth(const char* what, const char* node, const char* want) {
	double end = now_ms() + 5000;
	char* s = truth(what, node);
	while (strcmp(s, want) && now_ms() < end) {
		free(s);
		host_run(50);
		s = truth(what, node);
	}
	check(!strcmp(s, want), what, s, want);
	free(s);
}
static void same_as_server(const char* name) { // the property of that name and the server's state
	char* s = truth(name, "");
	expect(name, s);
	free(s);
}
static void set_flag(const char* name, bool on) { obj_set(root, name, JS_NewBool(js, on)); }

// ---- Private daemon -------------------------------------------------------
#define SPA_LIBS "context.spa-libs = { audio.convert.* = audioconvert/libspa-audioconvert\n" \
	" audio.adapt = audioconvert/libspa-audioconvert support.* = support/libspa-support }\n"
static void put_file(const char* name, const char* text) {
	char p[128];
	snprintf(p, sizeof p, "%s/%s", dir, name);
	if (write_file(p, text, strlen(text), false)) die("cannot write a configuration file");
}
static void environment(void) {
	if (!access("/run/pipewire/pipewire-0", F_OK)) die("a system-wide PipeWire socket exists");
	strcpy(dir, "/tmp/qspipewireXXXXXX");
	if (!mkdtemp(dir)) *dir = 0, die("mkdtemp failed");
	atexit(cleanup);
	snprintf(sock, sizeof sock, "%s/pipewire-0", dir);
	static const char* const drop[] = {"PIPEWIRE_REMOTE", "PIPEWIRE_CORE", "PIPEWIRE_PROPS", "PIPEWIRE_CONFIG_NAME",
	    "PIPEWIRE_CONFIG_PREFIX", "PIPEWIRE_NODE", "PIPEWIRE_LATENCY"};
	static const char* const here[] = {"XDG_RUNTIME_DIR", "PIPEWIRE_RUNTIME_DIR", "PIPEWIRE_CONFIG_DIR", "HOME", "XDG_CONFIG_HOME",
	    "XDG_STATE_HOME"};
	for (int i = 0; i < LEN(drop); i++) unsetenv(drop[i]);
	for (int i = 0; i < LEN(here); i++) setenv(here[i], dir, 1);
	char none[96];
	snprintf(none, sizeof none, "unix:path=%s/none", dir);
	setenv("DBUS_SESSION_BUS_ADDRESS", none, 1);
	setenv("DBUS_SYSTEM_BUS_ADDRESS", none, 1);
	put_file("pipewire.conf", "context.properties = { core.daemon = true core.name = pipewire-0 support.dbus = false }\n" SPA_LIBS
	    "context.modules = [ { name = libpipewire-module-protocol-native } { name = libpipewire-module-metadata }\n"
	    " { name = libpipewire-module-spa-node-factory } { name = libpipewire-module-client-node } { name = libpipewire-module-access }\n"
	    " { name = libpipewire-module-adapter } { name = libpipewire-module-link-factory } ]\n"
	    "context.objects = [ { factory = metadata args = { metadata.name = default } }\n"
	    " { factory = spa-node-factory args = { factory.name = support.node.driver node.name = Dummy-Driver priority.driver = 20000 } } ]\n");
	put_file("client.conf", "context.properties = { support.dbus = false }\n" SPA_LIBS
	    "context.modules = [ { name = libpipewire-module-protocol-native } { name = libpipewire-module-client-node }\n"
	    " { name = libpipewire-module-adapter } { name = libpipewire-module-metadata } ]\n"
	    "stream.properties = { adapter.auto-port-config = { mode = dsp } }\n");
}
static void daemon_start(void) {
	const char* const argv[] = {"setpriv", "--pdeathsig", "KILL", "/usr/bin/pipewire", NULL}; // same pid after exec
	daemon_pid = spawn(&(SpawnOpts) {.argv = argv});
	if (daemon_pid < 0) daemon_pid = 0, die("cannot start pipewire");
	loop_watch_child(daemon_pid, daemon_exited, NULL);
}
static void daemon_stop(int sig) {
	kill(daemon_pid, sig);
	for (double end = now_ms() + 5000; daemon_pid && now_ms() < end;) loop_iterate(10);
	if (daemon_pid) die("the daemon does not exit");
}
static void add_sink(const char* name) {
	char p[512];
	snprintf(p, sizeof p, "{ factory.name = support.null-audio-sink node.name = %s node.description = \"Test %s\" media.class = Audio/Sink "
	    "audio.position = [ FL FR ] monitor.channel-volumes = true object.linger = true "
	    "adapter.auto-port-config = { mode = dsp monitor = true position = preserve } }", name, name);
	do_tool(TOOL("pw-cli", "create-node", "adapter", p));
}
static void destroy(const char* id) { do_tool(TOOL("pw-cli", "destroy", id)); }
static void destroy_node(const char* name) {
	char* id = truth("id", name);
	destroy(id);
	free(id);
}
static void server_default(const char* key, const char* name) {
	char v[96];
	snprintf(v, sizeof v, "{\"name\":\"%s\"}", name);
	do_tool(TOOL("pw-metadata", "0", key, v, "Spa:String:JSON"));
}
static void only_private_peer(void) { // every PipeWire connection of this process ends at our daemon
	int found = 0;
	for (int fd = 0; fd < 1024; fd++) {
		struct sockaddr_un a = {0};
		struct ucred c;
		socklen_t n = sizeof a - 1, m = sizeof c;
		if (getpeername(fd, (struct sockaddr*) &a, &n) || a.sun_family != AF_UNIX || !strstr(a.sun_path, "pipewire")) continue;
		found++;
		if (strcmp(a.sun_path, sock) || getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &c, &m) || c.pid != daemon_pid) die("connected to a foreign daemon");
	}
	if (!found) die("not connected to the private daemon");
	checks++;
}

// ---- Tests ----------------------------------------------------------------
static void test_registry(void) {
	expect("ready", "true");
	only_private_peer();
	expect("readyChanges", "1");
	expect("sinkInfo", "null");
	add_sink("sink-a");
	add_sink("sink-b");
	expect("sinkInfo", "Test sink-a|true|false|AudioSink");
	same_as_server("nodes");
	expect("links", "");
	expect("sinkReady", "false"); // nothing holds it yet
}
static void test_defaults(void) {
	expect("defaultSink", "null");
	server_default("default.audio.sink", "sink-a");
	expect("defaultSink", "sink-a");
	server_default("default.audio.sink", "sink-b");
	expect("defaultSink", "sink-b");
	server_default("default.audio.sink", "not there");
	expect("defaultSink", "null");
	server_default("default.audio.sink", "sink-a");
	expect("defaultSink", "sink-a");

	expect("preferredSink", "null");
	call("setPreferred", "sink-b");
	expect("preferredSink", "sink-b");
	expect("configuredSignals", "1");
	char* m = TOOL("pw-metadata", "0", "default.configured.audio.sink");
	check(strstr(m, "value:'{\"name\":\"sink-b\"}' type:'Spa:String:JSON'") != NULL, "preferred sink in the metadata", m, "sink-b");
	free(m);
	call("setPreferred", "");
	expect("preferredSink", "null");
	m = TOOL("pw-metadata", "0", "default.configured.audio.sink");
	check(!strstr(m, "sink-b"), "preferred sink removed from the metadata", m, "");
	free(m);
	expect("defaultSink", "sink-a"); // independent of the preference
}
static void test_volume(void) {
	set_flag("holdSink", true);
	expect("sinkReady", "true");
	expect("mediaClass", "Audio/Sink");
	expect("channels", "Front Left,Front Right");
	expect("volumes", "1.000,1.000");
	expect("muted", "false");
	call("setVolume", "0.5");
	expect("volume", "0.500");
	expect_truth("linear", "sink-a", "0.1250,0.1250");
	call("setVolumes", "[0.5, 0.25]");
	expect_truth("linear", "sink-a", "0.1250,0.0156");
	expect("volume", "0.375");
	call("setVolume", "0.75"); // keeps the balance
	expect_truth("linear", "sink-a", "1.0000,0.1250");
	expect("volumes", "1.000,0.500");
	call("setMuted", "true");
	expect_truth("mute", "sink-a", "true");
	expect_truth("linear", "sink-a", "1.0000,0.1250");

	char* id = truth("id", "sink-a");
	do_tool(TOOL("pw-cli", "set-param", id, "Props", "{ mute = false, channelVolumes = [ 0.008, 0.125 ] }"));
	free(id);
	expect("volumes", "0.200,0.500");
	expect("volume", "0.350");
	expect("muted", "false");
	set_flag("holdSink", false);
	host_run(100);
	expect("sinkReady", "false");
	expect("volumes", "");
	set_flag("holdSink", true);
	expect("volumes", "0.200,0.500");
}
static void play(void) { // a square wave, 0.5 on the left and 0.125 on the right
	enum { RATE = 48000, N = RATE * 60 };
	char p[96];
	snprintf(p, sizeof p, "%s/tone.wav", dir);
	uint32_t data = N * 4, h[11] = {0x46464952, data + 36, 0x45564157, 0x20746d66, 16, 1 | 2 << 16, RATE, RATE * 4, 4 | 16 << 16, 0x61746164, data};
	int16_t* s = xcalloc(N + 11, 4);
	memcpy(s, h, sizeof h);
	for (int i = 0; i < N; i++) {
		int sign = i / 50 % 2 ? 1 : -1;
		s[22 + i * 2] = (int16_t) (16384 * sign);
		s[23 + i * 2] = (int16_t) (4096 * sign);
	}
	if (write_file(p, s, data + sizeof h, false)) die("cannot write the tone");
	free(s);
	const char* const argv[] = {"setpriv", "--pdeathsig", "KILL", "pw-play", "--target", "0", "-P", "{ node.name = player }", p, NULL};
	player_pid = spawn(&(SpawnOpts) {.argv = argv});
	if (player_pid < 0) player_pid = 0, die("cannot start pw-play");
	loop_watch_child(player_pid, player_exited, NULL);
}
static void wait_port(const char* flag, const char* port) {
	for (double end = now_ms() + 5000;; host_run(50)) {
		char* s = TOOL("pw-link", flag);
		bool there = strstr(s, port);
		free(s);
		if (there) return;
		if (now_ms() > end) {
			check(false, "port", "missing", port);
			return;
		}
	}
}
static void test_links(void) {
	obj_set(root, "sinkName", js_str("sink-b"));
	expect("trackerNode", "sink-b");
	expect("tracked", "");
	do_tool(TOOL("pw-link", "sink-a:monitor_FL", "sink-b:playback_FL"));
	expect("groupState", "unlinked"); // not held
	set_flag("holdSink", false);
	expect("sinkReady", "false");
	call("holdLink", "true");
	char* st = prop("heldLink");
	for (double end = now_ms() + 5000; !strcmp(st, "unlinked") && now_ms() < end; st = prop("heldLink")) free(st), host_run(10);
	check(strcmp(st, "unlinked"), "heldLink", st, "a state");
	free(st);
	call("nest", "");
	expect("nestState", "false 0");
	host_run(200);
	expect("sinkReady", "false"); // nobody holds it: an unbalanced count would keep it bound
	call("holdLink", "false"), set_flag("holdSink", true);
	set_flag("holdGroups", true);
	do_tool(TOOL("pw-link", "sink-a:monitor_FR", "sink-b:playback_FR"));
	same_as_server("links");
	expect("groups", "sink-a>sink-b");
	expect("tracked", "sink-a>sink-b");
	host_run(200);
	char *s = truth("linkState", ""), *mine = prop("groupState");
	check(strcmp(mine, "unlinked") && !strncmp(s, mine, strlen(mine)), "group state", mine, s);
	free(s);
	free(mine);

	// The group's own link goes; the other one has to take over.
	char* first = call3("firstLink", "", "", "");
	destroy(first);
	free(first);
	host_run(200);
	same_as_server("links");
	expect("groups", "sink-a>sink-b");
	expect("tracked", "sink-a>sink-b");
	s = truth("linkState", "");
	expect("groupState", s);
	check(strcmp(s, "unlinked") && *s, "state of the remaining link", s, "a live state");
	free(s);
	play();
	wait_port("-o", "player:output_FR");
	do_tool(TOOL("pw-link", "player:output_FL", "sink-a:playback_FL"));
	do_tool(TOOL("pw-link", "player:output_FR", "sink-a:playback_FR"));
	expect("groupState", "active active"); // follows the remaining link and the player's
	expect("groups", "player>sink-a sink-a>sink-b");
	same_as_server("links");
	expect("tracked", "sink-a>sink-b");
	first = call3("firstLink", "", "", "");
	destroy(first);
	free(first);
	expect("groups", "player>sink-a");
	expect("tracked", "");
	expect("groupState", "active");
	obj_set(root, "sinkName", js_str("sink-a"));
	expect("tracked", "player>sink-a");
}
static void meter_connect(void) { // what a session manager does with a capture stream
	double end = now_ms() + 5000;
	char *id = truth("meterId", ""), port[2][96];
	for (; !strcmp(id, "none") && now_ms() < end; id = truth("meterId", "")) free(id), host_run(50);
	char* name = truth("meterName", "");
	do_tool(TOOL("pw-cli", "set-param", id, "PortConfig", "{ direction = Input, mode = dsp, format = { mediaType = audio, "
	    "mediaSubtype = raw, format = F32P, rate = 48000, channels = 2, position = [ FL, FR ] } }"));
	for (int i = 0; i < 2; i++) snprintf(port[i], sizeof port[i], "%s:input_F%c", name, "LR"[i]);
	wait_port("-i", port[1]);
	do_tool(TOOL("pw-link", "sink-a:monitor_FL", port[0]));
	do_tool(TOOL("pw-link", "sink-a:monitor_FR", port[1]));
	free(id);
	free(name);
}
static void test_peaks(void) { // volumes are 0.2 and 0.5: peaks must not depend on them
	expect("volumes", "0.200,0.500");
	expect("peaks", "/0.0");
	set_flag("metering", true);
	meter_connect();
	expect("peakChannels", "Front Left,Front Right");
	expect("peaks", "0.8,0.5/0.8"); // cube roots of 0.5 and 0.125
	same_as_server("groups");
	expect("tracked", "player>sink-a"); // not the meter's own link
	set_flag("meterOn", false);
	expect("peaks", "/0.0");
	expect("peakChannels", "");
	expect("groups", "player>sink-a");
	expect_truth("meterId", "", "none");
	set_flag("meterOn", true);
	meter_connect();
	expect("peaks", "0.8,0.5/0.8");
}
static void test_removal(void) { // held, metered, link-tracked and the default sink, all at once
	expect("held", "1");
	expect("defaultSink", "sink-a");
	call("pin", "");
	expect("pinned", "2 sink-a 1 sink-a");
	destroy_node("sink-a");
	expect("pinned", "0 null 0 null");
	expect("sinkInfo", "null");
	expect("held", "0");
	expect("trackerNode", "null");
	expect("tracked", "");
	expect("peaks", "/0.0");
	expect_truth("meterId", "", "none");
	expect("defaultSink", "null");
	expect("links", "");
	expect("groups", "");
	same_as_server("nodes");
	add_sink("sink-a");
	expect("defaultSink", "sink-a"); // the metadata still names it
	expect("sinkReady", "true");
	expect("volumes", "1.000,1.000");
}
static void test_restart(int sig) { // SIGKILL leaves the socket behind, SIGTERM removes it
	do_tool(TOOL("pw-link", "sink-a:monitor_FL", "sink-b:playback_FL"));
	expect("groups", "sink-a>sink-b");
	expect("sinkReady", "true");
	call("pin", "");
	obj_set(root, "readyChanges", JS_NewInt32(js, 0));
	daemon_stop(sig);
	expect("ready", "false");
	expect("nodes", "");
	expect("links", "");
	expect("groups", "");
	expect("held", "0");
	expect("pinned", "0 null 0 null");
	expect("defaultSink", "null");
	check(!access(sock, F_OK) == (sig == SIGKILL), "socket left behind", sig == SIGKILL ? "no" : "yes", sig == SIGKILL ? "yes" : "no");
	host_run(1500); // past the first retry
	expect("ready", "false");
	daemon_start();
	expect_in(10000, "ready", "true");
	only_private_peer();
	expect("readyChanges", "2");
	expect("defaultSink", "null");
	add_sink("sink-a");
	add_sink("sink-b");
	server_default("default.audio.sink", "sink-a");
	expect("defaultSink", "sink-a");
	same_as_server("nodes");
	expect("volumes", "1.000,1.000");
	call("setVolume", "0.5");
	expect_truth("linear", "sink-a", "0.1250,0.1250");
}

int main(void) {
	environment();
	loop_init();
	daemon_start();
	for (double end = now_ms() + 5000; access(sock, F_OK) && now_ms() < end;) loop_iterate(10);
	if (!daemon_pid || access(sock, F_OK)) die("the private daemon did not start");
	engine_init();
	reg_qtcore();
	reg_pipewire();
	root = host_load("tests/qml/Pipewire.qml");
	static const struct { const char* name; void (*fn)(void); } tests[] = {{"registry", test_registry}, {"defaults", test_defaults},
	    {"volume", test_volume}, {"links", test_links}, {"peaks", test_peaks}, {"removal", test_removal}};
	for (int i = 0; i < LEN(tests); i++) {
		int before = fails;
		tests[i].fn();
		printf("%s %s\n", tests[i].name, fails == before ? "ok" : "FAILED");
	}
	static const int sigs[] = {SIGKILL, SIGTERM};
	for (int i = 0; i < LEN(sigs); i++) {
		int before = fails;
		test_restart(sigs[i]);
		printf("restart after %s %s\n", i ? "SIGTERM" : "SIGKILL", fails == before ? "ok" : "FAILED");
	}
	obj_destroy(root); // with the daemon alive and everything still held
	engine_shutdown();
	printf("%d checks, %d failed\n", checks, fails);
	return fails != 0;
}
