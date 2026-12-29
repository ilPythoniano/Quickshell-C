// Greetd against a fake server in this program. Run by tests/run.sh. The connection is opened
// once per process, so every case runs in its own child, with GREETD_SOCK set to a socket in a private directory.
#include "auth.h"
#pragma GCC diagnostic ignored "-Wunused-function"
#include "host.h"
#include <errno.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#if defined(__SANITIZE_ADDRESS__)
int __sanitizer_install_malloc_and_free_hooks(void (*m)(const volatile void*, size_t), void (*f)(const volatile void*));
size_t __sanitizer_get_allocated_size(const volatile void* p);
#endif
const char* __lsan_default_suppressions(void);
const char* __lsan_default_suppressions(void) { return "leak:loop_init\n"; } // kept only inside epoll
__attribute__((weak)) void item_set_visual_parent(void* a, void* b) {}

static struct { int fails, checks; } *tally; // shared with the children
#define CHECK(c) ({ tally->checks++; if (!(c)) tally->fails++, printf("FAIL line %d: %s\n", __LINE__, #c); })
#define UNTIL(c) ({ double t_ = now_ms(); while (!(c) && now_ms() - t_ < 5000) loop_iterate(5); CHECK(c); })
#define SECRET "hunter2-\u00e9\U0001F600\"\\\n"
#define SECRET_JSON "hunter2-\u00e9\U0001F600\\\"\\\\\\u000a"
enum { REPLY_MAX = AUTH_TEXT_MAX * 6 + 1024 }; // as in qs_greetd.c

// ---- Freed blocks ---------------------------------------------------------
static volatile int leaked;
static volatile bool watching;
#if defined(__SANITIZE_ADDRESS__)
static void on_malloc(const volatile void* p, size_t n) {}
static void on_free(const volatile void* p) { // the block is still readable here
	static const uint16_t wide[] = {'h', 'u', 'n', 't', 'e', 'r'};
	if (!watching || !p) return;
	watching = false;
	size_t n = __sanitizer_get_allocated_size(p);
	if (memmem((const void*) p, n, wide, sizeof wide) || memmem((const void*) p, n, "hunter", 6)) leaked++;
	watching = true;
}
#endif

// ---- Server ---------------------------------------------------------------
static char dir[] = "/tmp/test-greetd-XXXXXX", file[64], sock[64];
static int listener = -1, peer = -1;
static char rx[8 << 20]; // static: the detector looks at heap blocks
static uint32_t rx_len;
static size_t rx_got;

static int listen_on(int backlog) {
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	strcpy(a.sun_path, sock);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0 || bind(fd, (struct sockaddr*) &a, sizeof a) || listen(fd, backlog)) exit(3);
	return fd;
}
static bool peer_accept(void) { return peer >= 0 || (peer = accept4(listener, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC)) >= 0; }
static bool frame_in(void) {
	for (;;) {
		bool head = rx_got < 4;
		size_t want = (head ? 0 : rx_len) + 4 - rx_got;
		if (!head && !want) return true;
		if (want > sizeof rx - 1) return false;
		ssize_t r = recv(peer, head ? (char*) &rx_len + rx_got : rx + rx_got - 4, want, 0);
		if (r <= 0) return false;
		rx_got += (size_t) r;
	}
}
static const char* request(void) { // the next request, "" when none comes
	rx_got = 0;
	double t0 = now_ms();
	while (!frame_in())
		if (loop_iterate(2), now_ms() - t0 > 5000) return "";
	rx[rx_len] = 0;
	return rx;
}
static bool asks(const char* want) {
	const char* got = request();
	if (!strcmp(got, want)) return true;
	printf("  got  %.300s\n  want %.300s\n", got, want);
	return false;
}
static bool quiet(void) { // no request and no end of file
	host_run(40);
	char ch;
	return recv(peer, &ch, 1, MSG_PEEK) < 0 && errno == EAGAIN;
}
static bool hung_up(void) {
	char ch;
	return recv(peer, &ch, 1, 0) == 0;
}
static void raw(const void* p, size_t n) { // in pieces when the socket is full
	for (const char* s = p; n;) {
		ssize_t r = send(peer, s, n, MSG_NOSIGNAL);
		if (r < 0 && errno != EAGAIN) return;
		if (r > 0) s += r, n -= (size_t) r;
		else loop_iterate(1);
	}
}
static size_t frame(char* out, const char* body) {
	uint32_t n = (uint32_t) strlen(body);
	memcpy(out, &n, 4);
	memcpy(out + 4, body, n);
	return n + 4;
}
static void reply(const char* body) {
	char* b = xmalloc(strlen(body) + 4);
	raw(b, frame(b, body));
	free(b);
}

// ---- Client ---------------------------------------------------------------
static const char qml[] =
	"import QtQml\n"
	"import Quickshell.Services.Greetd\n"
	"QtObject {\n"
	"	id: root\n"
	"	property var log: []\n"
	"	property string mode: \"\"\n"
	"	property var g: Greetd\n"
	"	property bool available: Greetd.available\n"
	"	property int state: Greetd.state\n"
	"	property string user: Greetd.user\n"
	"	property string enums: [GreetdState.Inactive, GreetdState.Authenticating, GreetdState.ReadyToLaunch, GreetdState.Launching, GreetdState.Launched].join()\n"
	"	property string names: [0, 1, 2, 3, 4, 5].map(s => GreetdState.toString(s)).join()\n"
	"	function add(s) { log.push(s) }\n"
	"	function dump(): string { const s = log.map(s => s + \";\").join(\"\"); log = []; return s }\n"
	"	function create() { Greetd.createSession(\"bob\") }\n"
	"	function createOther() { Greetd.createSession(\"al\\\"ice\") }\n"
	"	function createEmpty() { Greetd.createSession(\"\") }\n"
	"	function cancel() { Greetd.cancelSession() }\n"
	"	function launch1() { Greetd.launch([\"sway\"]) }\n"
	"	function launch2() { Greetd.launch([\"sway\", \"-c\", \"a \\\"b\\\"\"], [\"A=1\", \"B=\\u00e9\"]) }\n"
	"	function launch3() { Greetd.launch([\"sway\"], [\"A=1\"], false) }\n"
	"	function launchText() { Greetd.launch(\"sway\") }\n"
	"	function launchBig() { Greetd.launch([\"sway\"], [\"A=\" + \"x\".repeat(3 << 20)], false) }\n"
	"	function act() { const m = mode; mode = \"\"; if (m === \"cancel\") cancel(); if (m === \"again\") { cancel(); create() } if (m === \"launch\") launch1() }\n"
	"	Component.onCompleted: {\n"
	"		Greetd.stateChanged.connect(() => add(\"s\" + Greetd.state))\n"
	"		Greetd.userChanged.connect(() => add(\"user=\" + Greetd.user))\n"
	"		Greetd.authMessage.connect((m, e, r, v) => { add(\"m:\" + m + \":\" + (e ? \"E\" : \"-\") + (r ? \"R\" : \"-\") + (v ? \"V\" : \"-\")); act() })\n"
	"		Greetd.authFailure.connect(m => { add(\"failure:\" + m); act() })\n"
	"		Greetd.readyToLaunch.connect(() => add(\"ready\"))\n"
	"		Greetd.launched.connect(() => add(\"launched\"))\n"
	"		Greetd.error.connect(m => { add(\"error:\" + m); act() })\n"
	"	}\n"
	"}\n";
static QObj* ctx;
static char *last, *logged;
static size_t nlogged;

static const char* text(const char* name) { // valid until the next call
	JSValue v = obj_get(ctx, name);
	free(last);
	last = js_cstr(v);
	JS_FreeValue(js, v);
	return last;
}
static void call(const char* name) {
	JSValue f = obj_get(ctx, name), self = obj_js(ctx), r = js_callv(f, self, 0, NULL);
	free(last);
	last = js_cstr(r);
	JS_FreeValue(js, r);
	JS_FreeValue(js, self);
	JS_FreeValue(js, f);
}
static void respond(const char* s) {
	JSValue v = js_str(s), g = obj_get(ctx, "g"), f = js_prop(g, "respond");
	watching = true;
	JS_FreeValue(js, js_callv(f, g, 1, &v));
	watching = false;
	JS_FreeValue(js, f);
	JS_FreeValue(js, g);
	JS_FreeValue(js, v); // the string itself is the script's
}
static int state(void) { return host_int(ctx, "state"); }
static bool available(void) { return !strcmp(text("available"), "true"); }
static bool log_is(const char* want) { // empties the log
	call("dump");
	if (!strcmp(last, want)) return true;
	printf("  got  %.300s\n  want %.300s\n", last, want);
	return false;
}
static bool said(const char* s) { return fflush(log_out), logged && strstr(logged, s); }
static void mode(const char* m) { obj_set(ctx, "mode", js_str(m)); }

#define CREATE "{\"type\":\"create_session\",\"username\":\"bob\"}"
#define CANCEL "{\"type\":\"cancel_session\"}"
#define ACK "{\"type\":\"post_auth_message_response\"}"
#define ANSWER(s) "{\"type\":\"post_auth_message_response\",\"response\":\"" s "\"}"
#define SUCCESS "{\"type\":\"success\"}"
#define ERROR(t, d) "{\"type\":\"error\",\"error_type\":\"" t "\",\"description\":\"" d "\"}"
#define ASK(t, m) "{\"type\":\"auth_message\",\"auth_message_type\":\"" t "\",\"auth_message\":\"" m "\"}"
#define BUSY ERROR("error", "a session is already being configured")
#define SEES(s) ({ UNTIL(state() == (s)); })

static void connected(void) { ctx = host_load(file), CHECK(available()), UNTIL(peer_accept()); }
static void begin(void) { // a session was asked for
	connected();
	call("create");
	CHECK(state() == 1 && !strcmp(text("user"), "bob"));
	CHECK(asks(CREATE));
	CHECK(log_is("user=bob;s1;"));
}
static void ready(void) { begin(), reply(SUCCESS), SEES(2), CHECK(log_is("s2;ready;")); }
static void prompted(const char* type) {
	char b[256];
	snprintf(b, sizeof b, ASK("%s", "Password: "), type);
	reply(b);
	host_run(40);
}
// The connection still works: a new session gets the reply meant for it.
static void usable(void) {
	CHECK(state() == 0 && available());
	call("create"), CHECK(asks(CREATE)), reply(SUCCESS), SEES(2);
}

// ---- Cases ----------------------------------------------------------------
static void enums(void) {
	connected();
	struct rlimit core;
	CHECK(!getrlimit(RLIMIT_CORE, &core) && core.rlim_cur == 0); // passwords pass through this process
	CHECK(!strcmp(text("enums"), "0,1,2,3,4") && !strcmp(text("names"), "Inactive,Authenticating,Ready to Launch,Launching,Launched,Invalid"));
	CHECK(state() == 0 && !strcmp(text("user"), "") && quiet());
	respond(SECRET), call("launch1"), call("cancel"), call("createEmpty");
	CHECK(quiet() && log_is("") && state() == 0);
	call("createOther"), CHECK(asks("{\"type\":\"create_session\",\"username\":\"al\\\"ice\"}"));
}
static void launch_quit(void) {
	begin(), prompted("secret"), CHECK(log_is("m:Password: :-R-;"));
	respond(SECRET);
	watching = true, CHECK(asks(ANSWER(SECRET_JSON))), watching = false;
	reply(SUCCESS), SEES(2), CHECK(log_is("s2;ready;"));
	call("launchText"), CHECK(quiet() && state() == 2);
	call("launch2"), CHECK(state() == 3);
	CHECK(asks("{\"type\":\"start_session\",\"cmd\":[\"sway\",\"-c\",\"a \\\"b\\\"\"],\"env\":[\"A=1\",\"B=\u00e9\"]}"));
	call("launch1"), CHECK(quiet() && !loop_quitting());
	reply(SUCCESS), UNTIL(loop_quitting()), CHECK(state() == 4 && log_is("s3;s4;launched;") && loop_run() == 0);
}
static void launch_defaults(void) {
	ready(), call("launch1"), CHECK(asks("{\"type\":\"start_session\",\"cmd\":[\"sway\"],\"env\":[]}"));
	reply(SUCCESS), UNTIL(loop_quitting());
}
static void launch_stay(void) {
	ready(), call("launch3"), CHECK(asks("{\"type\":\"start_session\",\"cmd\":[\"sway\"],\"env\":[\"A=1\"]}"));
	reply(SUCCESS), SEES(4), CHECK(!loop_quitting());
	close(peer), UNTIL(!available()); // expected by now, not an error
	CHECK(state() == 4 && log_is("s3;s4;launched;") && !loop_quitting() && !said("Lost the connection"));
}
static void launch_error(void) {
	ready(), call("launch1"), request(), reply(ERROR("error", "no")), SEES(0);
	CHECK(log_is("s3;error:no;s0;") && !loop_quitting());
}
static void launch_big(void) { // more than the socket holds, while the server does not read
	ready();
	double t0 = now_ms();
	call("launchBig"), CHECK(now_ms() - t0 < 3000 && state() == 3);
	host_run(40);
	const char* r = request();
	CHECK(strlen(r) == strlen("{\"type\":\"start_session\",\"cmd\":[\"sway\"],\"env\":[\"A=\"]}") + (3 << 20) && !strcmp(r + strlen(r) - 5, "xx\"]}"));
	reply(SUCCESS), SEES(4);
}
static void auth_error(void) {
	begin(), prompted("secret"), respond("hunter3"), CHECK(asks(ANSWER("hunter3")));
	call("dump");
	reply(ERROR("auth_error", "bad password")), SEES(0), CHECK(log_is("failure:bad password;s0;"));
	CHECK(asks(CANCEL)), reply(SUCCESS), usable();
}
static void auth_error_restart(void) { // the session started by the handler survives
	begin(), mode("again"), reply(ERROR("auth_error", "no")), CHECK(asks(CANCEL) && asks(CREATE));
	CHECK(state() == 1 && log_is("failure:no;s0;s1;"));
	reply(SUCCESS), reply(SUCCESS), SEES(2);
}
static void other_error(void) {
	begin(), reply(ERROR("error", "broken")), SEES(0), CHECK(log_is("error:broken;s0;") && quiet());
	usable();
}
static void prompts(void) {
	begin();
	prompted("visible"), CHECK(log_is("m:Password: :-RV;") && quiet());
	respond("bob"), CHECK(asks(ANSWER("bob")));
	prompted("info"), CHECK(log_is("m:Password: :--V;") && asks(ACK));
	respond(SECRET), CHECK(quiet()); // not asked for
	prompted("error"), CHECK(log_is("m:Password: :E-V;") && asks(ACK));
	prompted("secret"), CHECK(log_is("m:Password: :-R-;") && quiet());
	char* big = xmalloc(AUTH_SECRET_UNITS + 2);
	memset(big, 1, AUTH_SECRET_UNITS + 1), memcpy(big, "hunter", 6), big[AUTH_SECRET_UNITS + 1] = 0;
	respond(big), CHECK(quiet() && said("too long")); // the prompt still waits
	big[AUTH_SECRET_UNITS] = 0;
	respond(big), CHECK(strlen(request()) == strlen(ANSWER("hunter")) + (AUTH_SECRET_UNITS - 6) * 6);
	free(big);
	respond("again"), CHECK(quiet());
	reply(SUCCESS), SEES(2);
}
static void cancelling(void) {
	begin(), prompted("secret"), call("cancel"), CHECK(state() == 0 && asks(CANCEL));
	respond(SECRET), CHECK(quiet()), reply(SUCCESS), host_run(40), CHECK(state() == 0);
	call("dump");
	// Cancelled before the first reply: both late replies are dropped, the third counts.
	call("create"), call("cancel"), call("create"), CHECK(asks(CREATE) && asks(CANCEL) && asks(CREATE));
	prompted("secret"), reply(SUCCESS), host_run(40), CHECK(state() == 1 && log_is("s1;s0;s1;"));
	reply(SUCCESS), SEES(2);
	call("cancel"), CHECK(asks(CANCEL)), reply(SUCCESS), usable();
}
static void cancel_in_handler(void) {
	begin(), mode("cancel"), prompted("info"), CHECK(asks(CANCEL) && quiet()), reply(SUCCESS); // no answer to the message
	host_run(40), call("dump"), usable(), call("cancel"), CHECK(asks(CANCEL)), reply(SUCCESS);
	call("create"), CHECK(asks(CREATE)), mode("again"), prompted("info");
	CHECK(asks(CANCEL) && asks(CREATE) && quiet() && state() == 1);
	reply(SUCCESS), host_run(40), CHECK(state() == 1), reply(SUCCESS), SEES(2);
}
static void busy(void) {
	begin(), reply(BUSY), CHECK(asks(CANCEL) && asks(CREATE)), CHECK(state() == 1 && log_is("s0;s1;"));
	reply(SUCCESS), reply(BUSY), SEES(0); // only one retry
	CHECK(log_is("error:a session is already being configured;s0;") && quiet());
	call("create"), CHECK(asks(CREATE)), reply(BUSY), CHECK(asks(CANCEL) && asks(CREATE)); // allowed again
}
static void no_variable(void) {
	unsetenv("GREETD_SOCK");
	ctx = host_load(file);
	CHECK(!available()), call("create"), CHECK(state() == 0 && !strcmp(text("user"), "") && log_is("") && said("not available"));
}
static void no_socket(void) {
	unlink(sock);
	ctx = host_load(file);
	CHECK(!available() && said("Cannot connect")), call("create"), CHECK(state() == 0 && log_is(""));
}
static void long_path(void) {
	char p[300];
	memset(p, 'a', sizeof p), p[0] = '/', p[sizeof p - 1] = 0;
	setenv("GREETD_SOCK", p, 1);
	ctx = host_load(file);
	CHECK(!available() && said("too long"));
}
static void full_backlog(void) { // the session is created once the server has room
	close(listener), unlink(sock), listener = listen_on(0);
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	strcpy(a.sun_path, sock);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	CHECK(!connect(fd, (struct sockaddr*) &a, sizeof a));
	ctx = host_load(file);
	CHECK(available()), call("create"), CHECK(state() == 0);
	int other = accept4(listener, NULL, NULL, SOCK_CLOEXEC);
	UNTIL(peer_accept()), CHECK(asks(CREATE) && state() == 1);
	close(other), close(fd);
}
#define LOST(why) "error:" why ";s0;"
static void closing(void) {
	begin(), prompted("secret"), call("dump"), close(peer), SEES(0);
	CHECK(!available() && log_is(LOST("the connection was closed")));
	respond(SECRET), call("create"), call("launch1"), call("cancel"), host_run(20), CHECK(state() == 0 && log_is(""));
}
static void closing_in_reply(void) {
	begin(), raw("\x20\0\0\0{\"ty", 8), host_run(20), CHECK(state() == 1), close(peer), SEES(0), CHECK(log_is(LOST("the connection was closed")));
}
static void closing_after_reply(void) { // the reply still counts
	begin(), reply(SUCCESS), close(peer), SEES(0), CHECK(log_is("s2;ready;" LOST("the connection was closed")));
}
static void closing_when_ready(void) { // launch() from onError has no connection to use
	ready(), mode("launch"), close(peer), SEES(0), CHECK(log_is(LOST("the connection was closed")));
}
static void refuses_length(uint32_t n) {
	begin(), raw(&n, 4); // the length alone is enough
	UNTIL(hung_up()), CHECK(state() == 0 && !available() && log_is(LOST("the response is too long")));
}
static void length_over(void) { refuses_length(REPLY_MAX + 1); }
static void length_negative(void) { refuses_length(0xFFFFFFFF); }
static void length_limit(void) {
	begin();
	char *b = xmalloc(REPLY_MAX + 1), *body = b;
	memset(b, ' ', REPLY_MAX), b[REPLY_MAX] = 0;
	memcpy(b, SUCCESS, strlen(SUCCESS));
	reply(body), SEES(2);
	call("cancel"), CHECK(asks(CANCEL)), reply(SUCCESS), call("create"), CHECK(asks(CREATE));
	memset(b, '[', REPLY_MAX), reply(body), SEES(0), CHECK(asks(CANCEL)); // deep nesting
	free(b);
	reply(SUCCESS), usable();
}
static void malformed(void) {
	static const char* const bad[] = {"", "{", "nonsense", "null", "7", "[]", "{}", "{\"type\":7}", "{\"type\":\"other\"}", "{\"type\":\"error\"}",
		"{\"type\":\"error\",\"error_type\":\"other\"}", "{\"type\":\"auth_message\"}", ASK("other", "x"), "{\"type\":{\"toString\":1}}", "\xff\xfe", SUCCESS "x"};
	begin();
	for (int i = 0; i < LEN(bad); i++) {
		reply(bad[i]), SEES(0), CHECK(asks(CANCEL) && available());
		CHECK(log_is("s0;"));
		reply(SUCCESS), call("create"), CHECK(asks(CREATE) && log_is("s1;"));
	}
	reply("{\"type\":\"auth_message\",\"auth_message_type\":\"info\",\"auth_message\":[1]}"), CHECK(asks(ACK) && log_is("m::--V;"));
	reply(SUCCESS), SEES(2);
}
static void unasked(void) {
	connected(), reply(SUCCESS), reply(ASK("secret", "x")), reply(ERROR("auth_error", "x")), host_run(60);
	CHECK(state() == 0 && log_is("") && quiet());
	respond(SECRET), CHECK(quiet());
	call("create"), CHECK(asks(CREATE)), prompted("secret"), call("dump");
	reply(SUCCESS), SEES(0), CHECK(log_is("s0;") && asks(CANCEL)); // not a success before the user has answered
}
static void partial(void) {
	begin();
	char b[1024];
	size_t n = frame(b, ASK("info", "one"));
	for (size_t i = 0; i < n; i++) raw(b + i, 1), CHECK(log_is("")), loop_iterate(2);
	CHECK(log_is("m:one:--V;") && asks(ACK));
	n = frame(b, ASK("visible", "two")); // an answer already on its way, then a dropped one and a cut one
	raw(b, n), host_run(20), CHECK(log_is("m:two:-RV;")), call("cancel"), call("create");
	CHECK(asks(CANCEL) && asks(CREATE)), call("dump");
	n = frame(b, SUCCESS), n += frame(b + n, ASK("secret", "three"));
	raw(b, n - 3), host_run(20), CHECK(log_is("")), raw(b + n - 3, 3), host_run(40), CHECK(log_is("m:three:-R-;"));
}
static void flood(void) { // messages that ask for an answer nobody reads
	begin();
	char b[256];
	size_t n = frame(b, ASK("info", "x"));
	for (double t0 = now_ms(); state() && now_ms() - t0 < 20000;) {
		if (send(peer, b, n, MSG_NOSIGNAL) < 0 && errno != EAGAIN) break;
		loop_iterate(0);
	}
	SEES(0), CHECK(!available() && said("does not read"));
}

static void run(const char* name, void (*fn)(void)) {
	printf("- %s\n", name);
	fflush(NULL);
	pid_t pid = fork();
	if (!pid) {
		alarm(60);
		listener = listen_on(8);
		log_level = LOG_DEBUG, log_color = false, log_out = open_memstream(&logged, &nlogged);
		loop_init();
		engine_init();
		reg_qtcore();
		reg_auth();
		fn();
		CHECK(leaked == 0);
		CHECK(!said("hunter"));
		obj_destroy(ctx);
		engine_shutdown();
		free(last), fclose(log_out), free(logged);
		log_out = NULL;
		fflush(stdout);
		exit(0); // not _exit: the leak check runs here
	}
	int st = -1;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR);
	CHECK(st == 0);
	unlink(sock);
}
#define RUN(fn) run(#fn, fn)

int main(void) {
	setvbuf(stdout, NULL, _IOLBF, 0);
	tally = mmap(NULL, sizeof *tally, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (tally == MAP_FAILED || !mkdtemp(dir)) return puts("FAIL: no temporary directory"), 1;
	snprintf(file, sizeof file, "%s/Test.qml", dir), snprintf(sock, sizeof sock, "%s/greetd.sock", dir);
	setenv("GREETD_SOCK", sock, 1); // never the real one
	FILE* f = fopen(file, "w");
	fputs(qml, f);
	fclose(f);
#if defined(__SANITIZE_ADDRESS__)
	CHECK(__sanitizer_install_malloc_and_free_hooks(on_malloc, on_free));
	char* probe = xstrdup("xxhunterxx");
	watching = true;
	free(probe);
	watching = false;
	CHECK(leaked == 1); // the detector works
	leaked = 0;
#else
	CHECK(!"built without ASan: freed memory is not checked");
#endif
	RUN(enums), RUN(launch_quit), RUN(launch_defaults), RUN(launch_stay), RUN(launch_error), RUN(launch_big);
	RUN(auth_error), RUN(auth_error_restart), RUN(other_error), RUN(prompts);
	RUN(cancelling), RUN(cancel_in_handler), RUN(busy);
	RUN(no_variable), RUN(no_socket), RUN(long_path), RUN(full_backlog);
	RUN(closing), RUN(closing_in_reply), RUN(closing_after_reply), RUN(closing_when_ready);
	RUN(length_over), RUN(length_negative), RUN(length_limit), RUN(malformed), RUN(unasked), RUN(partial), RUN(flood);
	unlink(file), rmdir(dir);
	printf("%s: %d checks, %d failed\n", tally->fails ? "FAIL" : "ok test_greetd", tally->checks, tally->fails);
	return tally->fails != 0;
}
