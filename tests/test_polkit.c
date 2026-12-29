// Polkit agent against a fake Authority on a private bus. This program is also the fake helper.
#include "auth.h"
#include "dbus.h"
#include "loop.h"
#include "host.h"
#include <fcntl.h>
#include <pwd.h>
#include <sys/resource.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) fails++, printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } while (0)
#define PK "org.freedesktop.PolicyKit1"
#define SECRET "hunter2-sEcReT"
#define MARK "-cOOkie" // ends every cookie, to find them in the log
#define GHOST 3999999999u

static char self[512], helper_sock[108], helper_bin[512], qml[600];
extern const AuthTest auth_test;
const AuthTest auth_test = {.helper_socket = helper_sock, .helper_bin = helper_bin, .session = "test-session"};

__attribute__((weak)) void reg_pam(void) {}
__attribute__((weak)) void reg_greetd(void) {}
__attribute__((weak)) void retain_destroy(QObj* o) { obj_delete_later(o); }
__attribute__((weak)) void item_set_visual_parent(void* a, void* c) { (void) a, (void) c; }

// ---- Fake helper ------------------------------------------------------------
static void say(const char* s) {
	if (write(1, s, strlen(s)) != (ssize_t) strlen(s)) _exit(3);
}
static void line_in(char* s, size_t cap) {
	size_t n = 0;
	for (char c; n + 1 < cap; s[n++] = c)
		if (read(0, &c, 1) != 1) _exit(2);
		else if (c == '\n') break;
	s[n] = 0;
}
static int fake_helper(int argc, char** argv) {
	char user[256], cookie[256], got[5000], t[600];
	bool by_socket = argc == 1;
	if (by_socket) line_in(user, sizeof user);
	else snprintf(user, sizeof user, "%s", argc == 2 ? argv[1] : "too many arguments");
	line_in(cookie, sizeof cookie);
#define IS_(p) !strncmp(cookie, p, strlen(p))
	if (IS_("crash")) kill(getpid(), SIGKILL);
	if (IS_("junk")) say("HELLO\n"), pause();
	if (IS_("long")) {
		static char a[90000];
		memset(a, 'A', sizeof a);
		for (size_t n = 0; n < sizeof a;) {
			ssize_t k = write(1, a + n, sizeof a - n);
			if (k <= 0) _exit(3);
			n += (size_t) k;
		}
		pause();
	}
	if (IS_("burst")) return say("PAM_TEXT_INFO one\nPAM_ERR"), say("OR_MSG two\nSUCCESS\n"), 0;
	snprintf(t, sizeof t, "PAM_TEXT_INFO %s user=%s \\\"\\303\\251\\\"\\n\n", by_socket ? "socket" : "spawn", user);
	say(t);
	say(IS_("echo") ? "PAM_PROMPT_ECHO_ON Name: \n" : "PAM_PROMPT_ECHO_OFF Pa\\303\\237wort: \n");
	line_in(got, sizeof got);
	if (IS_("late")) kill(getpid(), SIGKILL);
	if (!strcmp(got, SECRET)) say("SUCCESS\n");
	else say("PAM_ERROR_MSG Sorry\nFAILURE\n");
	return 0;
}

// ---- Fake Authority ---------------------------------------------------------
typedef struct { sd_bus* b; char agent[64], log[4096]; } Bus;
static Bus* buses[3];
static int listener = -1;
typedef struct { char result[128]; } Ask; // "" while pending, "ok" or the error name

static int serve(sd_bus_message* m, void* ud, sd_bus_error* e) {
	(void) e;
	Bus* k = ud;
	const char* name = sd_bus_message_get_member(m);
	if (!sd_bus_message_is_method_call(m, PK ".Authority", NULL)) return 0;
	const char *kind = "", *key = "", *id = "", *a = "", *c = "";
	int r;
	if (!strcmp(name, "RegisterAuthenticationAgent")) r = sd_bus_message_read(m, "(sa{sv})ss", &kind, 1, &key, "s", &id, &a, &c);
	else r = sd_bus_message_read(m, "(sa{sv})s", &kind, 1, &key, "s", &id, &a);
	size_t n = strlen(k->log);
	snprintf(k->log + n, sizeof k->log - n, "%s %s %s=%s %s %s%s\n", name, kind, key, id, a, c, r < 0 ? " BAD" : "");
	snprintf(k->agent, sizeof k->agent, "%s", sd_bus_message_get_sender(m));
	sd_bus_reply_method_return(m, "");
	return 1;
}
static void pump(double ms) {
	double t0 = now_ms();
	do {
		for (int i = 0; i < LEN(buses); i++)
			while (buses[i] && sd_bus_process(buses[i]->b, NULL) > 0) {}
		int c = listener < 0 ? -1 : accept4(listener, NULL, NULL, SOCK_CLOEXEC);
		if (c >= 0) {
			if (!fork()) {
				dup2(c, 0), dup2(c, 1);
				execl(self, self, (char*) NULL);
				_exit(9);
			}
			close(c);
		}
		loop_iterate(2);
	} while (now_ms() - t0 < ms);
}
#define UNTIL(c) do { double t_ = now_ms(); while (!(c) && now_ms() - t_ < 5000) pump(2); CHECK(c); } while (0)
static Bus* bus_open(const char* name) {
	Bus* k = xcalloc(1, sizeof *k);
	if (sd_bus_open_user(&k->b) < 0) printf("FAIL no private bus\n"), exit(1);
	sd_bus_add_filter(k->b, NULL, serve, k);
	int i = 0;
	while (buses[i]) i++;
	buses[i] = k;
	if (name && sd_bus_request_name(k->b, name, 0) < 0) printf("FAIL cannot own %s\n", name), fails++;
	return k;
}
static void bus_drop(Bus* k) {
	for (int i = 0; i < LEN(buses); i++)
		if (buses[i] == k) buses[i] = NULL;
	sd_bus_flush_close_unref(k->b);
	free(k);
}
static int answered(sd_bus_message* m, void* ud, sd_bus_error* e) {
	(void) e;
	const sd_bus_error* x = sd_bus_message_get_error(m);
	snprintf(((Ask*) ud)->result, sizeof(Ask), "%s", x ? x->name : "ok");
	return 1;
}
static const char* agent_path = "/org/quickshell/PolkitAgent";
static sd_bus_message* call(Bus* k, const char* to, const char* method) {
	sd_bus_message* m = NULL;
	if (sd_bus_message_new_method_call(k->b, &m, to, agent_path, PK ".AuthenticationAgent", method) < 0) printf("FAIL call\n"), exit(1);
	return m;
}
static void send_ask(Bus* k, sd_bus_message* m, Ask* a) {
	*a = (Ask) {0};
	if (sd_bus_call_async(k->b, NULL, m, answered, a, 60000000) < 0) printf("FAIL send\n"), fails++;
	sd_bus_message_unref(m);
	sd_bus_flush(k->b);
}
enum { NORMAL, ONLY_GROUPS };
static void begin(Bus* k, const char* to, const char* cookie, int kind, Ask* a) {
	sd_bus_message* m = call(k, to, "BeginAuthentication");
	sd_bus_message_append(m, "sssa{ss}s", "org.test.action", "Do \"it\" è", "icon", 1, "polkit.caller-pid", "1", cookie);
	unsigned me = getuid();
	if (kind == ONLY_GROUPS) sd_bus_message_append(m, "a(sa{sv})", 2, "unix-group", 1, "gid", "u", 0u, "unix-user", 1, "uid", "u", GHOST);
	else sd_bus_message_append(m, "a(sa{sv})", 6, "unix-group", 1, "gid", "u", 0u, "unix-user", 1, "uid", "u", GHOST, "unix-user", 1, "uid", "u", me,
		"unix-user", 1, "uid", "u", me, "unix-netgroup", 1, "name", "s", "x", "unix-user", 1, "uid", "u", 0u);
	send_ask(k, m, a);
}
static void cancel(Bus* k, const char* to, const char* cookie, Ask* a) {
	sd_bus_message* m = call(k, to, "CancelAuthentication");
	sd_bus_message_append(m, "s", cookie);
	send_ask(k, m, a);
}

// ---- QML side ---------------------------------------------------------------
static QObj* root;
static const char* js_run(const char* code) {
	static char out[8][4096];
	static int at;
	JSValue f = obj_get(root, "run"), a = js_str(code), r = js_callv(f, JS_UNDEFINED, 1, (JSValueConst*) &a);
	char* s = js_cstr(r);
	at = (at + 1) % 8;
	snprintf(out[at], sizeof out[at], "%s", s);
	free(s);
	JS_FreeValue(js, r);
	JS_FreeValue(js, a);
	JS_FreeValue(js, f);
	return out[at];
}
static void is(int line, const char* code, const char* want) {
	const char* got = js_run(code);
	checks++;
	if (strcmp(got, want)) fails++, printf("FAIL line %d: %s is '%.400s', expected '%s'\n", line, code, got, want);
}
#define IS(c, w) is(__LINE__, c, w)
#define WAIT(c, w) do { double t_ = now_ms(); while (strcmp(js_run(c), w) && now_ms() - t_ < 5000) pump(2); IS(c, w); } while (0)
#define PROMPT() WAIT("!!agent.flow && agent.flow.isResponseRequired", "true")
#define ENDS(a, w) do { UNTIL((a).result[0]); checks++; if (strcmp((a).result, w)) fails++, printf("FAIL line %d: reply '%s', expected '%s'\n", __LINE__, (a).result, w); } while (0)
#define CANCELLED PK ".Error.Cancelled"
#define FAILED PK ".Error.Failed"
#define DENIED PK ".Error.NotAuthorized"

static QObj* load(const char* path, const char* extra) {
	static int n; // a new name each time: the engine keeps loaded files
	snprintf(qml, sizeof qml, "%s-%d.qml", self, n++);
	FILE* f = fopen(qml, "w");
	if (!f) perror(qml), exit(1);
	fprintf(f,
		"import QtQml\nimport Quickshell.Services.Polkit\n"
		"QtObject {\n\tid: root\n\tproperty var log: []\n\tproperty string hook\n"
		"\tproperty QtObject agent: PolkitAgent { %s onAuthenticationRequestStarted: root.started() }\n\t%s\n"
		"\tfunction state(f) { return [f.isCompleted, f.isSuccessful, f.isCancelled, f.failed, f.isResponseRequired].map(Number).join('') }\n"
		"\tfunction started() {\n\t\tconst f = agent.flow\n\t\tlog.push('start ' + f.cookie.split('-')[0])\n"
		"\t\tf.authenticationSucceeded.connect(() => log.push('yes ' + state(f) + (agent.flow === f)))\n"
		"\t\tf.authenticationFailed.connect(() => { log.push('no ' + state(f)); if (hook === 'failed') f.cancelAuthenticationRequest() })\n"
		"\t\tf.authenticationRequestCancelled.connect(() => log.push('cancelled ' + state(f) + (agent.flow === f)))\n"
		"\t\tf.isResponseRequiredChanged.connect(() => { if (hook === 'prompt' && f.isResponseRequired) f.cancelAuthenticationRequest() })\n"
		"\t\tf.isCompletedChanged.connect(() => log.push('done ' + state(f)))\n\t}\n"
		"\tfunction take() { const s = log.join(); log = []; return s }\n"
		"\tfunction run(code) { try { return String(eval(code)) } catch (e) { return 'THROW ' + e.message } }\n}\n", path, extra);
	fclose(f);
	QObj* o = host_load(qml);
	unlink(qml);
	return o;
}

int main(int argc, char** argv) {
	if (getenv("QS_FAKE_HELPER")) return fake_helper(argc, argv);
	(void) host_int, (void) host_run, (void) host_print_results;
	// Never the user's buses: always inside a bus of our own.
	if (!getenv("QS_PRIVATE_BUS")) {
		const char *a = getenv("DBUS_SESSION_BUS_ADDRESS"), *c = getenv("DBUS_SYSTEM_BUS_ADDRESS");
		setenv("QS_OUTER_SESSION", a ? a : "", 1);
		setenv("QS_OUTER_SYSTEM", c ? c : "", 1);
		unsetenv("DBUS_SESSION_BUS_ADDRESS");
		unsetenv("DBUS_SYSTEM_BUS_ADDRESS");
		setenv("QS_PRIVATE_BUS", "1", 1);
		execlp("dbus-run-session", "dbus-run-session", "--", argv[0], (char*) NULL);
		return perror("dbus-run-session"), 1;
	}
	const char *bus = getenv("DBUS_SESSION_BUS_ADDRESS"), *o1 = getenv("QS_OUTER_SESSION"), *o2 = getenv("QS_OUTER_SYSTEM");
	if (!bus || !*bus || !o1 || !o2 || !strcmp(bus, o1) || !strcmp(bus, o2) || strstr(bus, "/run/dbus/") || strstr(bus, "/run/user/")) return printf("FAIL no private bus\n"), 1;
	setenv("DBUS_SYSTEM_BUS_ADDRESS", bus, 1);
	setenv("LANG", "it_IT.UTF-8", 1);
	ssize_t len = readlink("/proc/self/exe", self, sizeof self - 1);
	if (len <= 0) return 1;
	strcpy(helper_bin, self);
	setenv("QS_FAKE_HELPER", "1", 1);
	char* said = NULL;
	size_t nsaid = 0;
	log_out = open_memstream(&said, &nsaid);
	loop_init();
	engine_init();
	reg_qtcore();
	reg_polkit();
	struct passwd* pw = getpwuid(getuid());
	char want[600];
	const char* me = pw ? pw->pw_name : "";
	Ask a, a2, a3, x;

	// the Authority is not there yet
	root = load("", "");
	struct rlimit core;
	CHECK(!getrlimit(RLIMIT_CORE, &core) && core.rlim_cur == 0);
	pump(150);
	IS("[agent.path, agent.isRegistered, agent.isActive, agent.flow].join('|')", "/org/quickshell/PolkitAgent|false|false|");
	Bus* k = bus_open(PK);
	WAIT("agent.isRegistered", "true");
	CHECK(!strcmp(k->log, "RegisterAuthenticationAgent unix-session session-id=test-session it_IT.UTF-8 /org/quickshell/PolkitAgent\n"));
	js_run("agent.path = '/other'");
	IS("agent.path", "/org/quickshell/PolkitAgent");
	fflush(log_out);
	CHECK(strstr(said, "cannot change path after it has been set."));

	// success, and what the flow shows
	begin(k, k->agent, "ok1" MARK, NORMAL, &a);
	PROMPT();
	IS("[agent.isActive, agent.flow.message, agent.flow.iconName, agent.flow.actionId, agent.flow.cookie].join('|')", "true|Do \"it\" è|icon|org.test.action|ok1" MARK);
	IS("[agent.flow.inputPrompt, agent.flow.responseVisible, agent.flow.supplementaryIsError].join('|')", "Paßwort: |false|false");
	snprintf(want, sizeof want, "spawn user=%s \"é\"\n", me);
	IS("agent.flow.supplementaryMessage", want);
	snprintf(want, sizeof want, "0:true,3999999999:false,%u:false,0:false", getuid());
	IS("Array.from(agent.flow.identities).map(i => i.id + ':' + i.isGroup).join()", want);
	IS("agent.flow.identities[1].string + agent.flow.identities[1].displayName", "39999999993999999999");
	IS("agent.flow.selectedIdentity === agent.flow.identities[2]", "true");
	IS("agent.flow.selectedIdentity.string", me);
	IS("take()", "start ok1");
	IS("agent.flow.submit('a\\nb'); agent.flow.submit('a\\0b'); agent.flow.submit('x'.repeat(4096)); agent.flow.isResponseRequired", "true");
	js_run("agent.flow.submit('" SECRET "')");
	IS("[agent.flow.isResponseRequired, agent.flow.inputPrompt, agent.flow.responseVisible].join('|')", "false||false");
	js_run("agent.flow.submit('" SECRET "')"); // no prompt: refused
	ENDS(a, "ok");
	WAIT("agent.isActive", "false");
	IS("[take(), agent.flow].join('|')", "done 11000,yes 11000true|");

	// wrong password, then again
	begin(k, k->agent, "ok2" MARK, NORMAL, &a);
	PROMPT();
	js_run("agent.flow.submit('wrong')");
	WAIT("log.join()", "start ok2,no 00010");
	PROMPT();
	CHECK(!a.result[0]);
	js_run("agent.flow.submit('" SECRET "')");
	ENDS(a, "ok");
	WAIT("log.join()", "start ok2,no 00010,done 11010,yes 11010true");
	js_run("take()");

	// identities
	begin(k, k->agent, "echo1" MARK, NORMAL, &a);
	PROMPT();
	IS("agent.flow.responseVisible", "true");
	js_run("agent.flow.selectedIdentity = agent.flow.identities[0]");
	js_run("agent.flow.selectedIdentity = agent.flow.identities[1]");
	js_run("agent.flow.selectedIdentity = agent");
	js_run("agent.flow.selectedIdentity = null");
	IS("[agent.flow.selectedIdentity === agent.flow.identities[2], agent.flow.isResponseRequired].join()", "true,true");
	js_run("agent.flow.selectedIdentity = agent.flow.identities[agent.flow.identities.length - 1]");
	IS("agent.flow.isResponseRequired", getuid() ? "false" : "true");
	PROMPT();
	IS("agent.flow.supplementaryMessage", "spawn user=root \"é\"\n");

	// cancel from the UI
	js_run("take(); agent.flow.cancelAuthenticationRequest()");
	ENDS(a, CANCELLED);
	WAIT("log.join() + agent.isActive", "done 10100false");
	js_run("take()");
	begin(k, k->agent, "group" MARK, ONLY_GROUPS, &a);
	ENDS(a, CANCELLED);
	IS("take()", "");

	// cancel from handlers
	js_run("hook = 'failed'");
	begin(k, k->agent, "ok3" MARK, NORMAL, &a);
	PROMPT();
	js_run("agent.flow.submit('wrong')");
	ENDS(a, CANCELLED);
	IS("take()", "start ok3,no 00010,done 10110");
	js_run("hook = 'prompt'");
	begin(k, k->agent, "ok4" MARK, NORMAL, &a);
	ENDS(a, CANCELLED);
	IS("take()", "start ok4,done 10100");
	js_run("hook = ''");

	// converting the response to a string runs script
	begin(k, k->agent, "ok17" MARK, NORMAL, &a);
	begin(k, k->agent, "ok18" MARK, NORMAL, &a2);
	PROMPT();
	js_run("const f = agent.flow; f.submit({ toString() { f.cancelAuthenticationRequest(); return 'x' } })");
	ENDS(a, CANCELLED);
	PROMPT();
	js_run("agent.flow.submit('" SECRET "')");
	ENDS(a2, "ok");
	WAIT("log.join()", "start ok17,done 10100,start ok18,done 11000,yes 11000true"); // the next request is not disturbed
	js_run("take()");
	begin(k, k->agent, "echo2" MARK, NORMAL, &a);
	PROMPT();
	IS("agent.flow.responseVisible", "true");
	js_run("agent.flow.submit({ toString() { agent.flow.submit('" SECRET "'); return 'x' } })");
	IS("[agent.flow.isResponseRequired, agent.flow.inputPrompt, agent.flow.responseVisible].join('|')", "false||false");
	ENDS(a, "ok");
	WAIT("log.join()", "start echo2,done 11000,yes 11000true");
	js_run("take()");
	fflush(log_out);
	CHECK(strstr(said, "no response is required now."));

	// cancel from the Authority; nobody else may do anything
	Bus* rogue = bus_open(NULL);
	begin(rogue, k->agent, "rogue" MARK, NORMAL, &x);
	pump(200);
	CHECK(!strcmp(x.result, DENIED));
	IS("agent.isActive + take()", "false");
	if (atoi(js_run("Number(agent.isActive)"))) js_run("agent.flow.cancelAuthenticationRequest()"), pump(50), js_run("take()");
	begin(k, k->agent, "ok5" MARK, NORMAL, &a);
	PROMPT();
	cancel(rogue, k->agent, "ok5" MARK, &x);
	pump(200);
	CHECK(!strcmp(x.result, DENIED));
	CHECK(!a.result[0]);
	IS("agent.isActive", "true");
	cancel(k, k->agent, "nothing" MARK, &x);
	ENDS(x, FAILED);
	cancel(k, k->agent, "ok5" MARK, &x);
	ENDS(x, "ok");
	ENDS(a, CANCELLED);
	WAIT("log.join() + agent.isActive", "start ok5,done 10100,cancelled 10100truefalse");
	js_run("take()");
	bus_drop(rogue);

	// a queue: in order, one at a time, each with its own answer
	begin(k, k->agent, "ok6" MARK, NORMAL, &a);
	begin(k, k->agent, "ok7" MARK, NORMAL, &a2);
	begin(k, k->agent, "ok8" MARK, NORMAL, &a3);
	PROMPT();
	begin(k, k->agent, "ok6" MARK, NORMAL, &x);
	ENDS(x, FAILED);
	begin(k, k->agent, "ok8" MARK, NORMAL, &x);
	ENDS(x, FAILED);
	cancel(k, k->agent, "ok7" MARK, &x);
	ENDS(x, "ok");
	ENDS(a2, CANCELLED);
	CHECK(!a.result[0] && !a3.result[0]);
	IS("take()", "start ok6");
	js_run("agent.flow.submit('" SECRET "')");
	ENDS(a, "ok");
	WAIT("log.join()", "done 11000,yes 11000true,start ok8");
	PROMPT();
	CHECK(!a3.result[0]);
	js_run("agent.flow.submit('" SECRET "')");
	ENDS(a3, "ok");
	WAIT("agent.isActive", "false");
	js_run("take()");

	// bad helpers
	static const char* const bad[] = {"crash" MARK, "junk" MARK, "long" MARK};
	for (int i = 0; i < LEN(bad); i++) {
		begin(k, k->agent, bad[i], NORMAL, &a);
		ENDS(a, FAILED);
		snprintf(want, sizeof want, "start %.*s,no 00010,no 00010,no 00010,done 10010", (int) strcspn(bad[i], "-"), bad[i]);
		WAIT("log.join()", want);
		js_run("take()");
	}
	begin(k, k->agent, "late" MARK, NORMAL, &a); // dies with the response: asks again
	PROMPT();
	js_run("agent.flow.submit('" SECRET "')");
	WAIT("log.join()", "start late,no 00010");
	PROMPT();
	js_run("agent.flow.cancelAuthenticationRequest(); take()");
	ENDS(a, CANCELLED);
	begin(k, k->agent, "burst" MARK, NORMAL, &a); // everything at once, then gone
	ENDS(a, "ok");
	WAIT("log.join()", "start burst,done 11000,yes 11000true");
	js_run("take()");
	strcpy(helper_bin, "/nonexistent/helper");
	begin(k, k->agent, "ok9" MARK, NORMAL, &a);
	ENDS(a, FAILED);
	strcpy(helper_bin, self);
	WAIT("agent.isActive", "false");
	js_run("take()");

	// the helper behind a socket
	struct sockaddr_un sa = {.sun_family = AF_UNIX};
	CHECK(snprintf(helper_sock, sizeof helper_sock, "%.90s.sock", self) < (int) sizeof sa.sun_path);
	strcpy(sa.sun_path, helper_sock);
	unlink(helper_sock);
	listener = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	CHECK(!bind(listener, (struct sockaddr*) &sa, sizeof sa) && !listen(listener, 4));
	begin(k, k->agent, "ok10" MARK, NORMAL, &a);
	PROMPT();
	snprintf(want, sizeof want, "socket user=%s \"é\"\n", me);
	IS("agent.flow.supplementaryMessage", want);
	js_run("agent.flow.submit('" SECRET "')");
	ENDS(a, "ok");
	WAIT("log.join()", "start ok10,done 11000,yes 11000true");
	js_run("take()");
	close(listener);
	listener = -1;
	unlink(helper_sock);
	helper_sock[0] = 0;

	// the Authority goes away in the middle, and comes back
	begin(k, k->agent, "ok11" MARK, NORMAL, &a);
	begin(k, k->agent, "ok12" MARK, NORMAL, &a2);
	PROMPT();
	bus_drop(k);
	WAIT("[agent.isRegistered, agent.isActive, log.join()].join()", "false,false,start ok11,done 10100,cancelled 10100true");
	js_run("take()");
	k = bus_open(PK);
	WAIT("agent.isRegistered", "true");

	// reload with a request open: the new tree takes it over without registering again
	begin(k, k->agent, "ok13" MARK, NORMAL, &a);
	PROMPT();
	k->log[0] = 0;
	QObj* old = root;
	root = load("", "");
	WAIT("[agent.isRegistered, agent.isActive, log.join()].join()", "true,true,start ok13");
	js_run("take()");
	QObj* fresh = root;
	root = old;
	IS("[agent.isRegistered, agent.isActive, agent.flow].join()", "false,false,");
	root = fresh;
	obj_destroy(old);
	pump(50);
	CHECK(!k->log[0]);
	js_run("agent.flow.submit('" SECRET "')");
	ENDS(a, "ok");
	WAIT("log.join()", "done 11000,yes 11000true");
	js_run("take()");

	// destroyed in the middle, with one more waiting
	begin(k, k->agent, "ok14" MARK, NORMAL, &a);
	begin(k, k->agent, "ok15" MARK, NORMAL, &a2);
	PROMPT();
	obj_destroy(root);
	ENDS(a, CANCELLED);
	ENDS(a2, CANCELLED);
	UNTIL(strstr(k->log, "UnregisterAuthenticationAgent unix-session session-id=test-session /org/quickshell/PolkitAgent \n"));

	// another path, and a second agent in the same tree
	k->log[0] = 0;
	root = load("path: '/a/b';", "property QtObject other: PolkitAgent { path: '/a/c' }");
	WAIT("[agent.isRegistered, other.isRegistered].map(Number).sort().join()", "0,1");
	pump(50);
	CHECK(!strchr(strchr(k->log, '\n') + 1, '\n'));
	fflush(log_out);
	CHECK(strstr(said, "only one agent can be active"));
	obj_destroy(root);
	pump(50);

	// a reload with another path registers again, and destroying a flow from outside cancels it
	root = load("path: '/a/b';", "");
	WAIT("agent.isRegistered", "true");
	old = root;
	k->log[0] = 0;
	root = load("path: '/a/d';", "");
	WAIT("agent.isRegistered", "true");
	CHECK(strstr(k->log, "UnregisterAuthenticationAgent unix-session session-id=test-session /a/b"));
	CHECK(strstr(k->log, " it_IT.UTF-8 /a/d\n"));
	obj_destroy(old);
	agent_path = "/a/d";
	begin(k, k->agent, "ok16" MARK, NORMAL, &a);
	PROMPT();
	JSValue ja = obj_get(root, "agent"), jf = obj_get(js_obj(ja), "flow");
	obj_destroy(js_obj(jf));
	JS_FreeValue(js, jf);
	JS_FreeValue(js, ja);
	ENDS(a, CANCELLED);
	IS("[agent.isActive, agent.flow, agent.isRegistered].join()", "false,,true");

	pump(50);
	obj_destroy(root);
	pump(50);
	fflush(log_out);
	CHECK(!strstr(said, SECRET));
	CHECK(!strstr(said, MARK));
	if (getenv("SAID")) fputs(said, stdout);
	bus_drop(k);
	engine_shutdown();
	fclose(log_out);
	log_out = NULL;
	free(said);
	while (waitpid(-1, NULL, WNOHANG) > 0) {}
	printf("polkit: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
