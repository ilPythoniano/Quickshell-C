// Tray host/watcher, item properties and menus against mock peers on a private bus.
#include "../src/dbus.h"
#include "../src/engine_int.h"
#include "../src/image.h"
#include "../src/loop.h"
#include "../src/modules.h"
#include "../src/shared.h"
#include <signal.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define WEAK __attribute__((weak))
static int fails;
// loop_init keeps its signal source only inside epoll, where LeakSanitizer cannot see it.
const char* __lsan_default_suppressions(void);
const char* __lsan_default_suppressions(void) { return "leak:loop_init\n"; }
static void die(const char* s) { fprintf(stderr, "test_dbus_tray: %s\n", s); exit(1); }

// ---- Stand-ins, used only while the real modules are not linked -----------
WEAK void activation_token(void (*fn)(void*, const char*), void* ud) { fn(ud, "tok"); }
WEAK void platform_menu(QObj* m, QObj* w, double x, double y, void (*closed)(void*), void* ud) { closed(ud); }
WEAK char* icon_find(const char* n, int s, int k) { return NULL; }
WEAK ImgFrames* img_decode(const void* d, size_t n, int w, int h, bool a, char** e) { return NULL; }
WEAK ImgFrames* img_decode_file(const char* p, int w, int h, bool a, char** e) { return NULL; }
WEAK void img_frames_free(ImgFrames* f) {}
WEAK char* img_register(const char* p, Tex* t) { static int n; return xasprintf("image://%s/%d", p, ++n); }
WEAK void img_unregister(const char* u) {}
WEAK Tex* tex_scaled(Tex* t, int w, int h) { return tex_ref(t); }
WEAK Tex* tex_from_rgba(const uint8_t* p, int w, int h, int stride, bool a) { return tex_new(w, h, TEX_ARGB); }

// ---- Private bus ----------------------------------------------------------
static pid_t daemon_pid;
static char dir[64], addr[512];
static void cleanup(void) {
	if (daemon_pid > 0) kill(daemon_pid, SIGKILL);
	char p[80];
	snprintf(p, sizeof p, "%s/bus", dir), unlink(p);
	snprintf(p, sizeof p, "%s/c", dir), unlink(p);
	rmdir(dir);
}
static void start_bus(void) {
	const char* tmp = getenv("TMPDIR");
	if (snprintf(dir, sizeof dir, "%s/qstrayXXXXXX", tmp && strlen(tmp) < 48 ? tmp : "/tmp") < 0 || !mkdtemp(dir)) die("mkdtemp failed");
	atexit(cleanup);
	char p[80], cfg[1024];
	snprintf(p, sizeof p, "%s/c", dir);
	int n = snprintf(cfg, sizeof cfg, "<busconfig><type>session</type><listen>unix:path=%s/bus</listen><auth>EXTERNAL</auth><policy context=\"default\"><allow send_destination=\"*\" eavesdrop=\"true\"/><allow eavesdrop=\"true\"/><allow own=\"*\"/></policy></busconfig>", dir);
	if (write_file(p, cfg, (size_t) n, false)) die("cannot write the bus configuration");
	int fd[2];
	if (pipe(fd)) die("pipe failed");
	if (!(daemon_pid = fork())) {
		prctl(PR_SET_PDEATHSIG, SIGKILL);
		char a[100], b[40];
		snprintf(a, sizeof a, "--config-file=%s", p);
		snprintf(b, sizeof b, "--print-address=%d", fd[1]);
		execlp("dbus-daemon", "dbus-daemon", a, b, "--nofork", NULL);
		_exit(127);
	}
	close(fd[1]);
	ssize_t r = read(fd[0], addr, sizeof addr - 1);
	close(fd[0]);
	if (r <= 0 || !strstr(addr, dir)) die("no private bus: refusing to run");
	addr[strcspn(addr, "\n")] = 0;
	setenv("DBUS_SESSION_BUS_ADDRESS", addr, 1);
	setenv("DBUS_SYSTEM_BUS_ADDRESS", "unix:path=/nonexistent", 1);
	setenv("XDG_RUNTIME_DIR", dir, 1);
}

// ---- Mock items -----------------------------------------------------------
typedef struct { sd_bus* b; const char *id, *name, *cat; char title[32]; bool fail, bad_pix; int gets, activated, deep, toggled; char events[512], token[16]; } Mock;
static Mock mocks[4];
static int nmocks;
static sd_bus* foreign;

static void pump(int ms) {
	for (double end = now_ms() + ms; now_ms() < end;) {
		loop_iterate(2);
		for (int i = 0; i < nmocks; i++)
			while (mocks[i].b && sd_bus_process(mocks[i].b, NULL) > 0) {}
		while (foreign && sd_bus_process(foreign, NULL) > 0) {}
	}
}
#define UNTIL(c) for (int _i = 0; _i < 400 && !(c); _i++) pump(5)
#define CHECK(c) do { if (!(c)) { fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static int prop(sd_bus* b, const char* path, const char* i, const char* p, sd_bus_message* m, void* ud, sd_bus_error* e) {
	Mock* k = ud;
	if (k->fail) return sd_bus_error_set(e, "org.test.Fail", "no");
	if (!strcmp(p, "Title")) return k->gets++, sd_bus_message_append(m, "s", k->title);
	if (!strcmp(p, "Id")) return sd_bus_message_append(m, "s", k->id);
	if (!strcmp(p, "Category")) return sd_bus_message_append(m, "s", k->cat);
	if (!strcmp(p, "Status")) return sd_bus_message_append(m, "s", "Active");
	if (!strcmp(p, "IconName")) return sd_bus_message_append(m, "s", k->name);
	if (!strcmp(p, "IconThemePath")) return sd_bus_message_append(m, "s", "/th");
	if (!strcmp(p, "Menu")) return sd_bus_message_append(m, "o", "/Menu");
	if (!strcmp(p, "ItemIsMenu")) return sd_bus_message_append(m, "b", 1);
	if (!strcmp(p, "ToolTip")) return sd_bus_message_append(m, "(sa(iiay)ss)", "", 0, "tip", "desc");
	return sd_bus_message_append(m, "a(iiay)", 1, k->bad_pix ? 4000 : 1, 1, 4, 255, 1, 2, 3); // IconPixmap
}
static int method(sd_bus_message* m, void* ud, sd_bus_error* e) {
	Mock* k = ud;
	const char *n = sd_bus_message_get_member(m), *s;
	if (!strcmp(n, "Activate")) k->activated++;
	if (!strcmp(n, "ProvideXdgActivationToken") && sd_bus_message_read(m, "s", &s) > 0) snprintf(k->token, sizeof k->token, "%s", s);
	return sd_bus_reply_method_return(m, NULL);
}
static const sd_bus_vtable item_vt[] = {
	SD_BUS_VTABLE_START(0),
#define P(n, t) SD_BUS_PROPERTY(n, t, prop, 0, 0)
	P("Id", "s"), P("Title", "s"), P("Category", "s"), P("Status", "s"), P("IconName", "s"), P("IconThemePath", "s"), P("Menu", "o"),
	P("ItemIsMenu", "b"), P("ToolTip", "(sa(iiay)ss)"), P("IconPixmap", "a(iiay)"),
	SD_BUS_METHOD("Activate", "ii", "", method, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("ProvideXdgActivationToken", "s", "", method, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_VTABLE_END
};
static void deep(sd_bus_message* r, int n) {
	sd_bus_message_open_container(r, 'v', "(ia{sv}av)");
	sd_bus_message_open_container(r, 'r', "ia{sv}av");
	sd_bus_message_append(r, "ia{sv}", 100 + n, 0);
	sd_bus_message_open_container(r, 'a', "v");
	if (n) deep(r, n - 1);
	for (int i = 0; i < 3; i++) sd_bus_message_close_container(r);
}
static int layout(sd_bus_message* m, void* ud, sd_bus_error* e) {
	Mock* k = ud;
	sd_bus_message* r;
	sd_bus_message_new_method_return(m, &r);
	sd_bus_message_append(r, "u", 1);
	sd_bus_message_open_container(r, 'r', "ia{sv}av");
	sd_bus_message_append(r, "ia{sv}", 0, 0);
	if (k->deep) {
		sd_bus_message_open_container(r, 'a', "v");
		deep(r, 19);
		sd_bus_message_close_container(r);
	} else sd_bus_message_append(r, "av", 4,
		"(ia{sv}av)", 1, 3, "label", "s", "_Open__x", "toggle-type", "s", "checkmark", "toggle-state", "i", 1, 0,
		"(ia{sv}av)", 2, 1, "visible", "b", 0, 0,
		"(ia{sv}av)", 3, 2, "children-display", "s", "submenu", "enabled", "b", 0, 1, "(ia{sv}av)", 4, 1, "label", "s", "kid", 0,
		"(ia{sv}av)", 0, 1, "type", "s", "separator", 0); // the root as its own child must be ignored
	sd_bus_message_close_container(r);
	int x = sd_bus_send(NULL, r, NULL);
	if (x < 0) die("mock layout failed");
	sd_bus_message_unref(r);
	return 1;
}
static int about(sd_bus_message* m, void* ud, sd_bus_error* e) { return sd_bus_reply_method_return(m, "b", 0); }
static int event(sd_bus_message* m, void* ud, sd_bus_error* e) {
	Mock* k = ud;
	int id;
	const char* s;
	sd_bus_message_read(m, "is", &id, &s);
	size_t n = strlen(k->events);
	snprintf(k->events + n, sizeof k->events - n, "%d:%s ", id, s);
	return sd_bus_reply_method_return(m, NULL);
}
static int themes(sd_bus* b, const char* path, const char* i, const char* p, sd_bus_message* m, void* ud, sd_bus_error* e) { return sd_bus_message_append(m, "as", 0); }
static const sd_bus_vtable menu_vt[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_PROPERTY("IconThemePath", "as", themes, 0, 0),
	SD_BUS_METHOD("GetLayout", "iias", "u(ia{sv}av)", layout, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("AboutToShow", "i", "b", about, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("Event", "isvu", "", event, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_VTABLE_END
};
static sd_bus* connect_bus(void) {
	sd_bus* b = NULL;
	if (sd_bus_new(&b) < 0 || sd_bus_set_address(b, addr) < 0 || sd_bus_set_bus_client(b, 1) < 0 || sd_bus_start(b) < 0) die("mock cannot connect");
	return b;
}
static int nop(sd_bus_message* m, void* ud, sd_bus_error* e) { return 0; }
static Mock* mock(const char* id, const char* cat, const char* name, const char* svc) {
	Mock* k = &mocks[nmocks++];
	*k = (Mock) {.b = connect_bus(), .id = id, .cat = cat, .name = name, .title = "one"};
	sd_bus_add_object_vtable(k->b, NULL, "/StatusNotifierItem", "org.kde.StatusNotifierItem", item_vt, k);
	sd_bus_add_object_vtable(k->b, NULL, "/Menu", "com.canonical.dbusmenu", menu_vt, k);
	sd_bus_request_name_async(k->b, NULL, svc, 0, nop, NULL);
	return k;
}
static void announce(Mock* k, const char* svc) {
	sd_bus_call_method_async(k->b, NULL, "org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher", "org.kde.StatusNotifierWatcher", "RegisterStatusNotifierItem", nop, NULL, "s", svc);
}
static void prop_changed(Mock* k, bool invalidate) {
	const char* i = "org.kde.StatusNotifierItem";
	if (invalidate) sd_bus_emit_signal(k->b, "/StatusNotifierItem", "org.freedesktop.DBus.Properties", "PropertiesChanged", "sa{sv}as", i, 0, 1, "Title");
	else sd_bus_emit_signal(k->b, "/StatusNotifierItem", "org.freedesktop.DBus.Properties", "PropertiesChanged", "sa{sv}as", i, 1, "Title", "s", k->title, 0);
}

static char* str(QObj* o, const char* p) { // never freed before the next four calls
	static char buf[4][256];
	static int n;
	JSValue v = o ? obj_get(o, p) : JS_UNDEFINED;
	char* s = js_cstr(v);
	n = (n + 1) % 4;
	snprintf(buf[n], sizeof buf[n], "%s", s);
	free(s);
	JS_FreeValue(js, v);
	return buf[n];
}
#define IS(o, p, v) CHECK(!strcmp(str(o, p), v))
static QObj* obj(QObj* o, const char* p) {
	JSValue v = o ? obj_get(o, p) : JS_UNDEFINED;
	QObj* r = js_obj(v);
	JS_FreeValue(js, v);
	return r;
}

static BusObj* suicidal;
static int after_free;
static void die_prop(void* ud, const char* n, sd_bus_message* m) {
	if (!suicidal) { after_free++; return; }
	busobj_free(suicidal);
	suicidal = NULL;
}
static void die_ready(void* ud, bool ok) { after_free++; }

int main(void) {
	start_bus();
	loop_init();
	engine_init();
	reg_tray();
	foreign = connect_bus();
	sd_bus_request_name_async(foreign, NULL, "org.kde.StatusNotifierWatcher", 0, nop, NULL);
	pump(100);

	TypeDef* t = type_find("Quickshell.Services.SystemTray", "SystemTray");
	TypeDef* to = type_find("Quickshell", "QsMenuOpener");
	if (!t || !to) die("types are not registered");
	QObj* items = obj(singleton(t), "items");
	CHECK(items);
	Mock* a = mock("alpha", "Communications", "mail", "org.test.A");
	Mock* b = mock("beta", "Hardware", "", "org.test.B");
	Mock* c = mock("gone", "Hardware", "x", "org.test.C");
	Mock* d = mock("delta", "Hardware", "", "org.test.D");
	c->fail = true;
	d->bad_pix = true;
	pump(100);
	announce(a, "org.test.A");
	pump(100);
	CHECK(model_count(items) == 0); // host only: the foreign watcher knows no items

	// the other watcher leaves: ours takes over
	foreign = sd_bus_flush_close_unref(foreign);
	pump(150);
	announce(a, "org.test.A");
	announce(b, "org.test.B");
	announce(c, "org.test.C");
	announce(d, "org.test.D");
	UNTIL(model_count(items) == 3);
	pump(50);
	CHECK(model_count(items) == 3); // C's GetAll fails, so it never shows up
	QObj *A = NULL, *B = NULL, *D = NULL;
	for (int i = 0; i < model_count(items); i++) {
		QObj* o = model_at(items, i);
		const char* id = str(o, "id");
		if (!strcmp(id, "alpha")) A = o;
		if (!strcmp(id, "beta")) B = o;
		if (!strcmp(id, "delta")) D = o;
	}
	if (!A || !B || !D) die("items missing");
	IS(A, "icon", "image://icon/mail?path=/th");
	CHECK(starts_with(str(B, "icon"), "image://qspixmap/"));
	IS(D, "icon", "");
	IS(A, "status", "1");
	IS(A, "category", "3");
	IS(A, "tooltipTitle", "tip");
	IS(A, "tooltipDescription", "desc");
	IS(A, "hasMenu", "true");
	IS(A, "onlyMenu", "true");

	// same path and interface: only the sender tells A and B apart
	strcpy(a->title, "two");
	prop_changed(a, false);
	UNTIL(!strcmp(str(A, "title"), "two"));
	IS(A, "title", "two");
	IS(B, "title", "one");
	strcpy(a->title, "three");
	int gets = a->gets;
	prop_changed(a, true);
	UNTIL(!strcmp(str(A, "title"), "three"));
	IS(A, "title", "three");
	CHECK(a->gets == gets + 1);
	strcpy(a->title, "four");
	sd_bus_emit_signal(a->b, "/StatusNotifierItem", "org.kde.StatusNotifierItem", "NewTitle", NULL);
	UNTIL(!strcmp(str(A, "title"), "four"));
	IS(A, "title", "four");
	sd_bus_emit_signal(a->b, "/StatusNotifierItem", "org.kde.StatusNotifierItem", "NewStatus", "s", "NeedsAttention");
	UNTIL(!strcmp(str(A, "status"), "2"));
	IS(A, "status", "2");
	IS(B, "status", "1");

	JSValue f = obj_get(A, "activate");
	JSValue self = obj_js(A);
	JS_FreeValue(js, js_callv(f, self, 0, NULL));
	JS_FreeValue(js, f);
	JS_FreeValue(js, self);
	UNTIL(a->activated);
	CHECK(a->activated == 1);

	// menus
	QObj* op = obj_new(to, NULL);
	CHECK(obj_set(op, "menu", obj_js(obj(A, "menu"))));
	UNTIL(model_count(obj(op, "children")) == 2);
	pump(50);
	QObj* kids = obj(op, "children");
	CHECK(model_count(kids) == 2); // one hidden, one cyclic
	QObj *k1 = model_at(kids, 0), *k3 = model_at(kids, 1);
	if (!k1 || !k3) die("menu items missing");
	IS(k1, "text", "Open_x");
	IS(k1, "buttonType", "1");
	IS(k1, "checkState", "2");
	IS(k3, "hasChildren", "true");
	IS(k3, "enabled", "false");
	menu_trigger(k1);
	QObj* sub = obj_new(to, NULL);
	obj_set(sub, "menu", obj_js(k3));
	CHECK(model_count(obj(sub, "children")) == 1);
	IS(model_at(obj(sub, "children"), 0), "text", "kid");
	obj_destroy(sub);
	sd_bus_emit_signal(a->b, "/Menu", "com.canonical.dbusmenu", "ItemsPropertiesUpdated", "a(ia{sv})a(ias)", 2, 1, 1, "toggle-state", "i", 0, 2, 1, "visible", "b", 1, 1, 3, 1, "enabled");
	UNTIL(model_count(kids) == 3);
	pump(20);
	CHECK(model_count(kids) == 3);
	IS(k1, "checkState", "0");
	IS(k1, "buttonType", "1");
	IS(k3, "enabled", "true");
	a->deep = 1;
	sd_bus_emit_signal(a->b, "/Menu", "com.canonical.dbusmenu", "LayoutUpdated", "ui", 2, 0);
	UNTIL(model_count(kids) == 1);
	int levels = 0;
	for (QObj* m = kids; m && model_count(m); m = menu_children(model_at(m, 0))) levels++;
	CHECK(levels == 16);
	obj_destroy(op);
	UNTIL(strstr(a->events, "0:closed"));
	CHECK(!strcmp(a->events, "0:opened 1:clicked 3:opened 3:closed 0:closed "));
	if (fails) fprintf(stderr, "events: %s\n", a->events);

	// an object freed by its own callback gets no more of them
	suicidal = busobj_new(bus_session(), "org.test.A", "/StatusNotifierItem", "org.kde.StatusNotifierItem", die_prop, die_ready, NULL);
	UNTIL(!suicidal);
	pump(50);
	CHECK(!suicidal && !after_free);

	// a peer leaves, then the whole bus
	b->b = sd_bus_flush_close_unref(b->b);
	UNTIL(model_count(items) == 2);
	CHECK(model_count(items) == 2);
	kill(daemon_pid, SIGKILL);
	waitpid(daemon_pid, NULL, 0);
	daemon_pid = 0;
	UNTIL(model_count(items) == 0);
	CHECK(model_count(items) == 0);
	CHECK(!bus_session());
	struct timespec c0, c1;
	clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &c0);
	double end = now_ms() + 300;
	while (now_ms() < end) loop_iterate(50);
	clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &c1);
	CHECK((double) (c1.tv_sec - c0.tv_sec) * 1e3 + (double) (c1.tv_nsec - c0.tv_nsec) / 1e6 < 100);
	for (int i = 0; i < nmocks; i++) sd_bus_unref(mocks[i].b);
	engine_shutdown();
	printf("test_dbus_tray: %s\n", fails ? "FAILED" : "ok");
	fflush(stdout);
	return fails != 0;
}
