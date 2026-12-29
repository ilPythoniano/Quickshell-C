// PamContext against tests/fake_pam.c. Run by tests/run.sh. Real PAM must never run here: the
// program stops unless the override in auth.h is linked in, dlopen refuses any other library, and the config
// directory is a private one.
#include "auth.h"
#pragma GCC diagnostic ignored "-Wunused-function"
#include "host.h"
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#if defined(__SANITIZE_ADDRESS__)
int __sanitizer_install_malloc_and_free_hooks(void (*m)(const volatile void*, size_t), void (*f)(const volatile void*));
size_t __sanitizer_get_allocated_size(const volatile void* p);
#endif
const char* __lsan_default_suppressions(void);
const char* __lsan_default_suppressions(void) { return "leak:loop_init\n"; } // kept only inside epoll
__attribute__((weak)) void item_set_visual_parent(void* a, void* b) {}

#ifndef FAKE_PAM // built without run.sh: refuses to start
#define FAKE_PAM "/nonexistent/fake_pam.so"
#endif
enum { SILENT = 1000 }; // ms, much longer than any answer takes
#ifndef NO_OVERRIDE
const AuthTest auth_test = {.pam_lib = FAKE_PAM, .helper_socket = "/nonexistent", .helper_bin = "/nonexistent", .session = "none"};
#endif
void* __real_dlopen(const char* path, int flags) __attribute__((weak));
void* __wrap_dlopen(const char* path, int flags);
void* __wrap_dlopen(const char* path, int flags) {
	if (path && !strcmp(path, FAKE_PAM)) return __real_dlopen(path, flags);
	dprintf(2, "FAIL: dlopen of %s\n", path ? path : "(null)");
	_exit(99);
}

static int fails, checks;
#define CHECK(c) ({ checks++; if (!(c)) fails++, printf("FAIL line %d: %s\n", __LINE__, #c); })
#define UNTIL(c) ({ double t_ = now_ms(); while (!(c) && now_ms() - t_ < 10000) loop_iterate(5); CHECK(c); })
#define SECRET "hunter2-\u00e9\U0001F600"
#define PROMPT "m:Password: :-R-;"
#define ON "active=true;"
#define OFF "active=false;"

// ---- Freed blocks ---------------------------------------------------------
static volatile int leaked; // volatile: the compiler assumes that free() reads no variable of ours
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

// ---- Helpers --------------------------------------------------------------
static const char qml[] =
	"import Quickshell.Services.Pam\n"
	"PamContext {\n"
	"	configDirectory: \"conf\"\n"
	"	property var log: []\n"
	"	property int restarts: 0\n"
	"	property string mode: \"\"\n"
	"	property bool trace: false\n"
	"	property string enums: [PamResult.Success, PamResult.Failed, PamResult.Error, PamResult.MaxTries, PamError.StartFailed, PamError.TryAuthFailed, PamError.InternalError].join()\n"
	"	function dump(): string { return log.map(s => s + \";\").join(\"\") }\n"
	"	function add(s: string) { log.push(s) }\n"
	"	onMessageChanged: if (trace) add(\"text=\" + message)\n"
	"	onMessageIsErrorChanged: if (trace) add(\"isError=\" + messageIsError)\n"
	"	onResponseRequiredChanged: if (trace) add(\"required=\" + responseRequired)\n"
	"	function sly(how: string) {\n"
	"		respond({ toString: () => {\n"
	"			if (how === \"twice\") respond(\"bob\"); else abort()\n"
	"			if (how === \"restart\") start()\n"
	"			return \"x\"\n"
	"		} })\n"
	"	}\n"
	"	onActiveChanged: { add(\"active=\" + active); if (trace && !active) add([message, messageIsError, responseRequired].join()); if (!active && mode === \"again\") { mode = \"\"; config = \"other\"; start() } }\n"
	"	onError: e => add(\"error=\" + PamError.toString(e))\n"
	"	onCompleted: r => { add(PamResult.toString(r)); if (restarts > 0) { restarts--; start() } }\n"
	"	onPamMessage: {\n"
	"		add(\"m:\" + message + \":\" + (messageIsError ? \"E\" : \"-\") + (responseRequired ? \"R\" : \"-\") + (responseVisible ? \"V\" : \"-\"))\n"
	"		if (mode === \"abort\") abort()\n"
	"		if (mode === \"bounce\") { mode = \"\"; abort(); start() }\n"
	"	}\n"
	"}\n";
static char dir[] = "/tmp/test-auth-XXXXXX", conf[64], file[64];
static QObj* ctx;
static int base_fds;

static int open_fds(void) {
	DIR* d = opendir("/proc/self/fd");
	int n = 0;
	while (readdir(d)) n++;
	closedir(d);
	return n;
}
static bool clean(void) { return open_fds() == base_fds && waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD; }
static JSValue call(const char* name, int argc, JSValueConst* argv) {
	JSValue f = obj_get(ctx, name), self = obj_js(ctx), r = js_callv(f, self, argc, argv);
	JS_FreeValue(js, f);
	JS_FreeValue(js, self);
	return r;
}
static bool call0(const char* name) {
	JSValue r = call(name, 0, NULL);
	bool b = JS_ToBool(js, r) > 0;
	JS_FreeValue(js, r);
	return b;
}
static char* last;
static const char* text(const char* name) { // valid until the next call
	JSValue v = !strcmp(name, "dump") ? call(name, 0, NULL) : obj_get(ctx, name);
	free(last);
	last = js_cstr(v);
	JS_FreeValue(js, v);
	return last;
}
static bool on(const char* name) { return !strcmp(text(name), "true"); }
static bool log_is(const char* want) {
	const char* got = text("dump");
	if (!strcmp(got, want)) return true;
	printf("  got  %.600s\n  want %.600s\n", got, want);
	return false;
}
static void put(const char* name, const char* v) { obj_set(ctx, name, js_str(v)); }
static void respond(const char* s) {
	JSValue v = js_str(s);
	watching = true;
	JS_FreeValue(js, call("respond", 1, &v));
	watching = false;
	JS_FreeValue(js, v); // the string itself is the script's
}
static void sly(const char* how) {
	JSValue v = js_str(how);
	JS_FreeValue(js, call("sly", 1, &v));
	JS_FreeValue(js, v);
}
static bool begin(const char* config) {
	obj_set(ctx, "log", js_array());
	put("config", config);
	return call0("start");
}
#define BEGIN(config) CHECK(begin(config) && on("active"))
#define PROMPTED() UNTIL(on("responseRequired"))
#define ENDS(log) ({ watching = true; UNTIL(!on("active")); watching = false; CHECK(log_is(log)); CHECK(clean()); })
#define RUN(config, log) ({ printf("- %s\n", config); BEGIN(config); ENDS(log); })
#define BROKEN OFF "error=Internal error occurred;Error occurred while authenticating;"
static void destroy_now(void* ud, QObj* o, int argc, JSValueConst* argv) { obj_destroy(o), ctx = NULL; }
static void load(void) { ctx = host_load(file); }

// ---- Cases ----------------------------------------------------------------
static void results(void) {
	CHECK(!strcmp(text("enums"), "0,1,2,3,1,2,3"));
	RUN("fail", ON OFF "Failed;");
	RUN("maxtries", ON OFF "The authentication method has no more attempts available;");
	RUN("autherr", ON OFF "error=Failed to try authenticating;Error occurred while authenticating;");
	RUN("startfail", ON OFF "error=Failed to start the PAM session;Error occurred while authenticating;");
	RUN("badstyle", ON OFF "Success;");
}
static void prompts(void) {
	BEGIN("ok"), PROMPTED();
	CHECK(!strcmp(text("message"), "Password: ") && !on("responseVisible") && !on("messageIsError"));
	put("config", "fail"), put("user", "root"); // refused while active
	CHECK(!strcmp(text("config"), "ok") && !strcmp(text("user"), ""));
	CHECK(begin("ok")); // already running: nothing happens
	respond(SECRET), respond("again"); // only one answer per prompt
	ENDS(OFF "Success;");
	CHECK(!strcmp(text("message"), "") && !on("responseRequired"));
	respond("nobody asked"), CHECK(clean() && !on("active"));

	BEGIN("ok"), PROMPTED(), respond("wrong");
	ENDS(ON PROMPT OFF "Failed;");
	BEGIN("empty"), PROMPTED(), respond("");
	ENDS(ON PROMPT OFF "Success;");
	BEGIN("two"), PROMPTED(), CHECK(on("responseVisible"));
	respond("bob"), UNTIL(!on("responseVisible")), CHECK(on("responseRequired")), respond(SECRET);
	ENDS(ON "m:Login: :-RV;" PROMPT OFF "Success;");
	BEGIN("array"), PROMPTED(), respond("bob"), UNTIL(!on("responseVisible")), respond(SECRET);
	ENDS(ON "m:hello:--V;m:bad thing:E-V;m:Login: :-RV;m::-R-;" OFF "Success;");

	double t0 = now_ms(); // the user may take a while
	BEGIN("ok"), PROMPTED(), host_run(SILENT * 1.5), CHECK(on("active") && now_ms() - t0 > SILENT);
	respond(SECRET);
	ENDS(ON PROMPT OFF "Success;");

	char* big = xmalloc(AUTH_SECRET_UNITS + 2);
	memset(big, 'x', AUTH_SECRET_UNITS + 1), memcpy(big, "hunter", 6), big[AUTH_SECRET_UNITS + 1] = 0;
	BEGIN("ok"), PROMPTED(), respond(big);
	ENDS(ON PROMPT BROKEN);
	big[AUTH_SECRET_UNITS] = 0; // the longest one that is accepted
	BEGIN("ok"), PROMPTED(), respond(big);
	ENDS(ON PROMPT OFF "Failed;");
	free(big);
}
static void stopping(void) {
	BEGIN("ok"), PROMPTED(), call0("abort");
	ENDS(ON PROMPT OFF);
	put("mode", "abort"); // from the handler of the prompt
	RUN("ok", ON PROMPT OFF);
	put("mode", "bounce");
	BEGIN("ok"), UNTIL(strstr(text("dump"), PROMPT OFF ON PROMPT)), respond(SECRET);
	ENDS(ON PROMPT OFF ON PROMPT OFF "Success;");
	BEGIN("hang"), UNTIL(strstr(text("dump"), "key")), obj_set(ctx, "active", JS_FALSE);
	ENDS(ON "m:touch the key:--V;" OFF);

	obj_set(ctx, "restarts", JS_NewInt32(js, 2));
	RUN("fail", ON OFF "Failed;" ON OFF "Failed;" ON OFF "Failed;");
	// Started again before `completed` of the first one: the prompt of the second must survive.
	put("mode", "again");
	BEGIN("fail"), PROMPTED();
	CHECK(log_is(ON OFF ON "Failed;" PROMPT) && !strcmp(text("message"), "Password: "));
	respond(SECRET);
	ENDS(ON OFF ON "Failed;" PROMPT OFF "Success;");

	// The same after a wrong password: the new attempt starts clean and its prompt signals again.
	BEGIN("ok"), PROMPTED();
	obj_set(ctx, "trace", JS_TRUE), put("mode", "again"), respond("wrong");
	UNTIL(strstr(text("dump"), "Failed;" "text=Password: ;required=true;" PROMPT));
	CHECK(log_is(ON PROMPT OFF ",false,false;" ON "text=;required=false;Failed;text=Password: ;required=true;" PROMPT));
	obj_set(ctx, "trace", JS_FALSE), respond(SECRET);
	UNTIL(!on("active")), CHECK(clean());
	BEGIN("lasterror"), obj_set(ctx, "trace", JS_TRUE);
	ENDS(ON "text=locked;isError=true;m:locked:E-V;" OFF ",false,false;text=;isError=false;Failed;");
	obj_set(ctx, "trace", JS_FALSE);
}
static void sly_answers(void) { // converting the answer to a string runs script
	BEGIN("ok"), PROMPTED(), sly("abort");
	ENDS(ON PROMPT OFF);
	BEGIN("ok"), PROMPTED(), sly("restart"), PROMPTED(), respond(SECRET);
	ENDS(ON PROMPT OFF ON PROMPT OFF "Success;");
	BEGIN("two"), PROMPTED(), sly("twice"), UNTIL(!on("responseVisible")), respond(SECRET);
	ENDS(ON "m:Login: :-RV;" PROMPT OFF "Success;");
}
static char* core_line(int fd) { // of a /proc/.../limits
	char b[4096];
	size_t n = 0;
	for (ssize_t r; n < sizeof b - 1 && (r = read(fd, b + n, sizeof b - 1 - n)) > 0;) n += (size_t) r;
	close(fd), b[n] = 0;
	char* s = strstr(b, "Max core file size");
	return s ? xstrndup(s, strcspn(s, "\n")) : xstrdup("no limits");
}
static void core_limit(void) { // no dump of a process that sees passwords, but the programs it starts keep theirs
	struct rlimit was, now;
	getrlimit(RLIMIT_CORE, &was);
	if (!was.rlim_max) return (void) puts("SKIP core_limit: the hard limit is 0");
	was.rlim_cur = MIN(was.rlim_max, 1000000);
	CHECK(!setrlimit(RLIMIT_CORE, &was));
	char* before = core_line(open("/proc/self/limits", O_RDONLY | O_CLOEXEC));
	load();
	CHECK(!getrlimit(RLIMIT_CORE, &now) && now.rlim_cur == 0 && now.rlim_max == was.rlim_max);
	int out;
	pid_t pid = spawn(&(SpawnOpts) {.argv = (const char* const[]) {"cat", "/proc/self/limits", NULL}, .out = &out});
	CHECK(pid > 0);
	char* child = pid > 0 ? core_line(out) : xstrdup("");
	CHECK(!strcmp(child, before));
	free(child), free(before);
	waitpid(pid, NULL, 0);
	obj_destroy(ctx);
}
static void broken(void) {
	RUN("crash", ON "m:before:--V;" BROKEN);
	BEGIN("crashprompt"), PROMPTED(), respond(SECRET);
	ENDS(ON PROMPT BROKEN);
	static const char* const bad[] = {"quit", "cut", "cuthead", "toolong", "hugelen", "badtype", "badarg", "exitbody", "badcode"};
	for (int i = 0; i < LEN(bad); i++) {
		double t0 = now_ms();
		RUN(bad[i], ON BROKEN);
		CHECK(now_ms() - t0 < SILENT * 0.9); // noticed, not timed out
	}
	double t0 = now_ms();
	RUN("holder", ON BROKEN), CHECK(now_ms() - t0 < 600);
	RUN("bytes", ON "m:hello:--V;" OFF "Success;");
	RUN("garbage", ON "m:a\uFFFD\uFFFD(b:--V;" OFF "Success;");

	BEGIN("big"), UNTIL(!on("active"));
	Buf b = {0};
	buf_add(&b, ON "m:x", strlen(ON "m:x"));
	for (int i = 0; i < 8191; i++) buf_add(&b, "\u00e9", 2);
	const char* got = text("dump");
	CHECK(!strncmp(got, b.d, b.n) && !strcmp(got + b.n, ":E-V;" OFF "Success;")); // the half character does not fit either
	b.n = 0;
	buf_add(&b, ON, strlen(ON));
	for (int i = 0; i < 300; i++) {
		char t[32];
		buf_add(&b, t, (size_t) snprintf(t, sizeof t, "m:m%d:--V;", i));
	}
	buf_add(&b, OFF "Success;", sizeof OFF "Success;"); // with its NUL
	RUN("burst", b.d);
	free(b.d);
}
static void silent(void) {
	static const struct { const char *config, *log; } t[] = {
		{"hang", ON "m:touch the key:--V;"}, {"stall", ON}, {"hangafter", ON PROMPT}};
	for (int i = 0; i < LEN(t); i++) {
		BEGIN(t[i].config);
		if (i == 2) PROMPTED(), respond(SECRET);
		host_run(SILENT * 1.5); // a fingerprint reader waits for as long as it takes
		CHECK(on("active") && log_is(t[i].log));
		call0("abort"), CHECK(!on("active") && clean());
	}
}
static void refused(void) { // no conversation at all
	CHECK(!begin("missing") && log_is("") && !on("active") && clean());
	CHECK(!begin("") && log_is("") && clean());
	put("user", "no-such-user-here"), CHECK(!begin("fail") && log_is("") && clean());
	put("user", ""), put("configDirectory", "/nonexistent"), CHECK(!begin("fail") && log_is("") && clean());
	put("configDirectory", conf);
	RUN("fail", ON OFF "Failed;"); // and it still works afterwards
}
static void environment(void) {
	char want[512];
	snprintf(want, sizeof want, ON "m:fds=0,1,2,3, blocked=0 signal=6 core=0 user=%s dir=%s:--V;" OFF "Success;", getpwuid(getuid())->pw_name, conf);
	RUN("child", want);
}
static void destruction(void) {
	BEGIN("ok"), PROMPTED(), obj_destroy(ctx), CHECK(clean());
	load(), BEGIN("hang"), obj_destroy(ctx), CHECK(clean()); // before the child said anything
	static const char* const sigs[] = {"pamMessage", "messageChanged", "responseRequiredChanged"};
	for (int i = 0; i < LEN(sigs); i++) {
		load();
		obj_connect(ctx, sig_find(ctx, sigs[i]), destroy_now, NULL);
		CHECK(begin("ok"));
		UNTIL(!ctx), CHECK(clean());
	}
	static const char* const ends[] = {"activeChanged", "error", "completed"};
	for (int i = 0; i < LEN(ends); i++) {
		load();
		CHECK(begin("toolong"));
		obj_connect(ctx, sig_find(ctx, ends[i]), destroy_now, NULL);
		UNTIL(!ctx), CHECK(clean());
	}
	load(); // killed by the handler of its own start
	obj_connect(ctx, sig_find(ctx, "activeChanged"), destroy_now, NULL);
	JS_FreeValue(js, obj_get(ctx, "active"));
	QObj* o = ctx;
	obj_set(o, "config", js_str("ok")), obj_set(o, "active", JS_TRUE);
	CHECK(!ctx && clean());
}
static void declared(void) { // `active: true` in the document
	unlink(file), snprintf(file, sizeof file, "%s/Declared.qml", dir); // documents are cached by path
	FILE* f = fopen(file, "w");
	fputs("import Quickshell.Services.Pam\nPamContext { active: true; config: \"probe\"; configDirectory: \"conf\"; property int result: -1; onCompleted: r => result = r }\n", f);
	fclose(f);
	load();
	CHECK(on("active"));
	UNTIL(!strcmp(text("result"), "0"));
	CHECK(!on("active") && clean());
	obj_destroy(ctx);
}

int main(void) {
	setvbuf(stdout, NULL, _IOLBF, 0);
	const AuthTest* volatile over = &auth_test; // NULL when it is not linked in
	if (!over || !over->pam_lib || strcmp(over->pam_lib, FAKE_PAM) || access(FAKE_PAM, R_OK) < 0 || !__real_dlopen)
		return puts("FAIL: the libpam override is not active, refusing to run"), 1;
	if (!mkdtemp(dir)) return puts("FAIL: no temporary directory"), 1;
	snprintf(conf, sizeof conf, "%s/conf", dir), snprintf(file, sizeof file, "%s/Test.qml", dir);
	mkdir(conf, 0700);
	static const char* const configs[] = {"probe", "ok", "other", "empty", "fail", "maxtries", "autherr", "startfail", "two", "array", "badstyle", "child", "crash",
		"crashprompt", "quit", "holder", "cut", "cuthead", "stall", "toolong", "hugelen", "badtype", "badarg", "exitbody", "badcode", "bytes", "big", "garbage",
		"burst", "hang", "hangafter", "lasterror"};
	for (int i = 0; i < LEN(configs); i++) { // empty: even the real libpam would find no module to run
		char* p = path_join(conf, configs[i]);
		fclose(fopen(p, "w"));
		free(p);
	}
	FILE* f = fopen(file, "w");
	fputs(qml, f);
	fclose(f);

	loop_init();
	engine_init();
	reg_qtcore();
	reg_auth();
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
	core_limit();
	load();
	base_fds = open_fds();
	RUN("probe", ON "m:this is fake-pam:--V;" OFF "Success;");
	if (!fails) {
		environment();
		results();
		prompts();
		stopping();
		sly_answers();
		broken();
		silent();
		refused();
		CHECK(leaked == 0);
		destruction();
		declared();
	} else obj_destroy(ctx);
	free(last);
	engine_shutdown();
	for (int i = 0; i < LEN(configs); i++) {
		char* p = path_join(conf, configs[i]);
		unlink(p);
		free(p);
	}
	rmdir(conf), unlink(file), rmdir(dir);
	printf("%s: %d checks, %d failed\n", fails ? "FAIL" : "ok test_auth", checks, fails);
	return fails != 0;
}
