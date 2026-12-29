// What other programs send must neither hang the shell nor grow it without bound. Needs a private bus: tests/private.sh.
// test_limits [NAME]: every case in a process of its own, or only the named one.
#include "../src/dbus.h"
#include "../src/engine_int.h"
#include "../src/loop.h"
#include "../src/modules.h"
#include "../src/shared.h"
#include <malloc.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

void reg_menu(void);
static int fails;
static const char* now_in;
#define CHECK(c, ...) do { if (!(c)) fails++, printf("FAIL %s:%d: %s ", now_in, __LINE__, #c), printf(" " __VA_ARGS__), puts(""); } while (0)
static void die(const char* s) { printf("FAIL %s: %s\n", now_in, s), exit(1); }
static void on_alarm(int s) {
	(void) !write(1, "FAIL ", 5), (void) !write(1, now_in, strlen(now_in)), (void) !write(1, ": stuck\n", 8);
	_exit(1);
}
#ifdef __SANITIZE_ADDRESS__
enum { MS = 3000 };
size_t __sanitizer_get_current_allocated_bytes(void);
static double live(void) { return (double) __sanitizer_get_current_allocated_bytes() / (1 << 20); } // MiB
#else
enum { MS = 1000 };
static double live(void) { struct mallinfo2 m = mallinfo2(); return (double) (m.uordblks + m.hblkhd) / (1 << 20); }
#endif

static sd_bus* peer;
static double longest; // loop iteration, ms of CPU time: the machine may be busy with other things
static double cpu_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
	return (double) t.tv_sec * 1e3 + (double) t.tv_nsec / 1e6;
}
static void pump(int ms) {
	for (double end = now_ms() + ms; now_ms() < end;) {
		double t = cpu_ms();
		loop_iterate(1);
		longest = MAX(longest, cpu_ms() - t);
		while (peer && sd_bus_process(peer, NULL) > 0) {}
	}
}
#define UNTIL(c) ({ for (double e_ = now_ms() + 20000; !(c) && now_ms() < e_;) pump(1); (c); })
static void connect_peer(void) {
	if (sd_bus_new(&peer) < 0 || sd_bus_set_address(peer, getenv("DBUS_SESSION_BUS_ADDRESS")) < 0 || sd_bus_set_bus_client(peer, 1) < 0 || sd_bus_start(peer) < 0) die("cannot connect");
}
static const char* at(const char* name) {
	static char p[256];
	snprintf(p, sizeof p, "%s/%s", getenv("XDG_RUNTIME_DIR"), name);
	return p;
}
static QObj* load(const char* qml) {
	char *p = xstrdup(at("limits.qml")), *e = NULL;
	if (write_file(p, qml, strlen(qml), false)) die("cannot write the QML file");
	Doc* d = doc_load(p, &e);
	QObj* o = d ? comp_create(&d->root, NULL, NULL, NULL, JS_UNDEFINED, &e) : NULL;
	if (!o) die(e ? e : "load failed");
	free(p);
	return o;
}
#define NAME "org.freedesktop.Notifications"
#define PATH "/org/freedesktop/Notifications"
static QObj *server, *tracked;
static void serve_notes(void) {
	server = load("import Quickshell.Services.Notifications\nNotificationServer { actionsSupported: true; onNotification: n => n.tracked = true }\n");
	pump(300);
	tracked = slot_obj(server, slot_find(server, "trackedNotifications"));
}

// ---- A client that does not check what it sends ---------------------------
static Buf wire;
static size_t w0; // start of the message
static void pad(size_t n) { while ((wire.n - w0) % n) buf_putc(&wire, 0); }
static void u32(uint32_t v) { pad(4), buf_add(&wire, (char*) &v, 4); }
static void str(const char* s) { u32((uint32_t) strlen(s)), buf_add(&wire, s, strlen(s) + 1); }
static void sig(const char* s) { buf_putc(&wire, (char) strlen(s)), buf_add(&wire, s, strlen(s) + 1); }
static size_t open_len(size_t align) { u32(0); size_t a = wire.n; pad(align); return a; }
static void close_len(size_t a, size_t align) {
	size_t from = a + (align - (a - w0) % align) % align;
	uint32_t n = (uint32_t) (wire.n - from);
	memcpy(wire.d + a - 4, &n, 4);
}
static void field(int k, char type, const char* v) {
	pad(8), buf_putc(&wire, (char) k), sig((char[]) {type, 0});
	type == 'g' ? sig(v) : str(v);
}
static size_t body;
static void begin(uint32_t serial, const char* dest, const char* path, const char* member, const char* s) {
	w0 = wire.n;
	buf_add(&wire, "l\1\0\1", 4), u32(0), u32(serial);
	size_t a = open_len(8);
	field(1, 'o', path), field(2, 's', dest), field(3, 's', member), field(6, 's', dest);
	if (*s) field(8, 'g', s);
	close_len(a, 8);
	pad(8);
	body = wire.n;
}
static void end(void) { uint32_t n = (uint32_t) (wire.n - body); memcpy(wire.d + w0 + 4, &n, 4); }
static void post(int fd) {
	for (size_t i = 0; i < wire.n;) {
		ssize_t r = write(fd, wire.d + i, wire.n - i);
		if (r <= 0) die("the bus hung up");
		i += (size_t) r;
	}
	wire.n = 0;
}
static int raw_bus(void) {
	const char* p = strstr(getenv("DBUS_SESSION_BUS_ADDRESS"), "path=");
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	if (!p || strcspn(p + 5, ",;") >= sizeof a.sun_path) die("unexpected bus address");
	memcpy(a.sun_path, p + 5, strcspn(p + 5, ",;"));
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (connect(fd, (struct sockaddr*) &a, sizeof a)) die("cannot connect");
	char uid[16], b[256];
	buf_putc(&wire, 0), buf_puts(&wire, "AUTH EXTERNAL ");
	snprintf(uid, sizeof uid, "%u", getuid());
	for (char* c = uid; *c; c++) buf_printf(&wire, "%02x", *c);
	buf_puts(&wire, "\r\n");
	post(fd);
	if (read(fd, b, sizeof b) < 3 || memcmp(b, "OK ", 3)) die("the bus refused us");
	buf_puts(&wire, "BEGIN\r\n");
	begin(1, "org.freedesktop.DBus", "/org/freedesktop/DBus", "Hello", ""), end();
	post(fd);
	return fd;
}
static uint32_t answer(int fd, uint32_t serial, int ms) { // the id in the reply to `serial`, 0 when there is none
	static Buf in;
	for (double e = now_ms() + ms; now_ms() < e;) {
		char b[4096];
		pump(1);
		ssize_t r = recv(fd, b, sizeof b, MSG_DONTWAIT);
		if (r > 0) buf_add(&in, b, (size_t) r);
		for (;;) {
			uint32_t h[4];
			if (in.n < 16) break;
			memcpy(h, in.d, 16);
			size_t head = 16 + ((h[3] + 7) & ~7u), n = head + h[1];
			if (in.n < n) break;
			uint32_t id = 0;
			bool mine = in.d[1] == 2 && h[1] == 4;
			for (size_t i = 16; mine && i + 8 <= 16 + h[3]; i += 8) // reply serial: field 5
				if (!memcmp(in.d + i, "\5\1u", 4) && !memcmp(in.d + i + 4, &serial, 4)) memcpy(&id, in.d + head, 4);
			memmove(in.d, in.d + n, in.n -= n);
			if (id) return id;
		}
	}
	return 0;
}
static size_t hints_open;
static void raw_notify(uint32_t serial) { // up to the hints
	begin(serial, NAME, PATH, "Notify", "susssasa{sv}i");
	str("raw"), u32(0), str(""), str("s"), str("b");
	close_len(open_len(4), 4);
	hints_open = open_len(8);
}
static void raw_done(void) { close_len(hints_open, 8), u32(0), end(); }
#define BAD "\xef\xb7\x90" // U+FDD0: the daemon forwards it, sd-bus refuses it

static void t_noncharacter(void) {
	serve_notes();
	int fd = raw_bus();
	raw_notify(2), pad(8), str("x"), sig("a{sy}");
	size_t a = open_len(8);
	for (int i = 0; i < 66000; i++) {
		char k[16];
		snprintf(k, sizeof k, "k%d", i);
		pad(8), str(k), buf_putc(&wire, 1);
	}
	pad(8), str(BAD), buf_putc(&wire, 1);
	close_len(a, 8), raw_done();
	raw_notify(3), raw_done();
	post(fd);
	CHECK(answer(fd, 3, 15000));
	CHECK(longest < MS, "%.0f ms", longest);
	// the same in a list, with a string that is slow to check
	longest = 0;
	char* big = xmalloc((1 << 20) + 4);
	memset(big, 'x', 1 << 20), strcpy(big + (1 << 20), BAD);
	raw_notify(4), pad(8), str("x"), sig("as");
	a = open_len(4), str(big), close_len(a, 4), raw_done();
	raw_notify(5), raw_done();
	post(fd);
	CHECK(answer(fd, 5, 15000));
	CHECK(longest < 1000, "%.0f ms", longest);
	free(big), close(fd);
}

// ---- Notifications --------------------------------------------------------
static uint32_t got_id;
static int on_id(sd_bus_message* m, void* ud, sd_bus_error* e) {
	if (sd_bus_message_read(m, "u", &got_id) <= 0) got_id = UINT32_MAX;
	return 0;
}
static sd_bus_message* note_begin(uint32_t replaces, const char* summary) { // up to the actions
	sd_bus_message* m = NULL;
	sd_bus_message_new_method_call(peer, &m, NAME, PATH, NAME, "Notify");
	sd_bus_message_append(m, "susss", "app", replaces, "", summary, "body");
	return m;
}
static uint32_t note_send(sd_bus_message* m) { // with the hints complete
	sd_bus_message_close_container(m), sd_bus_message_append(m, "i", 0);
	got_id = 0;
	if (sd_bus_call_async(peer, NULL, m, on_id, NULL, 0) < 0) die("cannot send");
	sd_bus_message_unref(m);
	if (!UNTIL(got_id) || got_id == UINT32_MAX) die("no reply");
	return got_id;
}
static uint32_t notify(uint32_t replaces, const char* summary, const void* d, size_t n, bool text) {
	sd_bus_message* m = note_begin(replaces, summary);
	sd_bus_message_append(m, "as", 2, "default", "Open");
	sd_bus_message_open_container(m, 'a', "{sv}");
	if (!text) sd_bus_message_append(m, "{sv}", "urgency", "y", 2);
	if (d) {
		sd_bus_message_open_container(m, 'e', "sv"), sd_bus_message_append(m, "s", "blob"), sd_bus_message_open_container(m, 'v', text ? "as" : "ay");
		if (text) sd_bus_message_append(m, "as", 1, d);
		else sd_bus_message_append_array(m, 'y', d, n);
		sd_bus_message_close_container(m), sd_bus_message_close_container(m);
	}
	for (int i = 0; text && i < 20; i++) sd_bus_message_append(m, "{sv}", (char[]) {'k', (char) ('a' + i), 0}, "i", i);
	if (text) sd_bus_message_append(m, "{sv}", "urgency", "y", 2); // the last one
	return note_send(m);
}
static uint32_t notify_actions(uint32_t replaces, int n, const char* text) { // n strings
	sd_bus_message* m = note_begin(replaces, "actions");
	sd_bus_message_open_container(m, 'a', "s");
	for (int i = 0; i < n; i++) sd_bus_message_append(m, "s", i % 2 ? text : "id");
	sd_bus_message_close_container(m), sd_bus_message_open_container(m, 'a', "{sv}");
	return note_send(m);
}
static bool has_blob(int i) {
	JSValue h = obj_get(model_at(tracked, i), "hints"), b = js_prop(h, "blob");
	bool r = !JS_IsUndefined(b);
	JS_FreeValue(js, b), JS_FreeValue(js, h);
	return r;
}
static void drop_notes(void) {
	while (model_count(tracked)) {
		JSValue f = obj_get(model_at(tracked, 0), "dismiss");
		JS_FreeValue(js, js_callv(f, JS_UNDEFINED, 0, NULL)), JS_FreeValue(js, f);
	}
	pump(50);
}
static void t_notifications(void) {
	enum { BIG = 16 << 20 };
	serve_notes(), connect_peer();
	char* d = xmalloc(BIG + 1);
	memset(d, 'x', BIG), d[BIG] = 0;
	notify(0, "first", NULL, 0, false), drop_notes();
	double base = live();
	for (int text = 0; text < 2; text++) {
		for (int i = 0; i < 20; i++) notify(0, "summary", d, BIG, text);
		CHECK(model_count(tracked) == 20, "%d", model_count(tracked));
		CHECK(has_blob(0) && !has_blob(19));
		for (int n = BIG / 2; n >= 64; n /= 2) notify(0, "summary", d + BIG - n, (size_t) n, text); // the rest of the room
		notify(0, "summary", NULL, 0, text);
		CHECK(live() - base < 270, "%.0f MiB", live() - base);
		QObj* n = model_at(tracked, model_count(tracked) - 1); // what matters is still there
		CHECK(!strcmp(str_c(n->v[slot_find(n, "summary")].s), "summary") && !strcmp(str_c(n->v[slot_find(n, "body")].s), "body"));
		CHECK(n->v[slot_find(n, "urgency")].i == 2, "%d", n->v[slot_find(n, "urgency")].i);
		drop_notes();
		CHECK(live() - base < 8, "%.0f MiB", live() - base);
	}
	uint32_t id = notify(0, "again", d, BIG, false); // all of it was given back, also by replacing
	for (int i = 0; i < 20; i++) notify(id, "again", d, BIG, false);
	CHECK(model_count(tracked) == 1 && has_blob(0));
	drop_notes();
	enum { N = 80 }; // 4 MiB of actions each
	uint32_t ids[N];
	d[60000] = 0;
	for (int i = 0; i < N; i++) ids[i] = notify_actions(0, 128, d);
	CHECK(live() - base < 270, "%.0f MiB", live() - base);
	for (int i = 0; i < N; i++) notify_actions(ids[i], 1, NULL); // malformed: the old ones stay, and stay counted
	d[60000] = 'x';
	for (int i = 0; i < 5; i++) notify(0, "summary", d, BIG, false);
	CHECK(model_count(tracked) == N + 5 && live() - base < 270, "%.0f MiB", live() - base);
	drop_notes(), free(d);
	CHECK(live() - base < 8, "%.0f MiB", live() - base);
}

// ---- Menus ----------------------------------------------------------------
enum { ITEMS = 2000 };
static int hidden; // item that layouts call invisible
static int on_layout(sd_bus_message* m, void* ud, sd_bus_error* e) {
	sd_bus_message* r = NULL;
	int top = 0;
	sd_bus_message_read(m, "i", &top);
	sd_bus_message_new_method_return(m, &r);
	sd_bus_message_append(r, "u", 1), sd_bus_message_open_container(r, 'r', "ia{sv}av");
	sd_bus_message_append(r, "ia{sv}", top, 1, "visible", "b", !top || top != hidden);
	sd_bus_message_open_container(r, 'a', "v");
	for (int i = 1; !top && i <= ITEMS; i++) sd_bus_message_append(r, "v", "(ia{sv}av)", i, 1, "visible", "b", i != hidden, 0);
	sd_bus_message_close_container(r), sd_bus_message_close_container(r);
	int x = sd_bus_send(NULL, r, NULL);
	sd_bus_message_unref(r);
	return x < 0 ? x : 1;
}
static int on_about(sd_bus_message* m, void* ud, sd_bus_error* e) { return sd_bus_reply_method_return(m, "b", 0); }
static int on_event(sd_bus_message* m, void* ud, sd_bus_error* e) { return sd_bus_reply_method_return(m, NULL); }
static const sd_bus_vtable menu_vt[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_METHOD("GetLayout", "iias", "u(ia{sv}av)", on_layout, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("AboutToShow", "i", "b", on_about, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("Event", "isvu", "", on_event, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_VTABLE_END
};
static QObj *opener, *kids;
static void open_menu(void) {
	const char* name;
	connect_peer();
	sd_bus_add_object_vtable(peer, NULL, "/Menu", "com.canonical.dbusmenu", menu_vt, NULL);
	if (sd_bus_get_unique_name(peer, &name) < 0) die("no name");
	opener = obj_new(type_find("Quickshell", "QsMenuOpener"), NULL);
	obj_set(opener, "menu", obj_js(dbusmenu_new(opener, name, "/Menu")));
	kids = NULL;
	if (!UNTIL((kids = slot_obj(opener, slot_find(opener, "children"))) && model_count(kids) == ITEMS)) die("no menu");
	pump(50);
}
static sd_bus_message* updates(void) {
	sd_bus_message* m = NULL;
	sd_bus_message_new_signal(peer, &m, "/Menu", "com.canonical.dbusmenu", "ItemsPropertiesUpdated");
	sd_bus_message_open_container(m, 'a', "(ia{sv})");
	return m;
}
static void send_updates(sd_bus_message* m, bool whole) {
	sd_bus_message_close_container(m);
	if (whole) sd_bus_message_append(m, "a(ias)", 0);
	if (sd_bus_send(peer, m, NULL) < 0) die("cannot send");
	sd_bus_message_unref(m);
}
static void t_menu_visible(void) {
	open_menu();
	QObj *second = model_at(kids, 1), *first = model_at(kids, 0);
	sd_bus_message* m = updates();
	for (int i = 0; i < 50000; i++) sd_bus_message_append(m, "(ia{sv})", i % ITEMS + 1, 1, "visible", "b", (i / ITEMS + i % ITEMS + 1) % 2);
	longest = 0;
	send_updates(m, true);
	CHECK(UNTIL(model_count(kids) == ITEMS / 2), "%d", model_count(kids));
	CHECK(longest < 1000, "%.0f ms", longest);
	printf("%d changes: %.0f ms\n", 50000, longest);
	CHECK(model_at(kids, 0) == first && model_index(kids, second) < 0);
	m = updates();
	sd_bus_message_append(m, "(ia{sv})", 2, 1, "visible", "b", 1);
	send_updates(m, true);
	CHECK(UNTIL(model_index(kids, second) == 1));
	m = updates(); // a message that ends too early
	sd_bus_message_append(m, "(ia{sv})", 2, 1, "visible", "b", 0);
	send_updates(m, false);
	CHECK(UNTIL(model_index(kids, second) < 0));
	hidden = 1; // layouts: of everything, then of one item
	sd_bus_emit_signal(peer, "/Menu", "com.canonical.dbusmenu", "LayoutUpdated", "ui", 2, 0);
	CHECK(UNTIL(model_count(kids) == ITEMS - 1 && model_at(kids, 0) == second), "%d", model_count(kids));
	hidden = 2;
	sd_bus_emit_signal(peer, "/Menu", "com.canonical.dbusmenu", "LayoutUpdated", "ui", 3, 2);
	CHECK(UNTIL(model_index(kids, second) < 0), "%d", model_count(kids));
	obj_destroy(opener);
}
static void icon(int id, const char* d, size_t n) {
	sd_bus_message* m = updates();
	sd_bus_message_open_container(m, 'r', "ia{sv}"), sd_bus_message_append(m, "i", id), sd_bus_message_open_container(m, 'a', "{sv}");
	sd_bus_message_open_container(m, 'e', "sv"), sd_bus_message_append(m, "s", "icon-data"), sd_bus_message_open_container(m, 'v', "ay");
	sd_bus_message_append_array(m, 'y', d, n);
	for (int i = 0; i < 4; i++) sd_bus_message_close_container(m);
	send_updates(m, true);
	pump(5);
}
static const char* icon_of(int i) { QObj* o = model_at(kids, i); return str_c(o->v[slot_find(o, "icon")].s); }
static void t_menu_icons(void) {
	static const char b64[] = "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg", abc[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	enum { N = 1 << 20 };
	char* d = xcalloc(1, N);
	unsigned acc = 0, bits = 0;
	for (size_t i = 0, w = 0; b64[i]; i++) {
		acc = acc << 6 | (unsigned) (strchr(abc, b64[i]) - abc);
		if ((bits += 6) >= 8) d[w++] = (char) (acc >> (bits -= 8));
	}
	open_menu();
	icon(1, d, N);
	CHECK(UNTIL(*icon_of(0)));
	double base = live();
	for (int i = 1; i < 100; i++) icon(i + 1, d, N);
	CHECK(UNTIL(*icon_of(99)) && *icon_of(50));
	CHECK(live() - base < 8, "%.0f MiB", live() - base);
	char* was = xstrdup(icon_of(0));
	icon(1, d, N), pump(50);
	CHECK(!strcmp(icon_of(0), was)); // the same picture
	d[N - 1] = 1;
	icon(1, d, N);
	CHECK(UNTIL(strcmp(icon_of(0), was)) && *icon_of(0));
	icon(1, d, 0);
	CHECK(UNTIL(!*icon_of(0)));
	free(was), free(d);
	obj_destroy(opener);
}

static const struct { const char* name; void (*fn)(void); } cases[] = {
	{"noncharacter", t_noncharacter}, {"notifications", t_notifications}, {"menu-visible", t_menu_visible}, {"menu-icons", t_menu_icons}
};
static int run(int i) {
	now_in = cases[i].name;
	signal(SIGALRM, on_alarm), alarm(100);
	loop_init(), engine_init();
	reg_qtcore(), reg_item(), reg_image(), reg_window(), reg_qs_core(), reg_menu(), reg_notifications();
	cases[i].fn();
	if (server) obj_destroy(server);
	sd_bus_flush_close_unref(peer);
	buf_free(&wire);
	engine_shutdown();
	printf("%s: %d failed\n", now_in, fails);
	return fails != 0;
}
int main(int argc, char** argv) {
	if (!getenv("QS_PRIVATE_SWAY")) return puts("run it with tests/private.sh"), 2;
	setvbuf(stdout, NULL, _IOLBF, 0);
	int bad = 0;
	for (int i = 0; i < LEN(cases); i++) {
		if (argc > 1 && strcmp(argv[1], cases[i].name)) continue;
		pid_t p = fork();
		if (!p) exit(run(i));
		int st;
		if (waitpid(p, &st, 0) != p || st) bad++;
	}
	return bad != 0;
}
