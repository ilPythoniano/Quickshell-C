// Quickshell.Hyprland against fake request and event sockets; the Wayland side is stubbed.
#pragma GCC diagnostic ignored "-Wunused-function"
#include "host.h"
#include "wl.h"
#include <errno.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>

const char* __lsan_default_suppressions(void);
const char* __lsan_default_suppressions(void) { return "leak:loop_init\n"; } // kept only inside epoll
__attribute__((weak)) void item_set_visual_parent(void* a, void* b) {}
void hypr_wl_toplevel(struct WlTop* t, bool closed);
extern QObj* (*hook_toplevel_for_wl)(struct WlTop* t);
extern struct WlTop* (*hook_wl_for_toplevel)(QObj* toplevel);

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) fails++, printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } while (0)
#define UNTIL(c) do { double t_ = now_ms(); while (!(c) && now_ms() - t_ < 6000) loop_iterate(5); CHECK(c); } while (0)

static QObj *root, *hy;
static char* logs;
static size_t nlogs;
static bool logged(const char* s) { return fflush(log_out), logs && strstr(logs, s); }
static void log_clear(void) { fflush(log_out), rewind(log_out), fputc(0, log_out), fflush(log_out), rewind(log_out); }

static JSValue walk(QObj* o, const char* path) {
	char p[256], *save;
	snprintf(p, sizeof p, "%s", path);
	JSValue v = obj_js(o);
	for (char* t = strtok_r(p, ".", &save); t; t = strtok_r(NULL, ".", &save)) {
		JSValue n = js_prop(v, t);
		JS_FreeValue(js, v);
		v = n;
	}
	return v;
}
static const char* at(QObj* o, const char* path) { // "workspaces.values.0.name" below `o`, as text
	static char out[8][512];
	static int k;
	JSValue v = walk(o, path);
	char* s = JS_IsNull(v) ? xstrdup("null") : JS_IsUndefined(v) ? xstrdup("undefined") : js_cstr(v);
	JS_FreeValue(js, v);
	k = (k + 1) % 8;
	snprintf(out[k], sizeof out[k], "%s", s);
	free(s);
	return out[k];
}
static QObj* obj_at(QObj* o, const char* path) {
	JSValue v = walk(o, path);
	QObj* r = js_obj(v);
	JS_FreeValue(js, v);
	return r;
}
#define IS(path, want) (!strcmp(at(hy, path), want))
#define ROOT(path, want) (!strcmp(at(root, path), want))
#define MONS "monitors.values."
#define WSS "workspaces.values."
#define TOPS "toplevels.values."
static void call(QObj* o, const char* m, const char* arg) {
	JSValue self = obj_js(o), f = js_prop(self, m), a = arg ? js_str(arg) : JS_UNDEFINED;
	JS_FreeValue(js, js_callv(f, self, arg ? 1 : 0, (JSValueConst*) &a));
	JS_FreeValue(js, self), JS_FreeValue(js, f), JS_FreeValue(js, a);
}

// ---- Wayland stand-ins ----------------------------------------------------
static void (*addr_fn)(void* ud, uint64_t addr);
static void* addr_ud;
static void (*key_fn)(void* ud, bool pressed);
static void* key_ud;
static int misc_freed;
static char key_id[64];
static QObj* fake_top;
static struct WlTop* const TOP = (struct WlTop*) &fake_top; // only its identity matters
int wl_global(const char* iface, uint32_t* name) { return 1; }
double wl_surf_scale(const WlSurf* s) { return 1; }
static void (*clear_fn)(void* ud);
static void* clear_ud;
WlMisc* wl_hypr_grab(WlSurf** s, int n, void (*cleared)(void* ud), void* ud) { return clear_fn = cleared, clear_ud = ud, (WlMisc*) &clear_fn; }
WlMisc* wl_hypr_shortcut(const char* appid, const char* id, const char* desc, const char* trigger, void (*fn)(void* ud, bool pressed), void* ud) {
	snprintf(key_id, sizeof key_id, "%s:%s:%s:%s", appid, id, desc, trigger);
	key_fn = fn, key_ud = ud;
	return (WlMisc*) key_id;
}
void wl_misc_free(WlMisc* m) { misc_freed++; }
void wl_hypr_surface(WlSurf* s, double opacity, const RectI* visible, int n) {}
void wl_top_hypr_address(WlTop* t, void (*fn)(void* ud, uint64_t addr), void* ud) { addr_fn = fn, addr_ud = ud; }
static QObj* top_for_wl(struct WlTop* t) { return t == TOP ? fake_top : NULL; }
static struct WlTop* wl_for_top(QObj* o) { return o == fake_top ? TOP : NULL; }

// ---- Fake Hyprland --------------------------------------------------------
enum { FINE, SPLIT, EMPTY, CUT, GARBAGE, SCALAR, HUGE_, HOLD };
static int mode; // how monitors, workspaces and clients are answered
static int asked[3], events = -1, conns;
static bool flood_ended;
static char last_cmd[256];
static const char* status = "{\"configProvider\":\"hyprlang\"}";
static const char *replies[3], *cmd_reply = "ok";
typedef struct { int fd; FdSrc* src; bool flood; } Cli;
static FdSrc* lsrc[2];

static void put_all(int fd, const char* p, size_t n) {
	for (size_t k = 0; k < n;) {
		ssize_t w = send(fd, p + k, n - k, MSG_NOSIGNAL);
		if (w > 0) k += (size_t) w;
		else if (errno == EAGAIN) loop_iterate(5);
		else return;
	}
}
static void on_request(void* ud, int fd, uint32_t ev) {
	Cli* c = ud;
	static char junk[65536];
	if (c->flood) {
		for (ssize_t n; (n = send(fd, memset(junk, '[', sizeof junk), sizeof junk, MSG_NOSIGNAL)) > 0 || errno == EINTR;) {}
		if (errno == EAGAIN) return;
		flood_ended = true;
		goto done;
	}
	char b[4096];
	ssize_t n = read(fd, b, sizeof b - 1);
	if (n < 0 && errno == EAGAIN) return;
	b[MAX(n, 0)] = 0;
	const char* names[] = {"j/monitors", "j/workspaces", "j/clients"};
	int which = -1;
	for (int i = 0; i < 3; i++) if (!strcmp(b, names[i])) which = i;
	if (!strcmp(b, "j/status")) put_all(fd, status, strlen(status));
	else if (starts_with(b, "dispatch ")) snprintf(last_cmd, sizeof last_cmd, "%.200s", b + 9), put_all(fd, cmd_reply, strlen(cmd_reply));
	else if (which >= 0) {
		asked[which]++;
		const char* r = replies[which];
		size_t len = strlen(r);
		if (mode == HOLD) return;
		if (mode == HUGE_) {
			c->flood = true;
			loop_mod_fd(c->src, EPOLLOUT);
			return;
		}
		if (mode == FINE) put_all(fd, r, len);
		if (mode == SPLIT) put_all(fd, r, len / 2), host_run(20), put_all(fd, r + len / 2, len - len / 2);
		if (mode == CUT) put_all(fd, r, len / 2);
		if (mode == GARBAGE) put_all(fd, "unknown request", 15);
		if (mode == SCALAR) put_all(fd, "{\"a\":[]}", 8);
	}
done:
	loop_del_fd(c->src), close(fd), free(c);
}
static void on_accept(void* ud, int fd, uint32_t ev) {
	int s = accept4(fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
	if (s < 0) return;
	if (ud) {
		conns++;
		events = s;
		return;
	}
	Cli* c = xcalloc(1, sizeof *c);
	c->fd = s, c->src = loop_add_fd(s, EPOLLIN, on_request, c);
}
static void listen_at(const char* path, int i) {
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (bind(fd, (struct sockaddr*) &a, sizeof a) || listen(fd, 64)) perror("listen"), exit(2);
	lsrc[i] = loop_add_fd(fd, EPOLLIN, on_accept, i ? lsrc : NULL);
}
static void ev(const char* s) { put_all(events, s, strlen(s)); }
static void drop_events(void) { close(events), events = -1; }

#define MON(id, name, x, ws, wsid, foc) "{\"id\":" #id ",\"name\":\"" name "\",\"description\":\"d " name "\",\"x\":" #x \
	",\"y\":5,\"width\":1920,\"height\":1080,\"scale\":1.25,\"activeWorkspace\":{\"id\":" #wsid ",\"name\":\"" ws "\"},\"focused\":" #foc "}"
#define WS(id, name, mon, full) "{\"id\":" #id ",\"name\":\"" name "\",\"monitor\":\"" mon "\",\"monitorID\":0,\"hasfullscreen\":" #full "}"
#define CLI(addr, title, ws) "{\"address\":\"" addr "\",\"title\":\"" title "\",\"workspace\":{\"id\":1,\"name\":\"" ws "\"}}"

static bool intact(void) { return IS("monitors.values.length", "2") && IS("workspaces.values.length", "2") && ROOT("focus", "1") && IS("toplevels.values.length", "2"); }
static void bad_reply(int m, const char* complaint) { // through a reload, which may also delete
	int n = asked[0] + asked[1] + asked[2];
	log_clear();
	mode = m;
	ev("configreloaded>>\n");
	UNTIL(asked[0] + asked[1] + asked[2] == n + 3 && logged(complaint));
	host_run(100);
	CHECK(intact());
	mode = FINE;
}
extern WlSurf* (*hook_surf_for_window)(QObj* window);
static WlSurf* any_surf(QObj* w) { return (WlSurf*) &fake_top; }
static void kill_it(void* ud, QObj* o, int argc, JSValueConst* argv) { obj_destroy(ud ? ud : o); }
static void later_it(void* ud, QObj* o, int argc, JSValueConst* argv) { obj_delete_later(o); }
static QObj* one(const char* dir, const char* what) {
	static int n; // documents are cached by path
	char *f = xasprintf("%s/one%d.qml", dir, n++), *q = xasprintf("import QtQml\nimport Quickshell.Hyprland\n%s\n", what);
	write_file(f, q, strlen(q), false);
	QObj* o = host_load(f);
	free(q), free(f);
	return o;
}
// Destroyed by a handler of the very change being made.
static void t_dying(const char* dir) {
	hook_surf_for_window = any_surf;
	const char* sig[] = {"cleared", "activeChanged", "windowsChanged", "windowsChanged", "windowsChanged"};
	for (int i = 0; i < LEN(sig); i++) { // 1, 2: while `windows` is set. 3, 4: when the window goes
		QObj *g = obj_ref(one(dir, "HyprlandFocusGrab { active: true }")), *w = one(dir, "QtObject { }");
		if (i != 1 && i != 2) obj_set(g, "windows", obj_js(w));
		obj_connect(g, sig_find(g, sig[i]), i == 4 ? later_it : kill_it, NULL);
		if (!i) clear_fn(clear_ud);
		else if (i < 3) obj_set(g, "windows", obj_js(w));
		else obj_destroy(w), w = NULL;
		host_run(30);
		CHECK(!obj_alive(g));
		obj_unref(g);
		obj_destroy(w);
	}
	for (int i = 0; i < 3; i++) {
		QObj *w = one(dir, "QtObject { HyprlandWindow.opacity: 1 }"), *m = one(dir, "QtObject { }"), *a = obj_ref(w->att);
		if (i == 2) obj_set(a, "visibleMask", obj_js(m));
		obj_connect(a, sig_find(a, i ? "visibleMaskChanged" : "opacityChanged"), kill_it, w); // it goes with its window
		if (!i) obj_set(a, "opacity", JS_NewNumber(js, 0.5));
		else if (i == 1) obj_set(a, "visibleMask", obj_js(m));
		else obj_destroy(m), m = NULL;
		host_run(30);
		CHECK(!obj_alive(a));
		obj_unref(a);
		obj_destroy(m);
	}
	hook_surf_for_window = NULL;
}
static void run(const char* dir) {
	replies[0] = "[" MON(0, "DP-1", 0, "1", 1, true) "," MON(1, "DP-2", 1920, "web", -1337, false) "]";
	replies[1] = "[" WS(1, "1", "DP-1", false) "," WS(-1337, "web", "DP-2", true) "]";
	replies[2] = "[" CLI("0xa1", "one", "1") "," CLI("0xb2", "two", "web") "," CLI("zz", "bad", "1") "]";
	char* f = path_join(dir, "t.qml");
	const char* q = "import QtQml\nimport Quickshell.Hyprland\nQtObject {\n	id: root\n	property var hy: Hyprland\n	property var log: []\n"
		"	property var parts\n	property int half: 0\n	property int downs: 0\n	property int ups: 0\n"
		"	property string focus: Hyprland.focusedWorkspace ? Hyprland.focusedWorkspace.name : \"none\"\n"
		"	property var top: QtObject { }\n	property var addr: top.HyprlandToplevel.address\n	property var handle: top.HyprlandToplevel.handle\n"
		"	property var key: GlobalShortcut {\n		name: \"k\"\n		description: \"d\"\n		triggerDescription: \"t\"\n		onPressed: root.downs++\n		onReleased: root.ups++\n	}\n"
		"	property var con: Connections {\n		target: Hyprland\n"
		"		function onRawEvent(event) { root.log.push(event.name + \"|\" + event.data); root.parts = event.parse(3) }\n"
		"		function onFocusedWorkspaceChanged() { if (Hyprland.focusedWorkspace && !Hyprland.focusedWorkspace.focused) root.half++ }\n	}\n}\n";
	write_file(f, q, strlen(q), false);
	hook_toplevel_for_wl = top_for_wl;
	hook_wl_for_toplevel = wl_for_top;
	mode = SPLIT;
	root = host_load(f);
	free(f);
	hy = obj_at(root, "hy");
	UNTIL(events >= 0 && ROOT("focus", "1") && IS("toplevels.values.length", "2") && IS("workspaces.values.length", "2") && IS(WSS "1.lastIpcObject.name", "1"));
	mode = FINE;
	CHECK(starts_with(at(hy, "requestSocketPath"), dir) && ends_with(at(hy, "eventSocketPath"), "/.socket2.sock") && IS("usingLua", "false"));
	CHECK(IS("monitors.values.length", "2") && IS(MONS "0.name", "DP-1") && IS(MONS "1.id", "1") && IS(MONS "1.x", "1920") && IS(MONS "1.y", "5"));
	CHECK(IS(MONS "0.width", "1920") && IS(MONS "0.height", "1080") && IS(MONS "0.scale", "1.25") && IS(MONS "0.description", "d DP-1"));
	CHECK(IS("focusedMonitor.name", "DP-1") && IS(MONS "0.focused", "true") && IS(MONS "1.focused", "false") && IS(MONS "1.activeWorkspace.name", "web"));
	CHECK(IS(WSS "0.name", "web") && IS(WSS "0.id", "-1337") && IS(WSS "0.hasFullscreen", "true") && IS(WSS "0.active", "true") && IS(WSS "0.focused", "false"));
	CHECK(IS(WSS "1.focused", "true") && IS(WSS "1.monitor.name", "DP-1") && IS(WSS "1.toplevels.values.0.title", "one"));
	CHECK(IS(TOPS "0.address", "a1") && IS(TOPS "1.workspace.name", "web") && IS(TOPS "1.monitor.name", "DP-2") && IS(TOPS "1.lastIpcObject.title", "two"));
	CHECK(logged("Invalid address") && ROOT("half", "0"));

	call(hy, "dispatch", "exec foo");
	UNTIL(!strcmp(last_cmd, "exec foo"));
	cmd_reply = "Invalid dispatcher";
	call(obj_at(hy, WSS "0"), "activate", NULL);
	UNTIL(!strcmp(last_cmd, "workspace web") && logged("Invalid dispatcher"));

	// Events, one of them split across writes.
	ev("activewindow"), host_run(20), ev("v2>>b2\nurgent>>a1\nmonitoradded>>x,y,z,w\n");
	UNTIL(ROOT("log.length", "3"));
	CHECK(ROOT("log.0", "activewindowv2|b2") && ROOT("parts.0", "x") && ROOT("parts.1", "y") && ROOT("parts.2", "z,w"));
	CHECK(IS("activeToplevel.title", "two") && IS(TOPS "1.activated", "true") && IS(TOPS "0.urgent", "false")); // seen on the focused workspace
	ev("createworkspacev2>>3,three\nworkspacev2>>3,three\n");
	UNTIL(ROOT("focus", "three"));
	CHECK(IS(WSS "2.name", "three") && IS(WSS "2.monitor.name", "DP-1") && IS(WSS "1.active", "false") && IS(MONS "0.activeWorkspace.name", "three"));
	ev("urgent>>a1\n");
	UNTIL(IS(WSS "1.urgent", "true"));
	ev("openwindow>>c3,three,kitty,a, b\n");
	UNTIL(IS(TOPS "2.title", "a, b"));
	CHECK(IS(WSS "2.toplevels.values.0.address", "c3"));
	ev("windowtitlev2>>c3,x,y\nmovewindowv2>>c3,1,1\n");
	UNTIL(IS(TOPS "2.workspace.name", "1"));
	CHECK(IS(TOPS "2.title", "x,y") && IS(WSS "2.toplevels.values.length", "0") && IS(WSS "1.toplevels.values.length", "2"));
	ev("renameworkspace>>3,drei\nmoveworkspacev2>>3,drei,DP-2\nchangeworkspaceid>>3,-2000\n");
	UNTIL(IS(WSS "0.name", "drei"));
	CHECK(IS(WSS "0.id", "-2000") && IS(WSS "0.monitor.name", "DP-2"));
	ev("focusedmon>>DP-2,web\n");
	UNTIL(ROOT("focus", "web"));
	CHECK(IS("focusedMonitor.name", "DP-2"));
	ev("fullscreen>>0\n");
	UNTIL(asked[1] >= 3);
	ev("closewindow>>c3\nclosewindow>>c3\ndestroyworkspacev2>>-2000,drei\n");
	UNTIL(IS("workspaces.values.length", "2") && IS("toplevels.values.length", "2"));
	ev("focusedmon>>DP-1,1\nmonitoraddedv2>>2,DP-3,third, one\n");
	replies[0] = "[" MON(0, "DP-1", 0, "1", 1, true) "," MON(1, "DP-2", 1920, "web", -1337, false) "," MON(2, "DP-3", 3840, "1", 1, false) "]";
	UNTIL(IS(MONS "2.name", "DP-3"));
	replies[0] = "[" MON(0, "DP-1", 0, "1", 1, true) "," MON(1, "DP-2", 1920, "web", -1337, false) "]";
	ev("monitorremoved>>DP-3\nmonitorremoved>>DP-3\n");
	UNTIL(IS("monitors.values.length", "2"));
	CHECK(logged("Got removal for monitor DP-3"));
	host_run(50);
	CHECK(ROOT("half", "0"));

	// Hostile events.
	ev("noseparator\n>>\n>>x\nworkspacev2>>\nopenwindow>>\nmovewindowv2>>a1\ncreateworkspacev2\nactivewindowv2>>\nurgent>>-\ndestroyworkspacev2>>,\nfullscreen>>\nchangeworkspaceid>>99999999999999999999\n");
	ev("configreloaded>>\n");
	call(hy, "refreshMonitors", NULL), call(hy, "refreshWorkspaces", NULL), call(hy, "refreshToplevels", NULL);
	host_run(150);
	UNTIL(intact());

	// Replies that must not change anything.
	bad_reply(CUT, "Invalid");
	bad_reply(EMPTY, "Invalid");
	bad_reply(GARBAGE, "Invalid");
	bad_reply(SCALAR, "Invalid");
	bad_reply(HUGE_, "Error making hyprland request");
	CHECK(flood_ended);
	const char* good[3] = {replies[0], replies[1], replies[2]};
	replies[0] = "[7,null,{},{\"name\":\"DP-1\",\"id\":1e300,\"scale\":\"x\",\"activeWorkspace\":{\"name\":\"1\",\"id\":1},\"focused\":true}," MON(1, "DP-2", 1920, "web", -1337, false) "]";
	replies[1] = "[7,null,{},[]," WS(1, "1", "DP-1", false) "," WS(-1337, "web", "DP-2", true) "]";
	replies[2] = "[7,null,{\"address\":\"a1\"},{\"address\":\"\"}]";
	int n = asked[2];
	log_clear();
	ev("configreloaded>>\n");
	UNTIL(asked[2] > n && logged("Invalid address"));
	host_run(100);
	CHECK(intact());
	for (int i = 0; i < 3; i++) replies[i] = good[i];

	// Wayland toplevels.
	fake_top = obj_at(root, "top");
	hypr_wl_toplevel(TOP, false);
	CHECK(addr_fn && addr_ud == TOP);
	if (addr_fn) addr_fn(addr_ud, 0xa1);
	CHECK(IS(TOPS "0.wayland", at(root, "top")) && !IS(TOPS "0.wayland", "null") && IS(TOPS "1.wayland", "null"));
	hypr_wl_toplevel(TOP, true);
	CHECK(IS(TOPS "0.wayland", "null"));

	// Shortcuts.
	CHECK(!strcmp(key_id, "quickshell:k:d:t") && key_fn);
	if (key_fn) key_fn(key_ud, true), key_fn(key_ud, false);
	CHECK(ROOT("downs", "1") && ROOT("ups", "1"));

	// The server closes: complete lines still count, half a line does not, and the connection comes back.
	n = conns;
	log_clear();
	obj_set(root, "log", js_array());
	ev("custom>>1\ncustom>>2\ncust"), drop_events();
	UNTIL(events >= 0 && conns == n + 1);
	CHECK(ROOT("log.length", "2") && ROOT("log.1", "custom|2") && logged("disconnected"));
	ev("om>>3\ncustom>>4\n");
	UNTIL(ROOT("log.length", "4"));
	CHECK(ROOT("log.2", "om|3") && intact());
	// A line without an end.
	n = conns;
	log_clear();
	int old = events;
	char* big = memset(xmalloc(65536), 'x', 65536);
	for (double t = now_ms(); conns == n && now_ms() - t < 6000;) {
		if (send(old, big, 65536, MSG_NOSIGNAL) < 0 && errno != EAGAIN) host_run(20);
		loop_iterate(1);
	}
	free(big), close(old);
	CHECK(conns == n + 1 && logged("too long"));
	ev("custom>>5\n");
	UNTIL(ROOT("log.length", "5"));

	t_dying(dir);
	// Destroyed with requests under way.
	mode = HOLD;
	call(hy, "refreshMonitors", NULL), call(hy, "refreshToplevels", NULL);
	host_run(20);
}

int main(void) {
	const char *priv = getenv("QS_PRIVATE_DIR"), *rd = getenv("XDG_RUNTIME_DIR");
	if (!priv || !*priv || !rd || strcmp(rd, priv)) return fprintf(stderr, "needs a private runtime directory\n"), 2;
	for (int i = 0; i < 4; i++) unsetenv((const char*[]) {"HYPRLAND_INSTANCE_SIGNATURE", "I3SOCK", "SWAYSOCK", "WAYLAND_DISPLAY"}[i]);
	setvbuf(stdout, NULL, _IOLBF, 0);
	char *sig = xasprintf("qs_test_%d", getpid()), *dir = xasprintf("%s/hypr/%s", rd, sig);
	mkdirs(dir, 0700);
	setenv("HYPRLAND_INSTANCE_SIGNATURE", sig, 1);
	char *a = path_join(dir, ".socket.sock"), *b = path_join(dir, ".socket2.sock");
	loop_init(), engine_init(), reg_qtcore();
	listen_at(a, 0), listen_at(b, 1);
	log_out = open_memstream(&logs, &nlogs);
	reg_hyprland();
	run(rd);
	free(sig), free(dir), free(a), free(b);
	obj_destroy(root);
	loop_del_fd(lsrc[0]), loop_del_fd(lsrc[1]);
	host_run(20);
	engine_shutdown();
	host_run(20); // requests still held by the server end here
	fclose(log_out), log_out = NULL;
	if (fails) printf("%s", logs);
	free(logs);
	printf("hyprland: %d checks, %d failed\n", checks, fails);
	return fails || !checks;
}
