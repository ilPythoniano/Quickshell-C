// Notification server against a client on a private bus. Everything runs twice: with notifications destroyed
// at once and at the end of the loop iteration.
#include "../src/dbus.h"
#include "../src/engine_int.h"
#include "../src/image.h"
#include "../src/loop.h"
#include "../src/modules.h"
#include "../src/shared.h"
#include <limits.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#define WEAK __attribute__((weak))
static int fails;
static bool later;
// loop_init keeps its signal source only inside epoll, where LeakSanitizer cannot see it.
const char* __lsan_default_suppressions(void);
const char* __lsan_default_suppressions(void) { return "leak:loop_init\n"; }
static void die(const char* s) { fprintf(stderr, "test_notifications: %s\n", s); exit(1); }

// ---- Stand-ins, used only while the real modules are not linked -----------
static int images, retained_calls; // registered images; both stay 0 with the real modules
WEAK void item_set_visual_parent(void* a, void* b) {}
WEAK void retain_destroy(QObj* o) { retained_calls++, later ? obj_delete_later(o) : obj_destroy(o); }
WEAK char* desktop_icon(const char* id) { return strcmp(id, "org.test.App") ? NULL : xstrdup("app-icon"); }
WEAK char* img_register(const char* p, Tex* t) { static int n; images++; return xasprintf("image://%s/%d", p, ++n); }
WEAK void img_unregister(const char* u) { images--; }
WEAK Tex* tex_new(int w, int h, TexFmt f) {
	Tex* t = xcalloc(1, sizeof *t);
	*t = (Tex) {.refs = 1, .w = w, .h = h, .stride = w * 4, .fmt = f, .px = xcalloc((size_t) h, (size_t) w * 4)};
	return t;
}
WEAK void tex_unref(Tex* t) {
	if (!--t->refs) free(t->px), free(t);
}
WEAK Tex* tex_scaled(Tex* t, int w, int h) { return tex_new(w, h, TEX_ARGB); }
WEAK Tex* tex_from_rgba(const uint8_t* p, int w, int h, int stride, bool a) { return tex_new(w, h, TEX_ARGB); }

// ---- Private bus ----------------------------------------------------------
static pid_t daemon_pid;
static char dir[64], addr[512];
static void cleanup(void) {
	if (daemon_pid > 0) kill(daemon_pid, SIGKILL);
	char p[80];
	snprintf(p, sizeof p, "%s/bus", dir), unlink(p);
	snprintf(p, sizeof p, "%s/c", dir), unlink(p);
	snprintf(p, sizeof p, "%s/N.qml", dir), unlink(p);
	rmdir(dir);
}
static void start_bus(void) {
	const char* tmp = getenv("TMPDIR");
	if (snprintf(dir, sizeof dir, "%s/qsnotifXXXXXX", tmp && strlen(tmp) < 48 ? tmp : "/tmp") < 0 || !mkdtemp(dir)) die("mkdtemp failed");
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

// ---- Client ---------------------------------------------------------------
#define NAME "org.freedesktop.Notifications"
#define PATH "/org/freedesktop/Notifications"
static sd_bus *client, *foreign;
static Buf ev;            // what the client saw, in order: "=id" "!error" "Cid:reason" "Aid:key" "Rid:text"
static uint32_t last_id;  // of the last reply
static int inflight, replies, closes;
static bool bulk;         // count only

static void pump(int ms) {
	for (double end = now_ms() + ms; now_ms() < end;) {
		loop_iterate(1);
		while (client && sd_bus_process(client, NULL) > 0) {}
		while (foreign && sd_bus_process(foreign, NULL) > 0) {}
	}
}
#define UNTIL(c) for (int _i = 0; _i < 1000 && !(c); _i++) pump(2)
#define CHECK(c) do { if (!(c)) { fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static sd_bus* connect_bus(void) {
	sd_bus* b = NULL;
	if (sd_bus_new(&b) < 0 || sd_bus_set_address(b, addr) < 0 || sd_bus_set_bus_client(b, 1) < 0 || sd_bus_start(b) < 0) die("client cannot connect");
	return b;
}
static int nop(sd_bus_message* m, void* ud, sd_bus_error* e) { return 0; }
static int on_reply(sd_bus_message* m, void* ud, sd_bus_error* e) {
	inflight--, replies++;
	const sd_bus_error* x = sd_bus_message_get_error(m);
	if (x) buf_printf(&ev, "!%s ", x->name);
	else if (sd_bus_message_read(m, "u", &last_id) > 0 && !bulk) buf_printf(&ev, "=%u ", last_id);
	return 0;
}
static int on_signal(sd_bus_message* m, void* ud, sd_bus_error* e) {
	const char *k = sd_bus_message_get_member(m), *s;
	uint32_t id, r;
	if (!strcmp(k, "NotificationClosed")) {
		if (sd_bus_message_read(m, "uu", &id, &r) <= 0) return 0;
		closes++;
		if (!bulk) buf_printf(&ev, "C%u:%u ", id, r);
	} else if (sd_bus_message_read(m, "us", &id, &s) > 0) buf_printf(&ev, "%c%u:%s ", *k == 'A' ? 'A' : 'R', id, s);
	return 0;
}
typedef void (*HintFn)(sd_bus_message* m, const void* ud);
static void notify(uint32_t replaces, const char* summary, const char* const* acts, HintFn hints, const void* ud) {
	sd_bus_message* m = NULL;
	int r = sd_bus_message_new_method_call(client, &m, NAME, PATH, NAME, "Notify");
	if (r >= 0) r = sd_bus_message_append(m, "susss", "app", replaces, "", summary, "body");
	if (r >= 0) r = sd_bus_message_append_strv(m, (char**) acts);
	if (r >= 0) r = sd_bus_message_open_container(m, 'a', "{sv}");
	if (r >= 0 && hints) hints(m, ud);
	if (r >= 0) r = sd_bus_message_close_container(m);
	if (r >= 0) r = sd_bus_message_append(m, "i", 5000);
	if (r >= 0) r = sd_bus_call_async(client, NULL, m, on_reply, NULL, 0);
	if (r < 0) die("cannot send a notification");
	sd_bus_message_unref(m);
	inflight++;
}
static void close_id(uint32_t id) { sd_bus_call_method_async(client, NULL, NAME, PATH, NAME, "CloseNotification", nop, NULL, "u", id); }
// Waits for the outstanding replies and a little longer; the events since the last call.
static const char* events(void) {
	static char out[1024];
	UNTIL(!inflight);
	if (inflight) die("no reply");
	pump(25);
	snprintf(out, sizeof out, "%s", ev.d ? ev.d : "");
	buf_free(&ev);
	ev = (Buf) {0};
	return out;
}
static const char* fmt(const char* f, ...) {
	static char out[256];
	va_list a;
	va_start(a, f);
	vsnprintf(out, sizeof out, f, a);
	va_end(a);
	return out;
}
static void same(int line, const char* what, const char* got, const char* want) {
	if (strcmp(got, want)) fails++, fprintf(stderr, "FAIL %s:%d: %s is \"%s\", expected \"%s\"\n", __FILE__, line, what, got, want);
}
#define EVENTS(...) do { const char* _e = events(); same(__LINE__, "events", _e, fmt(__VA_ARGS__)); } while (0)

// ---- QML side -------------------------------------------------------------
static const char qml[] =
	"import Quickshell.Services.Notifications\n"
	"NotificationServer {\n"
	"	property string mode: 'track'\n"
	"	property int seen: 0\n"
	"	property int order: 0\n"
	"	property var last: null\n"
	"	property string log: ''\n"
	"	property int count: trackedNotifications.values.length\n"
	"	actionsSupported: true\n"
	"	imageSupported: true\n"
	"	inlineReplySupported: true\n"
	"	extraHints: ['x-one', 'x-\\ud800']\n"
	"	onNotification: n => {\n"
	"		seen++; last = n;\n"
	"		if (mode == 'ignore') return;\n"
	"		if (mode == 'invoke') { n.actions[0].invoke(); return; }\n"
	"		n.tracked = true;\n"
	"		if (mode == 'bulk') return;\n"
	"		if (mode == 'untrack') { n.tracked = false; return; }\n"
	"		if (mode == 'dismiss') { n.dismiss(); n.dismiss(); return; }\n"
	"		if (mode == 'expire') { n.expire(); return; }\n"
	"		if (mode == 'destroy') { try { n.destroy(); } catch (e) { log += e; } n.dismiss(); return; }\n"
	"		n.closed.connect(r => { log += 'closed' + r + ' '; n.dismiss(); n.tracked = false; });\n"
	"		n.summaryChanged.connect(() => { log += n.summary + '/' + n.body + '/' + n.actions.length + ' '; if (n.summary == 'die') n.dismiss(); });\n"
	"		if (n.actions.length) n.actions[0].textChanged.connect(() => { log += 'text '; if (mode == 'renamed') n.dismiss(); });\n"
	"	}\n"
	"	function hookInsert() { trackedNotifications.objectInsertedPost.connect(o => { if (mode == 'insert') o.dismiss(); });\n"
	"		trackedNotifications.objectInsertedPre.connect(o => { if (mode == 'insertpre') o.dismiss(); }); }\n"
	"	function run(code) { return String(eval(code)); }\n"
	"}\n";
static QObj* srv_front;
static QObj* load(void) {
	char p[80], *e = NULL;
	snprintf(p, sizeof p, "%s/N.qml", dir);
	Doc* d = doc_load(p, &e);
	QObj* o = d ? comp_create(&d->root, NULL, NULL, NULL, JS_UNDEFINED, &e) : NULL;
	if (!o) die(e ? e : "load failed");
	return o;
}
static const char* run(const char* code) { // evaluates in the server's scope
	static char out[1024];
	JSValue f = obj_get(srv_front, "run"), a = js_str(code), r = js_callv(f, JS_UNDEFINED, 1, (JSValueConst*) &a);
	char* s = js_cstr(r);
	snprintf(out, sizeof out, "%s", s);
	free(s);
	JS_FreeValue(js, r), JS_FreeValue(js, a), JS_FreeValue(js, f);
	return out;
}
#define JS(code, want) same(__LINE__, code, run(code), want)
static void mode(const char* m) { obj_set(srv_front, "mode", js_str(m)); }

// ---- Hints ----------------------------------------------------------------
typedef struct { const char* key; int w, h, stride, alpha, bits, ch; size_t n; bool ok; } Img;
static void h_image(sd_bus_message* m, const void* ud) {
	const Img* i = ud;
	uint8_t* p = xcalloc(1, i->n + 1);
	sd_bus_message_open_container(m, 'e', "sv");
	sd_bus_message_append(m, "s", i->key);
	sd_bus_message_open_container(m, 'v', "(iiibiiay)");
	sd_bus_message_open_container(m, 'r', "iiibiiay");
	sd_bus_message_append(m, "iiibii", i->w, i->h, i->stride, i->alpha, i->bits, i->ch);
	sd_bus_message_append_array(m, 'y', p, i->n);
	for (int k = 0; k < 3; k++) sd_bus_message_close_container(m);
	free(p);
	sd_bus_message_append(m, "{sv}", "image-path", "s", "fallback");
}
static void h_types(sd_bus_message* m, const void* ud) { // nothing has the type it should have
	sd_bus_message_append(m, "{sv}", "urgency", "s", "Critical");
	sd_bus_message_append(m, "{sv}", "resident", "as", 1, "x");
	sd_bus_message_append(m, "{sv}", "transient", "i", 1);
	sd_bus_message_append(m, "{sv}", "action-icons", "s", "false");
	sd_bus_message_append(m, "{sv}", "desktop-entry", "(ii)", 1, 2);
	sd_bus_message_append(m, "{sv}", "image-path", "a{sv}", 1, "k", "i", 1);
	sd_bus_message_append(m, "{sv}", "image-data", "s", "not an image");
	sd_bus_message_append(m, "{sv}", "image_data", "(iiibii)", 1, 1, 4, 1, 8, 4);
	sd_bus_message_append(m, "{sv}", "icon_data", "ay", 3, 1, 2, 3);
	sd_bus_message_append(m, "{sv}", "__proto__", "s", "plain");
	sd_bus_message_append(m, "{sv}", "x-nested", "a{sv}", 1, "k", "v", "i", 7);
}
static void h_urgency(sd_bus_message* m, const void* ud) { sd_bus_message_append(m, "{sv}", "urgency", "d", -1e300); }
static void h_good(sd_bus_message* m, const void* ud) {
	sd_bus_message_append(m, "{sv}", "urgency", "y", 2);
	sd_bus_message_append(m, "{sv}", "resident", "b", 1);
	sd_bus_message_append(m, "{sv}", "desktop-entry", "s", "org.test.App");
	sd_bus_message_append(m, "{sv}", "image-path", "s", "file:///x.png");
}
static const char* const two[] = {"default", "Open", "k2", "Two", NULL};
static const char* const two_b[] = {"default", "Launch", "k2", "Two", NULL};
static const char* const reply_acts[] = {"inline-reply", "Type here", "k", "K", NULL};
static const char* const odd[] = {"default", "Open", "lonely", NULL};

// ---- Tests ----------------------------------------------------------------
static int n_live(void) { return model_count(slot_obj(srv_front, slot_find(srv_front, "trackedNotifications"))); }

static void test_takeover(void) {
	notify(0, "early", NULL, NULL, NULL); // the other server does not implement anything
	const char* e = events();
	CHECK(*e == '!');
	JS("seen", "0");
	foreign = sd_bus_flush_close_unref(foreign);
	const char *self = NULL;
	char* owner = NULL;
	CHECK(bus_session() && sd_bus_get_unique_name(bus_session(), &self) >= 0);
	for (int i = 0; i < 400 && !owner; i++) {
		sd_bus_creds* c = NULL;
		pump(5);
		if (sd_bus_get_name_creds(client, NAME, SD_BUS_CREDS_UNIQUE_NAME, &c) >= 0) {
			const char* u;
			if (sd_bus_creds_get_unique_name(c, &u) >= 0) owner = xstrdup(u);
		}
		sd_bus_creds_unref(c);
	}
	CHECK(owner && self && !strcmp(owner, self));
	free(owner);
}
static int on_strings(sd_bus_message* m, void* ud, sd_bus_error* e) {
	const char* s;
	inflight--;
	if (sd_bus_message_is_method_error(m, NULL)) buf_puts(&ev, "!");
	if (sd_bus_message_has_signature(m, "as")) sd_bus_message_enter_container(m, 'a', "s");
	while (sd_bus_message_read_basic(m, 's', &s) > 0) buf_printf(&ev, "%s,", s);
	return 0;
}
static void ask(const char* method) {
	inflight++;
	sd_bus_call_method_async(client, NULL, NAME, PATH, NAME, method, on_strings, NULL, NULL);
}
static void test_info(void) {
	ask("GetServerInformation");
	const char* e = events();
	CHECK(starts_with(e, "quickshell,quickshell,") && strstr(e, ",1.2,"));
	ask("GetCapabilities");
	EVENTS("body,actions,icon-static,inline-reply,x-one,x-\xEF\xBF\xBD,");
	run("bodySupported = false, bodyMarkupSupported = true, actionIconsSupported = true, extraHints = [], persistenceSupported = true");
	ask("GetCapabilities");
	EVENTS("persistence,actions,action-icons,icon-static,inline-reply,"); // markup needs body
	run("bodySupported = true");
	ask("GetCapabilities");
	EVENTS("persistence,body,body-markup,actions,action-icons,icon-static,inline-reply,");
	inflight++; // wrong arguments
	sd_bus_call_method_async(client, NULL, NAME, PATH, NAME, "Notify", on_reply, NULL, "s", "x");
	EVENTS("!org.freedesktop.DBus.Error.InvalidArgs ");
}
static void test_basic(void) {
	mode("track");
	notify(0, "one", two, h_good, NULL);
	uint32_t id = (events(), last_id);
	CHECK(id && n_live() == 1);
	JS("count", "1");
	JS("[last.id > 0, last.tracked, last.lastGeneration, last.expireTimeout, last.appName, last.summary, last.body].join()", "true,true,false,5000,app,one,body");
	JS("[last.urgency == NotificationUrgency.Critical, last.resident, last.transient, last.desktopEntry, last.image].join()", "true,true,false,org.test.App,file:///x.png");
	JS("last.actions.map(a => a.identifier + ':' + a.text).join()", "default:Open,k2:Two");
	JS("NotificationUrgency.toString(2) + NotificationCloseReason.toString(3)", "CriticalCloseRequested");
	// resident: an action does not close it
	run("last.actions[1].invoke()");
	EVENTS("A%u:k2 ", id);
	CHECK(n_live() == 1);
	// replaced in place, everything visible at once
	run("log = ''");
	notify(id, "uno", NULL, NULL, NULL);
	EVENTS("=%u ", id);
	JS("log", "uno/body/0 ");
	JS("[seen, count, last.resident, last.urgency, last.image, last.actions.length].join()", "1,1,false,1,,0");
	notify(id, "due", two, NULL, NULL);
	EVENTS("=%u ", id);
	run("last.actions[0].invoke()");
	EVENTS("A%u:default C%u:2 ", id, id);
	JS("[count, log].join()", "0,uno/body/0 due/body/2 closed2 ");
	// an unknown id makes a new one
	notify(id, "gone", NULL, NULL, NULL);
	events();
	CHECK(last_id && last_id != id && n_live() == 1);
	id = last_id;
	close_id(id + 1000);
	EVENTS("%s", "");
	close_id(id);
	EVENTS("C%u:3 ", id);
	CHECK(!n_live());
	// inline reply
	notify(0, "r", reply_acts, NULL, NULL);
	events();
	id = last_id;
	JS("[last.hasInlineReply, last.inlineReplyPlaceholder, last.actions.length].join()", "true,Type here,1");
	run("last.sendInlineReply('hi\\ud800\\u{1F600}')");
	EVENTS("R%u:hi\xEF\xBF\xBD\xF0\x9F\x98\x80 C%u:2 ", id, id);
	notify(0, "o", odd, NULL, NULL);
	events();
	JS("last.actions.length", "0");
	run("last.expire()");
	EVENTS("C%u:1 ", last_id);
	CHECK(!n_live());
	// using it after it was closed does nothing, whether it still exists or not
	notify(0, "late", reply_acts, NULL, NULL);
	events();
	run("{ const n = last, a = n.actions[0]; n.dismiss();"
	    " for (const f of [() => a.invoke(), () => n.sendInlineReply('x'), () => n.expire(), () => { n.tracked = true; }]) try { f(); } catch (e) {} }");
	EVENTS("C%u:2 ", last_id);
	CHECK(!n_live());
}
static void test_handlers(void) {
	static const struct { const char* mode; int reason; } t[] = {
		{"ignore", 2}, {"untrack", 2}, {"dismiss", 2}, {"expire", 1}, {"destroy", 2}, {"insert", 2}, {"insertpre", 2}
	};
	run("hookInsert()");
	for (int i = 0; i < LEN(t); i++) {
		mode(t[i].mode);
		notify(0, t[i].mode, two, NULL, NULL);
		UNTIL(!inflight);
		EVENTS("=%u C%u:%d ", last_id, last_id, t[i].reason); // the reply comes first
		if (n_live()) fails++, fprintf(stderr, "FAIL mode %s: still listed\n", t[i].mode);
		JS("last", "null");
	}
	JS("log.includes('Invalid attempt to destroy() an indestructible object')", "true"); // as in Qt: not made by QML
	mode("invoke");
	notify(0, "i", two, NULL, NULL);
	UNTIL(!inflight);
	EVENTS("A%u:default =%u C%u:2 ", last_id, last_id, last_id);
	// dismissed by handlers of its own update
	for (int i = 0; i < 2; i++) {
		mode(i ? "renamed" : "track");
		notify(0, "a", two, NULL, NULL);
		events();
		uint32_t id = last_id;
		run("log = '', last = null, gc && 0");
		JS_RunGC(rt);
		notify(id, i ? "b" : "die", i ? two_b : two, NULL, NULL);
		EVENTS("C%u:2 =%u ", id, id);
		CHECK(!n_live());
	}
	mode("track");
}
static void test_images(void) {
	static const Img t[] = {
		{"image-data", 2, 2, 8, 1, 8, 4, 16, true}, {"image_data", 2, 2, 6, 0, 8, 3, 12, true}, {"icon_data", 1, 1, 4, 1, 8, 4, 4, true},
		{"image-data", 3, 2, 12, 0, 8, 3, 24, true}, {"image-data", 3, 2, 12, 0, 8, 3, 21, true}, // padded, last row not
		{"image-data", 1500, 2, 4500, 0, 8, 3, 9000, true}, // scaled down
		{"image-data", 2, 2, 8, 1, 8, 4, 15}, {"image-data", 2, 2, 8, 1, 8, 4, 0}, {"image-data", 2, 2, 8, 1, 8, 4, 17},
		{"image-data", 2, 2, 7, 1, 8, 4, 14}, {"image-data", 2, 2, 8, 1, 16, 4, 16}, {"image-data", 2, 2, 8, 0, 8, 4, 16},
		{"image-data", 2, 2, 8, 1, 8, 3, 16}, {"image-data", 0, 2, 8, 1, 8, 4, 16}, {"image-data", 2, -2, 8, 1, 8, 4, 16},
		{"image-data", -2, -2, -8, 1, 8, 4, 16}, {"image-data", 0x40000000, 4, 0, 1, 8, 4, 0}, {"image-data", INT_MAX, INT_MAX, INT_MAX, 1, 8, 4, 16},
		{"image-data", INT_MIN, INT_MIN, INT_MIN, 1, 8, 4, 16}, {"image-data", 1, 16384, INT_MAX, 1, 8, 4, 4}, {"image-data", 2, 2, 8, 1, INT_MIN, INT_MAX, 16},
	};
	for (int i = 0; i < LEN(t); i++) {
		notify(0, "img", NULL, h_image, &t[i]);
		events();
		const char* u = run("last.image");
		if (t[i].ok ? !starts_with(u, "image://qsimage/") : strcmp(u, "image://icon/fallback") != 0) fails++, fprintf(stderr, "FAIL image %d: \"%s\"\n", i, u);
		if (i & 1) { // replaced by one without an image
			notify(last_id, "img", NULL, NULL, NULL);
			events();
			JS("last.image", "");
		}
		run("last.dismiss()");
		pump(5);
		CHECK(!images && !n_live());
	}
	notify(0, "types", two, h_types, NULL);
	events();
	JS("[last.urgency, last.resident, last.transient, last.hasActionIcons, last.desktopEntry, last.actions.length].join()", "2,false,true,false,,2");
	JS("[Object.keys(last.hints).includes('__proto__'), typeof last.hints.hasOwnProperty, last.hints['x-nested'].k, 'image-data' in last.hints].join()", "true,function,7,false");
	run("last.dismiss()");
	events();
	notify(0, "u", NULL, h_urgency, NULL);
	events();
	JS("last.urgency", "1");
	run("last.dismiss()");
	events();
}
static int64_t js_objects(void) {
	JSMemoryUsage u;
	run("last = null, log = ''");
	pump(20);
	JS_RunGC(rt);
	JS_ComputeMemoryUsage(rt, &u);
	return u.obj_count;
}
static void test_many(void) {
	static const Img im = {"image-data", 4, 4, 16, 1, 8, 4, 64, true};
	int64_t before = 0;
	mode("bulk");
	bulk = true;
	replies = closes = 0;
	QObj* server = NULL;
	int kids = 0;
	for (int round = 0; round < 2; round++) {
		for (int sent = 0; sent < 1000;) {
			for (; inflight < 50 && sent < 1000; sent++) notify(0, "bulk", two, h_image, &im);
			loop_iterate(1);
			int was = replies;
			while (sd_bus_process(client, NULL) > 0)
				if (replies != was) {
					if (last_id % 2) close_id(last_id);
					was = replies;
				}
		}
		events();
		CHECK(replies == 1000 * (round + 1) && n_live() == 500);
		CHECK(images == 500 || !retained_calls);
		server = model_at(slot_obj(srv_front, slot_find(srv_front, "trackedNotifications")), 0)->parent;
		run("trackedNotifications.values.slice().forEach(n => n.dismiss())");
		events();
		CHECK(!n_live() && !images && closes == 1000 * (round + 1));
		if (!round) kids = server->nkids, before = js_objects();
	}
	CHECK(kids == 1 && server->nkids == 1); // only the model is left
	int64_t after = js_objects();
	if (after > before + 5) fails++, fprintf(stderr, "FAIL JS objects grew from %lld to %lld\n", (long long) before, (long long) after);
	bulk = false;
	mode("track");
}
static void test_reload(void) { // a second generation takes over
	notify(0, "kept", NULL, NULL, NULL);
	events();
	uint32_t id = last_id;
	QObj* old = srv_front;
	srv_front = load();
	obj_destroy(old);
	EVENTS("%s", "");
	JS("[seen, count, last.id, last.lastGeneration].join()", fmt("1,1,%u,true", id));
	srv_front = (old = srv_front, load());
	mode("ignore");
	obj_destroy(old);
	EVENTS("C%u:2 ", id);
	CHECK(!n_live());
	mode("track");
	notify(0, "left open", two, h_image, &(Img) {"image-data", 1, 1, 4, 1, 8, 4, 4}); // for the shutdown
	events();
	CHECK(n_live() == 1);
}

static int run_all(void) {
	start_bus();
	char p[80];
	snprintf(p, sizeof p, "%s/N.qml", dir);
	if (write_file(p, qml, sizeof qml - 1, false)) die("cannot write the QML file");
	loop_init();
	engine_init();
	reg_notifications();
	client = connect_bus();
	foreign = connect_bus();
	sd_bus_match_signal_async(client, NULL, NULL, PATH, NAME, NULL, on_signal, nop, NULL);
	sd_bus_request_name_async(foreign, NULL, NAME, 0, nop, NULL);
	pump(50);
	srv_front = load();
	pump(50);
	test_takeover();
	test_info();
	test_basic();
	test_handlers();
	test_images();
	test_many();
	test_reload();
	obj_destroy(srv_front);
	pump(10);
	engine_shutdown();
	CHECK(!images);
	client = sd_bus_flush_close_unref(client);
	buf_free(&ev);
	printf("test_notifications (%s): %s\n", later ? "deferred" : "immediate", fails ? "FAILED" : "ok");
	fflush(stdout);
	return fails != 0;
}
int main(void) {
	int bad = 0;
	for (int i = 0; i < 2; i++) {
		pid_t c = fork();
		if (c < 0) die("fork failed");
		if (!c) {
			later = i;
			exit(run_all());
		}
		int st;
		if (waitpid(c, &st, 0) != c || !WIFEXITED(st) || WEXITSTATUS(st)) bad = 1;
	}
	return bad;
}
