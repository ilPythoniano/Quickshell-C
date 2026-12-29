// Quickshell.I3 against a fake server ("fake") and a private headless sway ("sway").
#pragma GCC diagnostic ignored "-Wunused-function"
#include "host.h"
#include <errno.h>
#include <sys/socket.h>
#include <sys/un.h>

const char* __lsan_default_suppressions(void);
const char* __lsan_default_suppressions(void) { return "leak:loop_init\n"; } // kept only inside epoll
__attribute__((weak)) void item_set_visual_parent(void* a, void* b) {}
void reg_i3(void);

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) fails++, printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } while (0)
#define UNTIL(c) do { double t_ = now_ms(); while (!(c) && now_ms() - t_ < 4000) loop_iterate(5); CHECK(c); } while (0)

static QObj *root, *i3;
static char* logs;
static size_t nlogs;
static bool logged(const char* s) { return fflush(log_out), logs && strstr(logs, s); }
static void log_clear(void) { fflush(log_out), rewind(log_out), fputc(0, log_out), fflush(log_out), rewind(log_out); }

// "workspaces.values.0.name" below `o`, as text.
static const char* at(QObj* o, const char* path) {
	static char out[8][512];
	static int k;
	char p[256], *save;
	snprintf(p, sizeof p, "%s", path);
	JSValue v = obj_js(o);
	for (char* t = strtok_r(p, ".", &save); t; t = strtok_r(NULL, ".", &save)) {
		JSValue n = js_prop(v, t);
		JS_FreeValue(js, v);
		v = n;
	}
	char* s = JS_IsNull(v) ? xstrdup("null") : JS_IsUndefined(v) ? xstrdup("undefined") : js_cstr(v);
	JS_FreeValue(js, v);
	k = (k + 1) % 8;
	snprintf(out[k], sizeof out[k], "%s", s);
	free(s);
	return out[k];
}
#define IS(path, want) (!strcmp(at(i3, path), want))
#define ROOT(path, want) (!strcmp(at(root, path), want))
static char* call(QObj* o, const char* m, const char* arg) { // the result's name property, or its text
	JSValue self = obj_js(o), f = js_prop(self, m), a = arg ? js_str(arg) : JS_UNDEFINED;
	JSValue r = js_callv(f, self, arg ? 1 : 0, (JSValueConst*) &a), n = js_prop(r, "name");
	static char out[256];
	char* s = js_cstr(JS_IsUndefined(n) ? r : n);
	snprintf(out, sizeof out, "%s", s);
	free(s);
	JS_FreeValue(js, self), JS_FreeValue(js, f), JS_FreeValue(js, a), JS_FreeValue(js, r), JS_FreeValue(js, n);
	return out;
}
static QObj* obj_at(QObj* o, const char* prop) {
	JSValue v = obj_get(o, prop);
	QObj* r = js_obj(v);
	JS_FreeValue(js, v);
	return r;
}
static void load(const char* dir) {
	char* f = path_join(dir, "t.qml");
	const char* q = "import QtQml\nimport Quickshell.I3\nQtObject {\n"
		"	id: root\n	property var i3: I3\n	property var log: []\n	property int connects: 0\n	property var got: []\n"
		"	property string focus: I3.focusedWorkspace ? I3.focusedWorkspace.name : \"none\"\n	property bool die: false\n"
		"	property var half: 0\n"
		"	property var sub: I3IpcListener {\n		onIpcEvent: function(e) {\n			root.got.push(e.type + \"|\" + e.data)\n"
		"			if (root.die && e.type != \"subscribe\") subscriptions = []\n		}\n	}\n"
		"	property var con: Connections {\n		target: I3\n		function onConnected() { root.connects++ }\n"
		"		function onRawEvent(event) { root.log.push(event.type) }\n"
		"		function onFocusedWorkspaceChanged() { if (I3.focusedWorkspace && !I3.focusedWorkspace.focused) root.half++ }\n	}\n}\n";
	write_file(f, q, strlen(q), false);
	root = host_load(f);
	free(f);
	i3 = obj_at(root, "i3");
}
static void subscribe(const char* json) { obj_set(obj_at(root, "sub"), "subscriptions", js_json_parse(json, strlen(json))); }

// ---- Fake server ----------------------------------------------------------
typedef struct { int fd; FdSrc* src; Buf in; bool main; } Cli;
static Cli* main_cli; // the singleton's connection
static Cli* sub_cli;  // the listener's
static FdSrc* lsrc;
static int lfd, conns, asked_ws, asked_out;
static char last_cmd[1024], last_sub[1024];
static const char *ws_json, *out_json, *cmd_json = "[{\"success\":true}]";

static void raw(Cli* c, const void* p, size_t n) {
	for (size_t k = 0; k < n;) {
		ssize_t w = send(c->fd, (const char*) p + k, n - k, MSG_NOSIGNAL);
		if (w > 0) k += (size_t) w;
		else if (errno == EAGAIN) loop_iterate(5);
		else return;
	}
}
static void head(Cli* c, uint32_t type, uint32_t len) {
	char h[14] = "i3-ipc";
	memcpy(h + 6, &len, 4), memcpy(h + 10, &type, 4);
	raw(c, h, 14);
}
static void msg(Cli* c, uint32_t type, const char* s) { head(c, type, (uint32_t) strlen(s)), raw(c, s, strlen(s)); }
static void hang_up(Cli* c) {
	if (c == main_cli) main_cli = NULL;
	if (c == sub_cli) sub_cli = NULL;
	loop_del_fd(c->src), close(c->fd), buf_free(&c->in), free(c);
}
static void on_client(void* ud, int fd, uint32_t ev) {
	Cli* c = ud;
	char b[4096];
	ssize_t n = read(fd, b, sizeof b);
	if (n < 0 && errno == EAGAIN) return;
	if (n <= 0) return hang_up(c);
	buf_add(&c->in, b, (size_t) n);
	uint32_t h[2];
	while (c->in.n >= 14 && (memcpy(h, c->in.d + 6, 8), c->in.n >= 14 + h[0])) {
		CHECK(!memcmp(c->in.d, "i3-ipc", 6));
		char* body = xstrndup(c->in.d + 14, h[0]);
		memmove(c->in.d, c->in.d + 14 + h[0], c->in.n - 14 - h[0]);
		c->in.n -= 14 + h[0];
		if (h[1] == 2) {
			c->main = !strcmp(body, "[\"workspace\",\"output\"]") && !main_cli;
			if (c->main) main_cli = c;
			else sub_cli = c, snprintf(last_sub, sizeof last_sub, "%s", body);
		}
		if (h[1] == 1) asked_ws++;
		if (h[1] == 3) asked_out++;
		if (h[1] == 0) snprintf(last_cmd, sizeof last_cmd, "%s", body);
		free(body);
		msg(c, h[1], h[1] == 0 ? cmd_json : h[1] == 1 ? ws_json : h[1] == 3 ? out_json : "{\"success\":true}");
	}
}
static void on_accept(void* ud, int fd, uint32_t ev) {
	int s = accept4(fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
	if (s < 0) return;
	conns++;
	Cli* c = xcalloc(1, sizeof *c);
	c->fd = s, c->src = loop_add_fd(s, EPOLLIN, on_client, c);
}
static void listen_at(const char* path) {
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
	lfd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (bind(lfd, (struct sockaddr*) &a, sizeof a) || listen(lfd, 8)) perror("listen"), exit(2);
	lsrc = loop_add_fd(lfd, EPOLLIN, on_accept, NULL);
}
#define WS(id, num, name, out, more) "{\"id\":" #id ",\"num\":" #num ",\"name\":\"" name "\",\"output\":\"" out "\"" more "}"
#define OUT(id, name, x, ws) "{\"id\":" #id ",\"name\":\"" name "\",\"power\":true,\"scale\":1.5,\"current_workspace\":" ws \
	",\"rect\":{\"x\":" #x ",\"y\":7,\"width\":1280,\"height\":720}}"
#define WSEV(change, old, cur) msg(main_cli, 0x80000000u, "{\"change\":\"" change "\",\"old\":" old ",\"current\":" cur "}")

static void malformed(Cli** who, const char* seen) { // cases that must reconnect
	int n = conns;
	log_clear();
	raw(*who, "GET / HTTP/1.1\r\n\r\n", 18);
	UNTIL(conns == n + 1 && *who);
	CHECK(logged("No magic sequence"));
	UNTIL(!strcmp(seen, "") || ROOT("connects", seen));
	log_clear();
	head(*who, 0x80000000u, 0xFFFFFFF0u); // oversized length
	UNTIL(conns == n + 2 && *who);
	CHECK(logged("too long"));
}
static void fake(const char* dir) {
	char* sock = path_join(dir, "fake.sock");
	listen_at(sock);
	unsetenv("SWAYSOCK");
	setenv("I3SOCK", sock, 1);
	ws_json = "[" WS(11, 3, "3", "A", ",\"focused\":true") "," WS(10, 1, "1", "A", "") "," WS(12, -1, "web", "B", ",\"urgent\":true") "]";
	out_json = "[" OUT(1, "A", 0, "\"3\"") "," OUT(2, "B", 1280, "\"web\"") "]";
	load(dir);
	CHECK(ROOT("connects", "0"));
	UNTIL(ROOT("connects", "1") && IS("monitors.values.length", "2") && IS("focusedWorkspace.name", "3"));
	CHECK(IS("socketPath", sock) && ROOT("half", "0") && ROOT("focus", "3"));
	CHECK(ROOT("log.0", "subscribe") && ROOT("log.1", "get_workspaces") && ROOT("log.2", "get_outputs"));
	CHECK(IS("workspaces.values.0.name", "web") && IS("workspaces.values.1.name", "1") && IS("workspaces.values.2.name", "3"));
	CHECK(IS("workspaces.values.2.id", "11") && IS("workspaces.values.2.number", "3") && IS("workspaces.values.2.num", "3"));
	CHECK(IS("workspaces.values.2.active", "true") && IS("workspaces.values.2.focused", "true") && IS("workspaces.values.0.active", "true"));
	CHECK(IS("workspaces.values.0.focused", "false") && IS("workspaces.values.0.urgent", "true") && IS("workspaces.values.0.monitor.name", "B"));
	CHECK(IS("workspaces.values.1.active", "false") && IS("workspaces.values.2.lastIpcObject.output", "A"));
	CHECK(IS("focusedMonitor.name", "A") && IS("focusedMonitor.id", "1") && IS("focusedMonitor.power", "true") && IS("focusedMonitor.scale", "1.5"));
	CHECK(IS("monitors.values.1.x", "1280") && IS("monitors.values.1.y", "7") && IS("monitors.values.1.width", "1280") && IS("monitors.values.1.height", "720"));
	CHECK(IS("monitors.values.1.focused", "false") && IS("focusedMonitor.focused", "true") && IS("focusedMonitor.focusedWorkspace.name", "3"));
	CHECK(IS("focusedMonitor.activeWorkspace.name", "3") && IS("focusedMonitor.lastIpcObject.rect.width", "1280"));
	CHECK(!strcmp(call(i3, "findWorkspaceByName", "web"), "web") && !strcmp(call(i3, "findWorkspaceByName", "nope"), "null"));
	CHECK(!strcmp(call(i3, "findMonitorByName", "B"), "B") && !strcmp(call(i3, "findMonitorByName", "C"), "null"));
	JSValue scr = JS_NewObject(js), self = obj_js(i3), f = js_prop(self, "monitorFor");
	CHECK(JS_IsNull(js_callv(f, self, 1, (JSValueConst*) &scr)));
	JS_FreeValue(js, scr), JS_FreeValue(js, f), JS_FreeValue(js, self);

	call(i3, "dispatch", "exec è");
	UNTIL(!strcmp(last_cmd, "exec è"));
	JSValue w = obj_js(i3), l = js_prop(w, "workspaces"), v = js_prop(l, "values"), w0 = js_at(v, 1);
	call(js_obj(w0), "activate", NULL);
	JS_FreeValue(js, w), JS_FreeValue(js, l), JS_FreeValue(js, v), JS_FreeValue(js, w0);
	UNTIL(!strcmp(last_cmd, "workspace number 1"));
	cmd_json = "[{\"success\":false,\"error\":\"bad thing\"},5]";
	call(i3, "dispatch", "x");
	UNTIL(logged("bad thing"));

	WSEV("init", "null", WS(13, 2, "2", "B", ""));
	UNTIL(IS("workspaces.values.2.name", "2"));
	WSEV("focus", WS(11, 3, "3", "A", ",\"urgent\":true"), WS(13, 2, "2", "B", ""));
	UNTIL(ROOT("focus", "2"));
	CHECK(IS("focusedMonitor.name", "B") && IS("workspaces.values.3.urgent", "true") && IS("workspaces.values.3.active", "true") && ROOT("half", "0"));
	WSEV("focus", "null", WS(20, 9, "9", "B", "")); // focused without an init
	UNTIL(ROOT("focus", "9"));
	CHECK(IS("workspaces.values.length", "5"));
	WSEV("empty", "null", WS(20, 9, "9", "B", ""));
	UNTIL(ROOT("focus", "none") && IS("workspaces.values.length", "4"));
	WSEV("rename", "null", WS(13, 7, "7:x", "B", ""));
	UNTIL(IS("workspaces.values.3.name", "7:x"));
	WSEV("move", "null", WS(13, 7, "7:x", "A", ""));
	UNTIL(IS("workspaces.values.3.monitor.name", "A"));
	WSEV("urgent", "null", WS(13, 7, "7:x", "A", ",\"urgent\":true"));
	UNTIL(IS("workspaces.values.3.urgent", "true"));
	int n = asked_ws;
	msg(main_cli, 0x80000000u, "{\"change\":\"reload\"}");
	UNTIL(asked_ws == n + 1 && IS("workspaces.values.length", "3") && ROOT("focus", "3"));
	CHECK(IS("focusedMonitor.name", "A"));
	n = asked_out;
	out_json = "[" OUT(1, "A", 0, "\"1\"") "]";
	msg(main_cli, 0x80000001u, "{\"change\":\"unspecified\"}");
	UNTIL(asked_out == n + 1 && IS("monitors.values.length", "1"));
	CHECK(IS("workspaces.values.0.monitor", "null") && IS("monitors.values.0.activeWorkspace.name", "1"));
	msg(main_cli, 1, "[" WS(94271844224352, 4, "4", "A", ",\"focused\":true") "]"); // i3 uses pointers as ids
	UNTIL(IS("workspaces.values.length", "1") && IS("workspaces.values.0.name", "4"));
	WSEV("rename", "null", WS(94271844224352, 5, "5", "A", ""));
	UNTIL(IS("workspaces.values.0.name", "5"));

	// Bad messages with sound framing are skipped, and the state survives.
	log_clear();
	n = conns;
	msg(main_cli, 1, "{}"), msg(main_cli, 3, "{\"a\":1}"), msg(main_cli, 1, "[{\"id\":1"), msg(main_cli, 3, ""), msg(main_cli, 0, "7");
	msg(main_cli, 77, "{}"), msg(main_cli, 0x80000099u, "{}"), msg(main_cli, 4, "{}");
	msg(main_cli, 0x80000000u, "[]"), msg(main_cli, 0x80000000u, "{\"change\":5,\"current\":[]}"), WSEV("init", "3", "null"), WSEV("focus", "[]", "\"a\"");
	WSEV("move", "null", WS(77, 7, "ghost", "A", "")), WSEV("empty", "null", WS(77, 7, "ghost", "A", ""));
	raw(main_cli, "i3-ipc\2\0\0\0\1\0\0\0[\0", 16);
	msg(main_cli, 1, "[3,null,\"x\",{},{\"name\":\"5\",\"num\":1e300,\"id\":\"q\",\"output\":\"A\"}]");
	UNTIL(IS("workspaces.values.0.number", "0"));
	CHECK(IS("workspaces.values.length", "1") && IS("monitors.values.length", "1") && conns == n);
	CHECK(logged("Invalid JSON") && logged("Unexpected I3 reply to get_workspaces") && logged("Received unknown event") && logged("doesn't exist"));
	Buf deep = {0};
	for (int i = 0; i < 200000; i++) buf_putc(&deep, '[');
	msg(main_cli, 1, deep.d);
	buf_free(&deep);
	// A header split across writes, and two messages in one.
	const char* two = "i3-ipc\2\0\0\0\2\0\0\0{}i3-ipc\2\0\0\0\2\0\0\0{}";
	obj_set(root, "log", js_array());
	raw(main_cli, two, 9), host_run(30);
	CHECK(ROOT("log.length", "0"));
	raw(main_cli, two + 9, 4), host_run(30), raw(main_cli, two + 13, 19);
	UNTIL(ROOT("log.length", "2"));

	out_json = "[" OUT(1, "A", 0, "\"3\"") "]";
	malformed(&main_cli, "2");
	UNTIL(ROOT("focus", "3") && ROOT("connects", "3"));

	// Listeners.
	subscribe("[\"window\",\"input\"]");
	UNTIL(sub_cli && !strcmp(last_sub, "[\"window\",\"input\"]"));
	msg(sub_cli, 0x80000003u, "{\"change\":\"new\"}"), msg(sub_cli, 0x80000015u, "{\"change\":\"é\"}"), msg(sub_cli, 0x80000014u, "{}"), msg(sub_cli, 0x80000009u, "{}");
	UNTIL(ROOT("got.length", "5"));
	CHECK(ROOT("got.0", "subscribe|{\"success\":true}") && ROOT("got.1", "window|{\"change\":\"new\"}") && ROOT("got.2", "input|{\"change\":\"é\"}"));
	CHECK(ROOT("got.3", "bar_state_update|{}") && ROOT("got.4", "unknown|{}"));
	n = conns;
	subscribe("[\"window\",\"input\"]"), host_run(50);
	CHECK(conns == n); // unchanged
	malformed(&sub_cli, "");
	Cli* old = sub_cli;
	subscribe("\"tick\"");
	UNTIL(sub_cli && sub_cli != old && !strcmp(last_sub, "[\"tick\"]"));
	obj_set(root, "die", JS_TRUE); // the handler closes the connection between two messages
	obj_set(root, "got", js_array());
	host_run(30);
	obj_set(root, "got", js_array());
	const char* pair = "i3-ipc\2\0\0\0\7\0\0\200{}i3-ipc\2\0\0\0\7\0\0\200{}";
	raw(sub_cli, pair, 32);
	UNTIL(!sub_cli);
	CHECK(ROOT("got.length", "1") && ROOT("sub.subscriptions.length", "0"));
	obj_set(root, "die", JS_FALSE);
	subscribe("[\"tick\"]");
	UNTIL(sub_cli);
	log_clear();
	raw(sub_cli, "i3-i", 4), hang_up(sub_cli); // truncated header
	UNTIL(logged("disconnected"));
	subscribe("[\"mode\"]");
	UNTIL(sub_cli);

	// The peer stops reading: nothing blocks and the queue is bounded.
	char* big = xmalloc((3 << 20) + 1);
	memset(big, 'a', 3 << 20), big[3 << 20] = 0;
	log_clear();
	double t0 = now_ms();
	for (int i = 0; i < 12; i++) call(i3, "dispatch", big);
	CHECK(now_ms() - t0 < 3000 && logged("not reading"));
	free(big);
	cmd_json = "[]", last_cmd[0] = 0;
	n = asked_ws;
	for (double t = now_ms(); asked_ws == n && now_ms() - t < 20000; host_run(50)) call(i3, "refreshWorkspaces", NULL); // refused until it drains
	CHECK(asked_ws > n);

	// Closing mid-message ends the connection for good, like the original. The state stays readable.
	n = conns;
	log_clear();
	CHECK(main_cli);
	if (main_cli) head(main_cli, 1, 500), raw(main_cli, "[{\"name\"", 8), hang_up(main_cli);
	UNTIL(logged("disconnected"));
	host_run(200);
	CHECK(conns == n && ROOT("focus", "3") && IS("workspaces.values.length", "3"));
	call(i3, "dispatch", "x"), call(i3, "refreshMonitors", NULL);
	CHECK(logged("not open"));
	if (sub_cli) hang_up(sub_cli);
	loop_del_fd(lsrc), close(lfd);
	free(sock);
}

// ---- Real compositor ------------------------------------------------------
static int count(const char* model) { return atoi(at(i3, model)); }
static void real(const char* dir, const char* sock) {
	unsetenv("I3SOCK");
	setenv("SWAYSOCK", sock, 1);
	load(dir);
	UNTIL(ROOT("connects", "1") && ROOT("focus", "1"));
	CHECK(IS("socketPath", sock) && IS("monitors.values.length", "1") && IS("focusedMonitor.name", "HEADLESS-1"));
	CHECK(IS("focusedMonitor.width", "1280") && IS("focusedMonitor.height", "720") && IS("focusedMonitor.scale", "1") && IS("focusedMonitor.power", "true"));
	CHECK(IS("focusedWorkspace.focused", "true") && IS("focusedWorkspace.active", "true") && IS("focusedWorkspace.monitor.name", "HEADLESS-1"));
	call(i3, "dispatch", "workspace 3:web");
	UNTIL(ROOT("focus", "3:web") && IS("workspaces.values.length", "1")); // the empty one is gone
	CHECK(IS("focusedWorkspace.number", "3"));
	call(i3, "dispatch", "rename workspace to 5:mail");
	UNTIL(ROOT("focus", "5:mail") && IS("focusedWorkspace.number", "5"));
	call(i3, "dispatch", "create_output");
	UNTIL(IS("monitors.values.length", "2") && IS("workspaces.values.length", "2"));
	CHECK(IS("monitors.values.1.name", "HEADLESS-2") && IS("focusedMonitor.name", "HEADLESS-1"));
	call(i3, "dispatch", "focus output HEADLESS-2");
	UNTIL(IS("focusedMonitor.name", "HEADLESS-2") && ROOT("focus", "1"));
	CHECK(IS("monitors.values.0.activeWorkspace.name", "5:mail") && IS("monitors.values.0.focused", "false"));
	QObj* mail = NULL;
	JSValue l = obj_get(i3, "workspaces"), v = js_prop(l, "values");
	for (int i = 0; i < js_len(v); i++) {
		JSValue e = js_at(v, i);
		if (!strcmp(at(js_obj(e), "name"), "5:mail")) mail = js_obj(e);
		JS_FreeValue(js, e);
	}
	JS_FreeValue(js, l), JS_FreeValue(js, v);
	CHECK(mail);
	if (mail) call(mail, "activate", NULL);
	UNTIL(IS("focusedMonitor.name", "HEADLESS-1") && ROOT("focus", "5:mail"));
	call(i3, "dispatch", "output HEADLESS-2 unplug");
	UNTIL(IS("monitors.values.length", "1"));
	subscribe("[\"tick\",\"workspace\"]");
	UNTIL(count("workspaces.values.length") >= 1 && atoi(at(root, "got.length")) >= 2);
	CHECK(ROOT("got.0", "subscribe|{\"success\": true}") && starts_with(at(root, "got.1"), "tick|"));
	call(i3, "dispatch", "workspace number 8");
	UNTIL(ROOT("focus", "8") && atoi(at(root, "got.length")) >= 4);
	log_clear();
	call(i3, "dispatch", "nonsense");
	UNTIL(logged("Error occurred while running command"));
	call(i3, "refreshWorkspaces", NULL), call(i3, "refreshMonitors", NULL), call(i3, "dispatch", "reload");
	host_run(500);
	CHECK(ROOT("focus", "8") && IS("monitors.values.length", "1") && ROOT("half", "0"));
}

int main(int argc, char** argv) {
	const char *priv = getenv("QS_PRIVATE_SWAY"), *rd = getenv("XDG_RUNTIME_DIR"), *s = getenv("SWAYSOCK");
	if (!priv || !*priv || !rd || strcmp(rd, priv) || !s || !starts_with(s, priv) || argc < 2) return fprintf(stderr, "needs a private compositor\n"), 2;
	setvbuf(stdout, NULL, _IOLBF, 0);
	char* sock = xstrdup(s);
	for (int i = 0; i < 4; i++) unsetenv((const char*[]) {"HYPRLAND_INSTANCE_SIGNATURE", "I3SOCK", "SWAYSOCK", "WAYLAND_DISPLAY"}[i]);
	log_out = open_memstream(&logs, &nlogs);
	loop_init(), engine_init(), reg_qtcore(), reg_i3();
	if (!strcmp(argv[1], "fake")) fake(rd);
	else real(rd, sock);
	free(sock);
	obj_destroy(root);
	host_run(20);
	engine_shutdown();
	fclose(log_out), log_out = NULL;
	if (fails) printf("%s", logs);
	free(logs);
	printf("i3 %s: %d checks, %d failed\n", argv[1], checks, fails);
	return fails || !checks;
}
