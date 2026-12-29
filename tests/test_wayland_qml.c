// Quickshell.Wayland types against a private headless sway (tests/run.sh BUILD wayland_qml), or with "bare" against no compositor at all.
#include "host.h"
#include "scene.h"
#include "shared.h"
#include "shell.h"
#include "wl_int.h"
#include <signal.h>
#include <sys/stat.h>

static int checks, fails;
#define CHECK(c, ...) \
	do { \
		checks++; \
		if (!(c)) fails++, printf("FAIL %d: %s ", __LINE__, #c), printf(" " __VA_ARGS__), puts(""); \
	} while (0)
#define WAIT(c) \
	({ \
		double t0_ = now_ms(); \
		while (!(c) && now_ms() - t0_ < 5000) loop_iterate(10); \
		CHECK(c); \
	})
static QObj* root;
static char dir[] = "/tmp/qs-wlq.XXXXXX";

static JSValue eval(const char* code) { // calls the root's `run`, which evaluates in the document's scope
	JSValue a = js_str(code), f = obj_get(root, "run"), r = js_callv(f, JS_UNDEFINED, 1, &a);
	JS_FreeValue(js, a);
	JS_FreeValue(js, f);
	return r;
}
static bool is(const char* code) {
	JSValue v = eval(code);
	bool b = JS_ToBool(js, v) > 0;
	JS_FreeValue(js, v);
	return b;
}
#define OK(code) CHECK(is(code), "%s", code)
static void on_idle(void) { scene_polish(), wl_flush(); }
static void load(const char* qml) {
	static int n; // documents are cached by path
	char* p = xasprintf("%s/t%d.qml", dir, n++);
	FILE* f = fopen(p, "w");
	if (!f) exit(2);
	fputs(qml, f);
	fclose(f);
	root = host_load(p);
	reload_state(root, NULL);
	unlink(p);
	free(p);
}
static bool pixel(const char* out, int x, int y, int want) { // on the screen, through grim
	char cmd[128];
	snprintf(cmd, sizeof cmd, "grim -t ppm -o %s -", out);
	FILE* f = popen(cmd, "r");
	int w = 0, h = 0, got = -1;
	if (f && fscanf(f, "P6 %d %d 255", &w, &h) == 2 && x < w && y < h) {
		fgetc(f);
		for (int i = 0; i < (y * w + x) * 3; i++) fgetc(f);
		int r = fgetc(f), g = fgetc(f), b = fgetc(f);
		got = r << 16 | g << 8 | b;
		while (fgetc(f) != EOF) {}
	}
	if (f) pclose(f);
	if (got != want) printf("  %s %d,%d: %06x instead of %06x\n", out, x, y, (unsigned) got, (unsigned) want);
	return got == want;
}
static void sway(const char* cmd) {
	char b[256];
	snprintf(b, sizeof b, "swaymsg -q '%s'", cmd);
	CHECK(system(b) == 0, "%s", cmd);
}

static const char common[] =
	"import QtQuick\nimport Quickshell\nimport Quickshell.Wayland\nimport Quickshell.WindowManager\n"
	"Scope { id: root\n"
	"property var log: []\nproperty var tops: ToplevelManager.toplevels.values\nproperty var tmp: null\n"
	"function run(c) { return eval(c) }\n"
	"function top(t) { return tops.find(x => x.title === t) ?? null }\n";
static const char live_qml[] =
	"property var active: ToplevelManager.activeToplevel\n"
	"property string activeTitle: active ? active.title : ''\n"
	"property var ws: WindowManager.windowsets\n"
	"property alias a: a\nproperty alias view: view\nproperty alias mon: mon\nproperty alias inh: inh\nproperty alias keys: keys\nproperty alias bg: bg\nproperty alias still: still\n"
	"FloatingWindow { id: a; title: 'alpha'; color: 'red'; screen: Quickshell.screens[0] }\n"
	"FloatingWindow { id: b; title: 'beta'; visible: false }\n"
	"function showB(v) { b.visible = v }\nfunction isB() { return b.visible }\n"
	"PanelWindow { screen: Quickshell.screens[0]; anchors { left: true; top: true } implicitWidth: 100; implicitHeight: 100; exclusionMode: ExclusionMode.Ignore; WlrLayershell.layer: WlrLayer.Overlay\n"
	"  Rectangle { id: bg; anchors.fill: parent; color: '#00ff00' } }\n"
	"PanelWindow { screen: Quickshell.screens[1]; anchors { left: true; top: true } exclusionMode: ExclusionMode.Ignore; WlrLayershell.layer: WlrLayer.Overlay; implicitWidth: 640; implicitHeight: 360; color: 'black'\n"
	"  ScreencopyView { id: view; live: true; captureSource: Quickshell.screens[0]; constraintSize: Qt.size(640, 640)\n"
	"    onHasContentChanged: root.log.push('content ' + hasContent); onStopped: root.log.push('stopped') }\n"
	"  ScreencopyView { id: still; visible: false } }\n"
	"Component { id: comp; ScreencopyView { captureSource: Quickshell.screens[0]; live: true } }\n"
	"function make() { return comp.createObject(view.parent) }\n"
	"IdleMonitor { id: mon; timeout: 0.3; onIsIdleChanged: root.log.push('idle ' + isIdle) }\n"
	"IdleInhibitor { id: inh; window: a; enabled: false }\n"
	"ShortcutInhibitor { id: keys; window: a; onCancelled: root.log.push('cancelled') }\n"
	"}\n";
static void t_toplevels(void) {
	WAIT(is("top('alpha') !== null"));
	WAIT(is("activeTitle === 'alpha'"));
	OK("top('alpha').activated && top('alpha').parent === null && !top('alpha').minimized");
	WAIT(is("top('alpha').screens.length === 1")); // told after the window is mapped
	OK(" top('alpha').screens[0] === Quickshell.screens[0]");
	is("showB(true)");
	WAIT(is("top('beta') !== null && activeTitle === 'beta'"));
	OK("tops.length === 2 && !top('alpha').activated");
	is("top('alpha').titleChanged.connect(() => log.push('title')); a.title = 'gamma'");
	WAIT(is("top('gamma') !== null && log.includes('title')"));
	is("top('gamma').activate()");
	WAIT(is("activeTitle === 'gamma'"));
	is("top('gamma').fullscreen = true");
	WAIT(is("top('gamma').fullscreen"));
	is("top('gamma').fullscreen = false");
	WAIT(is("!top('gamma').fullscreen"));
	is("top('gamma').setRectangle(a, Qt.rect(1, 2, 30, 40)); top('gamma').unsetRectangle(); top('gamma').setRectangle(a, Qt.rect(1, 2, 30, 40))");
	is("tmp = top('beta'); tmp.closed.connect(() => log.push('closed ' + tops.length)); tmp.close()");
	WAIT(is("log.includes('closed 1')"));
	OK("top('beta') === null && tops.length === 1 && !isB()");
	host_run(50);
	CHECK(wl_display_get_error(wl_dpy()) == 0);
}
static void t_capture(void) {
	WAIT(is("view.hasContent"));
	OK("view.sourceSize.width === 1280 && view.sourceSize.height === 720");
	OK("view.implicitWidth === 640 && view.implicitHeight === 360 && view.width === 640");
	is("view.constraintSize = Qt.size(0, 180)");
	OK("view.implicitWidth === 320 && view.implicitHeight === 180");
	is("view.constraintSize = Qt.size(640, 0)");
	OK("view.implicitWidth === 640 && view.implicitHeight === 360");
	host_run(300);
	CHECK(pixel("HEADLESS-2", 20, 20, 0x00ff00));
	CHECK(pixel("HEADLESS-2", 300, 200, 0xff0000));
	is("bg.color = '#0000ff'"); // live
	host_run(500);
	CHECK(pixel("HEADLESS-2", 20, 20, 0x0000ff));
	is("view.live = false");
	host_run(200);
	is("bg.color = '#00ff00'"); // the capture already under way still arrives, as upstream; nothing after it does
	host_run(400);
	is("bg.color = '#00ffff'");
	host_run(400);
	CHECK(pixel("HEADLESS-2", 20, 20, 0x00ff00));
	is("view.captureFrame()");
	host_run(400);
	CHECK(pixel("HEADLESS-2", 20, 20, 0x00ffff));
	is("view.captureSource = tops[0]"); // a window
	WAIT(is("view.hasContent"));
	host_run(200);
	CHECK(pixel("HEADLESS-2", 20, 20, 0xff0000)); // without the panel above it
	is("log = []; view.captureSource = null");
	OK("!view.hasContent && view.sourceSize.width === -1 && view.captureSource === null && log.join() === 'content false'");
	is("view.captureSource = bg"); // cannot be captured
	OK("!view.hasContent");
	// Destroyed at every stage of a capture.
	for (int i = 0; i < 12; i++) {
		is("tmp = make()");
		for (int k = 0; k < i / 2; k++) loop_iterate(0);
		is("tmp.destroy(); tmp = null");
		if (i & 1) loop_iterate(5);
	}
	host_run(200);
	CHECK(wl_display_get_error(wl_dpy()) == 0);
}
static void t_idle(void) {
	is("log = []; mon.enabled = false");
	OK("!mon.enabled && !mon.isIdle");
	is("log = []; mon.enabled = true");
	OK("mon.enabled && !mon.isIdle");
	WAIT(is("mon.isIdle && log.includes('idle true')"));
	sway("seat seat0 cursor move 5 5");
	WAIT(is("log.includes('idle false')"));
	is("inh.enabled = true");
	host_run(600);
	OK("!mon.isIdle"); // held by the visible window
	is("inh.enabled = false");
	WAIT(is("mon.isIdle"));
	is("inh.window = bg");
	OK("inh.window === null && keys.window === a && !keys.active");
	is("keys.enabled = true");
	WAIT(is("keys.active"));
	is("a.visible = false");
	WAIT(is("!keys.active"));
	OK("keys.enabled && !log.includes('cancelled')");
	is("a.visible = true");
	WAIT(is("keys.active"));
}
static void t_workspaces(void) {
	if (!wl_global("ext_workspace_manager_v1", &(uint32_t) {0})) return (void) puts("workspaces: not supported by this sway, untested");
	WAIT(is("ws.length >= 2"));
	OK("ws.some(w => w.active && w.name === '1' && w.shouldDisplay && w.projection.screens.length === 1)");
	is("tmp = WindowManager.screenProjection(Quickshell.screens[0])");
	OK("tmp === WindowManager.screenProjection(Quickshell.screens[0]) && tmp.windowsets.length === 1 && tmp.screens[0] === Quickshell.screens[0]");
	OK("WindowManager.windowsetProjections.length === 2 && WindowManager.windowsetProjections.every(p => p.windowsets.length === 1)");
	sway("workspace seven");
	WAIT(is("ws.some(w => w.name === 'seven' && w.active)"));
	is("ws.find(w => w.name === '1')?.activate()");
	WAIT(is("ws.some(w => w.name === '1' && w.active) && !ws.some(w => w.name === 'seven')"));
}
static void t_gone(void) { // the source's output disappears; then nothing can capture any more
	is("log = []; view.live = true; view.captureSource = Quickshell.screens[0]");
	WAIT(is("view.hasContent"));
	is("still.captureSource = Quickshell.screens[1]");
	WAIT(is("still.hasContent"));
	sway("output HEADLESS-2 unplug");
	WAIT(is("still.captureSource === null && !still.hasContent"));
	struct ext_image_copy_capture_manager_v1* icc = wlg.icc;
	struct zwlr_screencopy_manager_v1* sc = wlg.screencopy;
	wlg.icc = NULL, wlg.screencopy = NULL;
	is("view.captureSource = null; view.captureSource = Quickshell.screens[0]");
	OK("!view.hasContent && view.captureSource !== null");
	wlg.icc = icc, wlg.screencopy = sc;
}
static const char bare_qml[] =
	"property alias m: m\nproperty alias v: v\n"
	"IdleMonitor { id: m; timeout: 0 }\nIdleMonitor { timeout: 1 }\nIdleInhibitor { id: i; enabled: true }\nShortcutInhibitor { enabled: true }\n"
	"property var i: i\nItem { ScreencopyView { id: v } }\n}\n";
static void t_bare(void) {
	int fd[2], old = dup(2);
	if (old < 0 || pipe(fd)) exit(2);
	dup2(fd[1], 2);
	char* q = xasprintf("%s%s", common, bare_qml);
	load(q);
	free(q);
	OK("tops.length === 0 && ToplevelManager.activeToplevel === null");
	OK("WindowManager.windowsets.length === 0 && WindowManager.windowsetProjections.length === 0 && WindowManager.screenProjection(null) === null");
	OK("!m.isIdle && !m.enabled && m.timeout === 0 && m.respectInhibitors && i.window === null");
	OK("!v.hasContent && !v.live && !v.paintCursor && v.captureSource === null && v.implicitWidth === 0");
	host_run(50);
	fflush(stderr);
	dup2(old, 2);
	close(fd[1]);
	char b[8192];
	ssize_t n = read(fd[0], b, sizeof b - 1);
	b[MAX(n, 0)] = 0;
	const char* want[] = {"wlr-foreign-toplevel-management", "ext-workspace-v1", "ext-idle-notify-v1"};
	for (int i = 0; i < LEN(want); i++) {
		char* p = strstr(b, want[i]);
		CHECK(p && !strstr(p + 1, want[i]), "%s: exactly one warning in: %s", want[i], b);
	}
}
static void load_part(const char* qml) {
	char* q = xasprintf("%s%s", common, qml);
	load(q);
	free(q);
}
// Handlers that change the lock while it is being established. `when` names the one that acts.
static const char lock_qml[] =
	"property string when: ''\nproperty bool pop: false\nproperty int frames: 0\nproperty alias lock: lock\nproperty alias other: other\nproperty alias probe: probe\n"
	"PanelWindow { id: probe; visible: false; screen: Quickshell.screens[0]; anchors { left: true; top: true } implicitWidth: 100; implicitHeight: 100; exclusionMode: ExclusionMode.Ignore; WlrLayershell.layer: WlrLayer.Overlay; color: '#00ff00'\n"
	"  onFrameSwapped: root.frames++ }\n"
	"Loader { id: holder; sourceComponent: when === 'destroyed' ? dying : null }\n"
	"property var holder: holder\n"
	"Component { id: dying; Item { property alias lk: lk; WlSessionLock { id: lk; WlSessionLockSurface {\n"
	"  onBackingWindowVisibleChanged: if (backingWindowVisible) { lk.locked = false; root.when = '' } } } } }\n"
	"WlSessionLock { id: other; onLockedChanged: root.log.push('other ' + locked); WlSessionLockSurface { color: 'red' } }\n"
	"WlSessionLock { id: lock\n"
	"  onLockedChanged: { root.log.push('locked ' + locked); if (root.when === 'toggled' || (locked && root.when === 'locked')) locked = !locked }\n"
	"  onSecureChanged: { root.log.push('secure ' + secure); if (secure && root.when === 'secure') locked = false }\n"
	"  WlSessionLockSurface { id: surf; color: '#0000ff'\n"
	"    Component.onCompleted: { root.log.push('made'); if (root.when === 'completed') lock.locked = false; if (root.when === 'twice') { lock.locked = false; lock.locked = true } if (root.when === 'other') other.locked = true }\n"
	"    onBackingWindowVisibleChanged: if (backingWindowVisible && root.when === 'backing') lock.locked = false\n"
	"    PopupWindow { visible: root.pop; anchor.window: surf; anchor.onAnchoring: { root.log.push('anchoring'); lock.locked = false } }\n"
	"  } }\n}\n";
static void unlocked(const char* what) { // as seen by the program and by the compositor, also once a late answer is in
	host_run(300);
	CHECK(is("!lock.locked && !lock.secure"), "%s", what);
	is("frames = 0; probe.visible = true");
	WAIT(is("frames > 0"));
	host_run(200);
	CHECK(pixel("HEADLESS-1", 20, 20, 0x00ff00), "%s", what);
	is("probe.visible = false; log = []; when = ''");
	host_run(50);
}
static void t_lock(const char* only) {
	const char *priv = getenv("QS_PRIVATE_SWAY"), *rd = getenv("XDG_RUNTIME_DIR"), *dpy = getenv("WAYLAND_DISPLAY");
	if (!priv || !rd || !dpy || strcmp(priv, rd) || strchr(dpy, '/')) exit(2); // never lock anyone's session
	if (only) sway("output HEADLESS-2 unplug"); // else t_gone did
	load_part(lock_qml);
	host_run(100);
	unlocked("before");
	if (!only || !strcmp(only, "plain")) for (int i = 0; i < 2; i++) {
		is("lock.locked = true");
		OK("lock.locked && !lock.secure && log.join() === 'made,locked true'");
		WAIT(is("lock.secure"));
		host_run(200);
		CHECK(pixel("HEADLESS-1", 20, 20, 0x0000ff));
		is("lock.locked = false");
		OK("!lock.locked && !lock.secure && log.join() === 'made,locked true,secure true,locked false,secure false'");
		unlocked("plain");
	}
	const char* cases[] = {"completed", "backing", "locked", "secure", "anchoring", "toggled", "destroyed"};
	for (int i = 0; i < LEN(cases); i++) {
		if (only && strcmp(only, cases[i])) continue;
		char* q = xasprintf("when = '%s'; %s.locked = true", cases[i], strcmp(cases[i], "destroyed") ? "lock" : "holder.item.lk");
		is(q);
		free(q);
		if (!strcmp(cases[i], "anchoring")) {
			WAIT(is("lock.secure"));
			host_run(200);
			is("pop = true");
			WAIT(is("log.includes('anchoring')"));
			is("pop = false");
		}
		if (!strcmp(cases[i], "secure")) WAIT(is("log.includes('secure true')"));
		CHECK(is("log.filter(x => x === 'made').length <= 8"), "%s", cases[i]);
		if (!strcmp(cases[i], "completed")) OK("log.join() === 'made'");
		unlocked(cases[i]);
	}
	if (!only || !strcmp(only, "twice")) { // changed its mind again: locked
		is("when = 'twice'; lock.locked = true");
		WAIT(is("lock.locked && lock.secure"));
		is("lock.locked = false");
		unlocked("twice");
	}
	if (!only || !strcmp(only, "other")) { // one of them wins, and can still unlock
		is("when = 'other'; lock.locked = true");
		WAIT(is("other.secure"));
		OK("other.locked && !lock.locked");
		is("other.locked = false");
		OK("!other.locked && !other.secure");
		unlocked("other");
	}
	CHECK(wl_display_get_error(wl_dpy()) == 0);
}
// Sizes and texts no compositor takes, and a menu that its `closed` handler opens again.
static const char odd_qml[] =
	"property alias f: f\nproperty alias p: p\nproperty alias ma: ma\nproperty bool again: false\nproperty bool swap: false\nproperty int tries: 0\nproperty int frames: 0\n"
	"FloatingWindow { id: f; title: 'x'; color: 'red' }\n"
	"PanelWindow { id: p; screen: Quickshell.screens[0]; anchors { left: true; top: true } implicitWidth: 100; implicitHeight: 50; exclusionMode: ExclusionMode.Ignore; WlrLayershell.layer: WlrLayer.Overlay; color: '#00ff00'; onFrameSwapped: root.frames++ }\n"
	"QsMenuAnchor { id: ma; anchor.window: p; onOpened: root.log.push('opened'); onClosed: { root.log.push('closed'); if (root.again) { root.tries++; open() } }\n"
	"  anchor.onAnchoring: if (root.swap) { root.swap = false; ma.close(); ma.open() } }\n}\n";
static int popups(void) {
	int n = 0;
	for (int i = 0; i < wl_surfs.n; i++) n += wl_surfs.d[i]->role == ROLE_POPUP;
	return n;
}
static void t_odd(void) {
	load_part(odd_qml);
	WAIT(is("p.backingWindowVisible && frames > 0"));
	const char* set[] = {"f.title", "p.WlrLayershell.namespace"};
	for (int i = 0; i < LEN(set); i++)
		for (int n = 5000; n <= 70000; n += 65000) {
			char* q = xasprintf("frames = 0; %s = 'x'.repeat(%d); p.color = p.color == '#00ff00' ? '#00ff01' : '#00ff00'", set[i], n);
			is(q);
			free(q);
			WAIT(is("frames > 0"));
			host_run(100);
			CHECK(!loop_quitting() && !wl_display_get_error(wl_dpy()), "%s %d", set[i], n);
			OK("f.backingWindowVisible && p.backingWindowVisible");
		}
	int fd[2], old = dup(2);
	if (old < 0 || pipe(fd)) exit(2);
	fflush(stderr);
	dup2(fd[1], 2);
	is("p.implicitWidth = 1073741924");
	for (int i = 0; i < 10; i++) is("p.color = p.color == '#00ff00' ? '#00ff01' : '#00ff00'"), host_run(40);
	OK("p.backingWindowVisible");
	fflush(stderr);
	dup2(old, 2);
	close(old), close(fd[1]);
	char b[8192];
	ssize_t n = read(fd[0], b, sizeof b - 1);
	close(fd[0]);
	b[MAX(n, 0)] = 0;
	char* w = strstr(b, "too large to draw");
	CHECK(w && !strstr(w + 1, "too large to draw"), "exactly one warning in: %s", b);
	is("p.implicitWidth = 100; p.color = '#00ff00'");
	host_run(400);
	CHECK(pixel("HEADLESS-1", 99, 20, 0x00ff00) && !pixel("HEADLESS-1", 101, 20, 0x00ff00));

	QObj* menu = obj_new(type_find("Quickshell", "QsMenuEntry"), NULL);
	QObj* e = obj_new(type_find("Quickshell", "QsMenuEntry"), menu);
	set_str(e, slot_find(e, "text"), "Entry");
	model_insert(menu_children(menu), -1, e);
	JSValue v = obj_get(root, "ma"), v2 = obj_get(root, "p");
	QObj *ma = js_obj(v), *p = js_obj(v2);
	JS_FreeValue(js, v), JS_FreeValue(js, v2);
	obj_set(ma, "menu", obj_js(menu));
	is("log = []; swap = true; ma.open()"); // replaced by a menu that may get the same address
	OK("log.join() === 'closed,opened' && ma.visible");
	WAIT(popups() == 1);
	is("ma.close()");
	WAIT(popups() == 0);
	is("log = []; ma.open()");
	WAIT(popups() == 1 && win_surf(p)->has_buffer);
	host_run(100);
	alarm(20);
	is("again = true");
	WlSurf* s = win_surf(p);
	const struct zwlr_layer_surface_v1_listener* l = wl_proxy_get_listener((struct wl_proxy*) s->layer);
	l->closed(s, s->layer); // as when its output goes away
	OK("tries >= 1 && tries < 5 && !ma.visible");
	host_run(200);
	CHECK(popups() == 0 && is("tries < 5 && !p.backingWindowVisible"));
	is("tries = 0; again = false; p.visible = true"); // and hidden by the program
	WAIT(is("p.backingWindowVisible") && win_surf(p) && win_surf(p)->has_buffer);
	is("ma.open()");
	WAIT(popups() == 1);
	is("again = true; p.visible = false");
	host_run(200);
	CHECK(popups() == 0 && is("tries >= 1 && tries < 5 && !ma.visible"));
	alarm(0);
	CHECK(!loop_quitting() && !wl_display_get_error(wl_dpy()));
	is("again = false");
	obj_destroy(menu);
	obj_destroy(root);
	host_run(100);
}
static const char popup_qml[] =
	"property int n: 0\nproperty int ticks: 0\nproperty alias p: p\nproperty alias q: q\nproperty alias r: r\n"
	"Timer { interval: 10; running: true; repeat: true; onTriggered: root.ticks++ }\n"
	"PanelWindow { id: panel; screen: Quickshell.screens[0]; anchors { left: true; top: true } implicitWidth: 100; implicitHeight: 30 }\n"
	"PopupWindow { id: p; anchor.window: panel; anchor.onAnchoring: { root.n++; implicitWidth = 50 + root.n % 2 } }\n"
	"PopupWindow { id: q; anchor.window: panel; anchor.onAnchoring: { root.n++; r.implicitWidth = 50 + root.n % 3 } }\n"
	"PopupWindow { id: r; anchor.window: panel; anchor.onAnchoring: { root.n++; q.implicitWidth = 50 + root.n % 5 } }\n}\n";
static void t_popup_loop(void) { // last: ends with SIGTERM
	load_part(popup_qml);
	host_run(300);
	alarm(20);
	is("n = ticks = 0; p.visible = true");
	host_run(500);
	OK("n > 0 && n < 10 && ticks > 10 && p.backingWindowVisible"); // its own size is read after the signal: nothing to redo
	is("p.visible = false; n = ticks = 0; q.visible = r.visible = true"); // these two never settle
	host_run(500);
	OK("n > 2 && ticks > 10");
	kill(getpid(), SIGTERM);
	WAIT(loop_quitting());
	alarm(0);
}
int main(int argc, char** argv) {
	bool bare = argc > 1 && !strcmp(argv[1], "bare");
	if (!bare && !getenv("QS_PRIVATE_SWAY")) return fputs("run through tests/run.sh\n", stderr), 2;
	if (!mkdtemp(dir)) return 2;
	setenv("HOME", dir, 1), setenv("XDG_CONFIG_HOME", dir, 1), setenv("XDG_CACHE_HOME", dir, 1), setenv("XDG_STATE_HOME", dir, 1), setenv("XDG_DATA_HOME", dir, 1);
	shell = (Shell) {.id = "wlq", .instance = "wlq", .app_id = "wlq", .dir = dir, .config = dir};
	loop_init();
	engine_init();
	if (!bare) {
		sway("create_output");
		if (!wl_init()) return puts("no compositor"), 2;
	}
	reg_qtcore(), reg_item(), reg_text(), reg_image(), reg_anim(), reg_input(), reg_views(), reg_window(), reg_qs_io(), reg_qs_core(), reg_wl_ext(), reg_tray(), reg_platform_menu();
	loop_set_idle(on_idle);
	if (bare) t_bare();
	else {
		const char* only = argc > 1 ? argv[1] : NULL; // "popups", or the name of a lock case
		if (only) {
			if (!strcmp(only, "odd")) return t_odd(), printf("odd: %d checks, %d failed\n", checks, fails), fails != 0;
			if (strcmp(only, "popups")) t_lock(only);
			else t_popup_loop();
			goto end;
		}
		load_part(live_qml);
		WAIT(is("Quickshell.screens.length === 2"));
		t_toplevels();
		t_capture();
		t_idle();
		t_workspaces();
		t_gone();
		obj_destroy(root);
		host_run(100);
		t_lock(NULL);
		obj_destroy(root);
		host_run(100);
		t_odd();
		t_popup_loop();
	}
end:
	obj_destroy(root);
	host_run(100);
	win_shutdown();
	engine_shutdown();
	char* rm = xasprintf("rm -rf '%s'", dir);
	CHECK(system(rm) == 0);
	free(rm);
	printf("%s: %d checks, %d failed\n", bare ? "bare" : "sway", checks, fails);
	return fails != 0;
}
