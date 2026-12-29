// Quickshell.Io Socket and SocketServer against raw AF_UNIX peers in a private directory.
#include "host.h"
#include "../src/shared.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
__attribute__((weak)) void item_set_visual_parent(void* a, void* b) {}

static const char qml[] =
    "import QtQuick\n"
    "import Quickshell.Io\n"
    "QtObject {\n"
    "	id: root\n"
    "	property string got: ''\n"
    "	property string back: ''\n"
    "	property int conns: 0\n"
    "	property int gone: 0\n"
    "	property int errs: 0\n"
    "	property int code: -9\n"
    "	property int states: 0\n"
    "	property int actives: 0\n"
    "	property var last: null\n"
    "	signal hook(string what)\n"
    "	property SocketServer server: SocketServer {\n"
    "		path: '@/s'\n"
    "		active: true\n"
    "		onActiveChanged: root.actives++\n"
    "		handler: Socket {\n"
    "			id: k\n"
    "			parser: SplitParser { onRead: m => { root.got += m + '|'; if (m == 'ping') { k.write('po'); k.write('ng\\n'); k.flush(); } if (m == 'stay') k.connected = true; } }\n"
    "			onConnectedChanged: { if (connected) { root.conns++; root.last = k; } else root.gone++; }\n"
    "		}\n"
    "	}\n"
    "	property Socket client: Socket {\n"
    "		path: '@/s'\n"
    "		parser: SplitParser { onRead: m => root.back += m + '|' }\n"
    "		onError: e => { root.errs++; root.code = e; }\n"
    "		onConnectionStateChanged: root.states++\n"
    "	}\n"
    "	property Component plain: Component { Socket { path: '@/raw'; parser: SplitParser {} } }\n"
    "	property Component again: Component {\n"
    "		Socket {\n"
    "			id: a\n"
    "			path: '@/raw'\n"
    "			parser: SplitParser { onRead: m => { root.got += m + '|'; if (m == 'a') { a.connected = false; a.connected = true; } } }\n"
    "		}\n"
    "	}\n"
    "	property Component stubborn: Component { Socket { path: '@/late'; connected: true; onError: { root.errs++; connected = true; } } }\n"
    "	property Component eager: Component { Socket { path: '@/raw'; connected: true; Component.onCompleted: write('early') } }\n"
    "	property Component hooked: Component {\n"
    "		SocketServer {\n"
    "			path: '@/h'\n"
    "			active: true\n"
    "			handler: Socket {\n"
    "				parser: SplitParser { onRead: m => root.hook('read') }\n"
    "				onConnectedChanged: root.hook(connected ? 'up' : 'down')\n"
    "				Component.onCompleted: root.hook('completed')\n"
    "			}\n"
    "		}\n"
    "	}\n"
    "	property Component wrong: Component { SocketServer { path: '@/w'; active: true; handler: QtObject {} } }\n"
    "	property Component spare: Component { SocketServer { path: '@/x'; handler: Socket {} } }\n"
    "}\n";

static int fails, checks;
static char dir[64];
static QObj* root;
static void check_(bool ok, const char* what, int line) {
	checks++;
	if (!ok) fails++, printf("FAIL line %d: %s\n", line, what);
}
#define check(ok, what) check_(ok, what, __LINE__)
#define UNTIL(c) for (double t_ = now_ms(); !(c) && now_ms() - t_ < 5000;) loop_iterate(5)
#define EXPECT(c, what) do { UNTIL(c); check(c, what); } while (0)

static const char* at(const char* name) {
	static char b[4][128];
	static int i;
	i = (i + 1) % 4;
	snprintf(b[i], sizeof b[i], "%s/%s", dir, name);
	return b[i];
}
static QObj* child(const char* n) {
	JSValue v = obj_get(root, n);
	QObj* r = js_obj(v);
	JS_FreeValue(js, v);
	return r;
}
static bool str_is(QObj* o, const char* n, const char* want) {
	JSValue v = obj_get(o, n);
	char* s = js_cstr(v);
	bool ok = !strcmp(s, want);
	free(s);
	JS_FreeValue(js, v);
	return ok;
}
static bool yes(QObj* o, const char* n) {
	JSValue v = obj_get(o, n);
	bool b = JS_ToBool(js, v) > 0;
	JS_FreeValue(js, v);
	return b;
}
static void put(QObj* o, const char* n, bool on) { obj_set(o, n, on ? JS_TRUE : JS_FALSE); }
static void say(QObj* o, const char* d, size_t n) {
	JSValue self = obj_js(o), f = js_prop(self, "write"), a = js_strn(d, n);
	JS_FreeValue(js, js_callv(f, self, 1, &a));
	JS_FreeValue(js, a);
	JS_FreeValue(js, f);
	JS_FreeValue(js, self);
}
static QObj* make(const char* comp) {
	QObj* k = component_create(child(comp), root, NULL, JS_UNDEFINED);
	if (!k) printf("FAIL cannot create %s\n", comp), exit(1);
	return k;
}

static struct sockaddr_un addr(const char* path) {
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
	return a;
}
static int raw_listen(const char* path) {
	struct sockaddr_un a = addr(path);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	unlink(path);
	if (bind(fd, (void*) &a, sizeof a) || listen(fd, 8)) perror(path), exit(1);
	return fd;
}
static int raw_connect(const char* path) {
	struct sockaddr_un a = addr(path);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (connect(fd, (void*) &a, sizeof a)) close(fd), fd = -1;
	return fd;
}
static int raw_accept(int l) {
	int c;
	UNTIL((c = accept4(l, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC)) >= 0);
	if (c < 0) printf("FAIL nobody connected\n"), exit(1);
	return c;
}
static void raw_say(int fd, const char* s) { check(send(fd, s, strlen(s), MSG_NOSIGNAL) == (ssize_t) strlen(s), "raw send"); }
static bool raw_eof(int fd) { // discards data
	char b[4096];
	ssize_t r;
	while ((r = read(fd, b, sizeof b)) > 0) {}
	return r == 0 || errno != EAGAIN;
}
static char pat(size_t i) { return (char) ('a' + (i * 7 + i / 251 + i / 65521) % 26); }
static bool bad;
static size_t drain(int fd, size_t from, size_t mod) { // compares with the pattern
	char b[50000];
	ssize_t r = read(fd, b, sizeof b);
	for (ssize_t i = 0; i < r; i++) bad |= b[i] != pat((from + (size_t) i) % mod);
	return r > 0 ? (size_t) r : 0;
}

static QObj* victim;
static const char* on;
static int hits;
static void kill_victim(void* ud, QObj* o, int argc, JSValueConst* argv) {
	hits++;
	obj_destroy(victim);
}
static void on_hook(void* ud, QObj* o, int argc, JSValueConst* argv) {
	char* s = js_cstr(ARG(0));
	if (on && !strcmp(s, on)) {
		hits++;
		if (ud) obj_destroy(victim);
		else put(victim, "active", false);
	}
	free(s);
}
static QObj* doomed(const char* sig) { // a Socket destroyed by its own signal
	QObj* k = victim = obj_ref(make("plain"));
	obj_connect(k, sig_find(k, sig), kill_victim, NULL);
	hits = 0;
	return k;
}
static void buried(const char* what) {
	check(hits == 1 && !obj_alive(victim), what);
	obj_unref(victim);
	victim = NULL;
}

static void test_both_ways(void) {
	QObj *c = child("client"), *s = child("server");
	struct stat st;
	check(yes(s, "active") && host_int(root, "actives") == 1, "server active once loaded");
	check(!lstat(at("s"), &st) && S_ISSOCK(st.st_mode) && (st.st_mode & 07777) == 0600, "mode 0600 under umask 0");
	check(!yes(c, "connected"), "client starts disconnected");
	say(c, "lost\n", 5);
	put(c, "connected", true);
	check(yes(c, "connected") && host_int(root, "states") == 1, "connected");
	say(c, "ping\nhalf", 9);
	EXPECT(str_is(root, "back", "pong|"), "answer from the server");
	say(c, " line\n", 6);
	EXPECT(str_is(root, "got", "ping|half line|"), "lines at the server");
	obj_set(c, "path", js_str("/nowhere"));
	check(str_is(c, "path", at("s")), "path fixed while connected");
	obj_set(s, "path", js_str("/nowhere"));
	check(str_is(s, "path", at("s")), "server path fixed while active");

	// The server goes away and comes back.
	QObj* k = obj_ref(child("last"));
	put(s, "active", false);
	check(!yes(s, "active") && lstat(at("s"), &st) && errno == ENOENT, "stopping removes the file");
	EXPECT(!yes(c, "connected"), "client notices");
	check(host_int(root, "errs") == 1 && host_int(root, "code") == 1, "PeerClosedError");
	EXPECT(!obj_alive(k), "accepted socket destroyed with the server");
	obj_unref(k);
	put(c, "connected", true);
	check(!yes(c, "connected") && host_int(root, "code") == 2, "ServerNotFoundError");
	put(s, "active", true);
	put(c, "connected", true);
	check(yes(c, "connected"), "reconnected");
	obj_set(root, "got", js_str(""));
	say(c, "again\n", 6);
	EXPECT(str_is(root, "got", "again|"), "data after reconnecting");
	int gone = host_int(root, "gone");
	k = obj_ref(child("last"));
	put(c, "connected", false);
	check(!yes(c, "connected"), "disconnected at once with nothing queued");
	EXPECT(host_int(root, "gone") == gone + 1 && !obj_alive(k), "accepted socket released");
	obj_unref(k);
}
static void test_vanishing(void) {
	int conns = host_int(root, "conns"), gone = host_int(root, "gone");
	obj_set(root, "got", js_str(""));
	int a = raw_connect(at("s")), b = raw_connect(at("s"));
	raw_say(a, "full\npart");
	close(a);
	close(b);
	EXPECT(host_int(root, "gone") == gone + 2, "both clients gone");
	check(host_int(root, "conns") == conns + 2 && str_is(root, "got", "full|"), "data before the hangup kept, unfinished line dropped");

	// `connected = true` on a live accepted socket: with no path to go back to it must still be released.
	a = raw_connect(at("s"));
	raw_say(a, "stay\n");
	EXPECT(str_is(root, "got", "full|stay|"), "setup");
	QObj* k = obj_ref(child("last"));
	close(a);
	EXPECT(!obj_alive(k), "accepted socket with a pending target released");
	obj_unref(k);
	conns++;

	// No descriptors left: the client waits, the loop sleeps.
	a = raw_connect(at("s"));
	struct rlimit old, low;
	getrlimit(RLIMIT_NOFILE, &old);
	low = old;
	int f = dup(0);
	close(f);
	low.rlim_cur = (rlim_t) f;
	setrlimit(RLIMIT_NOFILE, &low);
	int spins = 0;
	for (double t = now_ms(); now_ms() - t < 700; spins++) loop_iterate(50);
	setrlimit(RLIMIT_NOFILE, &old);
	check(spins < 40 && host_int(root, "conns") == conns + 2, "EMFILE does not spin");
	EXPECT(host_int(root, "conns") == conns + 3, "accepted once descriptors are back");
	close(a);
}
static void test_writes(void) {
	int l = raw_listen(at("raw"));
	QObj* k = make("plain");
	put(k, "connected", true);
	int p = raw_accept(l);
	size_t n = 5 << 20, got = 0;
	char* d = malloc(n);
	for (size_t i = 0; i < n; i++) d[i] = pat(i);
	say(k, d, n);
	put(k, "connected", false);
	check(yes(k, "connected"), "stays connected until the queue is sent");
	say(k, "late", 4);
	for (double t = now_ms(); got < n && now_ms() - t < 20000; loop_iterate(0)) got += drain(p, got, n);
	check(got == n && !bad, "5 MiB arrive intact through partial writes");
	EXPECT(!yes(k, "connected"), "then it disconnects");
	check(raw_eof(p), "peer sees the end");
	close(p);

	// A peer that never reads.
	put(k, "connected", true);
	p = raw_accept(l);
	n = 4 << 20;
	for (int i = 0; i < 8; i++) say(k, d, n);
	int spins = 0;
	for (double t = now_ms(); now_ms() - t < 300; spins++) loop_iterate(50);
	check(spins < 40, "a stuck peer does not spin the loop");
	got = 0;
	for (double t = now_ms(), idle = t; now_ms() - t < 20000 && now_ms() - idle < 200; loop_iterate(0)) {
		size_t r = drain(p, got, n);
		got += r;
		if (r) idle = now_ms();
	}
	check(!bad && got >= 3 * n && got <= 5 * n && got % n == 0, "bounded queue drops whole messages");
	say(k, d, n);
	put(k, "connected", false);
	obj_destroy(k);
	EXPECT(raw_eof(p), "destroyed with a full queue");
	close(p);
	free(d);

	// EPIPE before the loop saw the hangup; what the peer said last is still delivered.
	QObj* c = child("client");
	obj_set(c, "path", js_str(at("raw")));
	obj_set(root, "back", js_str(""));
	put(c, "connected", true);
	p = raw_accept(l);
	raw_say(p, "bye\n");
	close(p);
	int errs = host_int(root, "errs");
	say(c, "x", 1);
	say(c, "y", 1);
	check(yes(c, "connected"), "write never emits");
	EXPECT(!yes(c, "connected"), "hangup after EPIPE");
	check(str_is(root, "back", "bye|") && host_int(root, "errs") == errs + 1 && host_int(root, "code") == 1, "last words read");

	k = make("eager");
	p = raw_accept(l);
	char b[16] = "";
	UNTIL(read(p, b, sizeof b - 1) > 0);
	check(!strcmp(b, "early"), "write from Component.onCompleted");
	obj_destroy(k);
	close(p);

	// Reconnecting inside a read handler must not carry the old tail over.
	obj_set(root, "got", js_str(""));
	k = make("again");
	put(k, "connected", true);
	p = raw_accept(l);
	raw_say(p, "a\ntail");
	int q = raw_accept(l);
	raw_say(q, "b\n");
	EXPECT(str_is(root, "got", "a|b|"), "clean buffer after reconnecting in a handler");
	check(raw_eof(p) && yes(k, "connected"), "old connection closed");
	obj_destroy(k);
	close(p);
	close(q);

	// Reconnecting from the error handler is paced.
	errs = host_int(root, "errs");
	k = make("stubborn");
	host_run(1300);
	int more = host_int(root, "errs") - errs;
	check(more >= 2 && more <= 4, "retries from onError are paced");
	q = raw_listen(at("late"));
	EXPECT(yes(k, "connected"), "connects when the server shows up");
	obj_destroy(k);
	close(q);
	close(l);
}
static void test_destruction(void) {
	int l = raw_listen(at("raw"));
	QObj* k = victim = obj_ref(make("plain"));
	JSValue v = obj_get(k, "parser");
	QObj* par = js_obj(v);
	JS_FreeValue(js, v);
	obj_connect(par, sig_find(par, "read"), kill_victim, NULL);
	hits = 0;
	put(k, "connected", true);
	int p = raw_accept(l);
	raw_say(p, "one\ntwo\n");
	UNTIL(!obj_alive(k));
	buried("destroyed while reading");
	close(p);

	k = doomed("connectedChanged");
	put(k, "connected", true);
	buried("destroyed while connecting");
	close(raw_accept(l));

	k = victim = obj_ref(make("plain"));
	put(k, "connected", true);
	p = raw_accept(l);
	obj_connect(k, sig_find(k, "connectedChanged"), kill_victim, NULL);
	hits = 0;
	put(k, "connected", false);
	buried("destroyed while disconnecting");
	close(p);

	k = doomed("error");
	put(k, "connected", true);
	p = raw_accept(l);
	close(p);
	UNTIL(!obj_alive(k));
	buried("destroyed in error after a hangup");

	k = doomed("error");
	obj_set(k, "path", js_str(at("missing")));
	put(k, "connected", true);
	buried("destroyed in error of a failed connect");
	close(l);

	static const char* const when[] = {"completed", "up", "read", "down"};
	for (int stop = 0; stop < 2; stop++)
		for (int i = 0; i < 4; i++) {
			on = NULL;
			QObj* s = victim = obj_ref(make("hooked"));
			void* ud = stop ? NULL : s;
			obj_connect(root, sig_find(root, "hook"), on_hook, ud);
			on = when[i];
			hits = 0;
			p = raw_connect(at("h"));
			raw_say(p, "one\ntwo\n");
			if (i == 3) shutdown(p, SHUT_WR);
			EXPECT(hits >= 1, when[i]);
			EXPECT(raw_eof(p), "client dropped");
			check(stop ? !yes(s, "active") : !obj_alive(s), stop ? "server stopped in a client's handler" : "server destroyed in a client's handler");
			struct stat st;
			check(lstat(at("h"), &st) && errno == ENOENT, "its file is gone");
			obj_disconnect(root, sig_find(root, "hook"), on_hook, ud);
			obj_destroy(s);
			obj_unref(s);
			close(p);
			loop_iterate(0);
		}
}
static void test_files(void) {
	struct stat st;
	QObj* s = make("spare");
	int f = open(at("x"), O_CREAT | O_WRONLY, 0644);
	check(f >= 0 && write(f, "keep", 4) == 4, "setup");
	close(f);
	put(s, "active", true);
	check(!yes(s, "active") && !lstat(at("x"), &st) && S_ISREG(st.st_mode) && st.st_size == 4, "a regular file is left alone");
	unlink(at("x"));
	int l = raw_listen(at("y"));
	check(!symlink(at("y"), at("x")), "setup");
	put(s, "active", true);
	check(!yes(s, "active") && !lstat(at("x"), &st) && S_ISLNK(st.st_mode), "a symlink is left alone");
	close(l);
	put(s, "active", true);
	check(!yes(s, "active") && !lstat(at("x"), &st) && S_ISLNK(st.st_mode), "also when it points to a stale socket");
	unlink(at("x"));

	l = raw_listen(at("x"));
	put(s, "active", true);
	check(!yes(s, "active"), "a live server keeps its path");
	f = raw_connect(at("x"));
	check(f >= 0, "and still answers");
	close(f);
	lstat(at("x"), &st);
	close(l); // as after a crash: the file stays
	f = raw_connect(at("x"));
	check(f < 0 && !lstat(at("x"), &st), "setup: stale socket");
	put(s, "active", true);
	check(yes(s, "active") && !lstat(at("x"), &st) && (st.st_mode & 07777) == 0600, "stale socket replaced");
	f = raw_connect(at("x"));
	EXPECT(s->nkids > 0 && f >= 0, "accepts after the restart");
	close(f);

	unlink(at("x"));
	l = raw_listen(at("x"));
	put(s, "active", false);
	check(!lstat(at("x"), &st), "a file that replaced ours is not removed");
	close(l);
	unlink(at("x"));

	char* deep = calloc(1, 201);
	memset(deep, 'z', 200);
	deep[0] = '/';
	obj_set(s, "path", js_str(deep));
	put(s, "active", true);
	check(!yes(s, "active"), "too long path refused");
	free(deep);
	obj_set(s, "path", js_str("rel"));
	check(yes(s, "active") && !lstat(at("rel"), &st), "relative names go to the temporary directory");
	obj_destroy(s);
	check(lstat(at("rel"), &st) && errno == ENOENT, "destruction removes the file");

	s = make("wrong");
	f = raw_connect(at("w"));
	EXPECT(raw_eof(f), "handler that is not a Socket");
	loop_iterate(0);
	close(f);
	obj_destroy(s);
}
// A reload builds the new tree while the old one still holds the socket.
static void test_reload(void) {
	QObj *a = make("hooked"), *n;
	for (int i = 0; i < 3; i++) {
		servers_reload_begin();
		n = make("hooked");
		check(yes(a, "active") && !yes(n, "active"), "the new server waits for the old one");
		obj_destroy(a);
		servers_reload_end();
		check(yes(n, "active"), "listens once the old one is gone");
		int fd = raw_connect(at("h"));
		check(fd >= 0, "the socket is there after a reload");
		if (fd >= 0) close(fd);
		for (int k = 0; k < 5; k++) loop_iterate(5);
		a = n;
	}
	servers_reload_begin(); // a configuration that does not load
	obj_destroy(make("hooked"));
	servers_reload_end();
	check(yes(a, "active"), "the old server goes on");
	obj_destroy(a);
}
int main(int argc, char** argv) {
	snprintf(dir, sizeof dir, "/tmp/qs-socket-XXXXXX");
	if (!mkdtemp(dir)) return perror(dir), 1;
	setenv("TMPDIR", dir, 1);
	FILE* f = fopen(at("Socket.qml"), "w");
	if (!f) return 1;
	for (const char* p = qml; *p; p++)
		if (*p == '@') fputs(dir, f);
		else fputc(*p, f);
	fclose(f);
	umask(0);
	setvbuf(stdout, NULL, _IOLBF, 0);
	(void) host_print_results;
	loop_init();
	engine_init();
	reg_qtcore();
	reg_qs_io();
	signal(SIGPIPE, SIG_DFL);
	root = host_load(at("Socket.qml"));
	test_both_ways();
	test_vanishing();
	test_writes();
	test_destruction();
	test_files();
	test_reload();
	obj_destroy(root);
	engine_shutdown();
	int left = 0;
	DIR* d = opendir(dir);
	for (struct dirent* e; (e = readdir(d));) {
		if (e->d_name[0] == '.') continue;
		if (!strcmp(e->d_name, "s") || !strcmp(e->d_name, "h") || !strcmp(e->d_name, "w")) left++;
		unlink(at(e->d_name));
	}
	closedir(d);
	rmdir(dir);
	check(!left, "no socket file left after shutdown");
	printf("socket: %d checks, %d failures\n", checks, fails);
	fflush(stdout);
	return fails != 0;
}
