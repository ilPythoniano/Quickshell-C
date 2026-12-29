// WorkerScript: lifetime, limits and order. The sources of the workers are written to a directory of their own.
#include "host.h"
#include <dirent.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>

const char* __lsan_default_suppressions(void);
const char* __lsan_default_suppressions(void) { return "leak:loop_init\n"; }
void reg_worker(void);
static int fails, checks;
#define CHECK(x) do { at_line = __LINE__; checks++; if (!(x)) fails++, fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); } while (0)
#define LIMIT 120 // seconds; below the timeout of the suite, which would leave no message
static volatile int at_line;
static void too_long(int sig) {
	char s[80];
	int n = snprintf(s, sizeof s, "test_worker: no end after %d s, last check: line %d\n", LIMIT, at_line);
	(void) !write(2, s, (size_t) n);
	_exit(3);
}
static void die(const char* s) { fprintf(stderr, "test_worker: %s\n", s); exit(1); }

static const struct { const char *name, *text; } files[] = {
	{"T.qml",
	 "import QtQuick\n"
	 "import QtQml.WorkerScript as W\n"
	 "Item {\n"
	 "	id: root\n"
	 "	property var w: null\n"
	 "	property string got\n"
	 "	property int n: 0\n"
	 "	property int ticks: 0\n"
	 "	property bool ordered: true\n"
	 "	property string mode\n"
	 "	property var dropNow\n"
	 "	Timer { interval: 5; repeat: true; running: true; onTriggered: root.ticks++ }\n"
	 "	Component { id: comp; W.WorkerScript { onMessage: m => root.take(this, m) } }\n"
	 "	function take(from, m) {\n"
	 "		if (mode === 'count') { if (m !== n++) ordered = false; return }\n"
	 "		if (mode === 'tally') { n++; return }\n"
	 "		if (mode === 'drop') { n++; root.dropNow(); return }\n"
	 "		if (mode === 'source' && m === 'one') { got += m + ' '; w.source = 'Two.js'; w.sendMessage(0); return }\n"
	 "		got += m + ' '\n"
	 "	}\n"
	 "	function make(src) { got = ''; n = 0; ordered = true; mode = ''; w = src ? comp.createObject(root, { source: Qt.resolvedUrl(src) }) : comp.createObject(root) }\n"
	 "	function send(v) { w.sendMessage(v) }\n"
	 "	function sendMany(k) { mode = 'count'; for (let i = 0; i < k; i++) w.sendMessage(i) }\n"
	 "	function setMode(m) { mode = m }\n"
	 "	function setSource(s) { w.source = s ? Qt.resolvedUrl(s) : '' }\n"
	 "	function getter() { w.sendMessage({ get a() { root.dropNow(); return 1 } }) }\n"
	 "	function cycle() { const a = { x: 1 }; a.self = [a]; try { w.sendMessage(a); got += 'sent ' } catch (e) { got += e.name + ' ' } }\n"
	 "	function odd() {\n"
	 "		const o = JSON.parse('{\"__proto__\": 5, \"a\": [0, [1, \"k\"], []]}')\n"
	 "		w.sendMessage([o, new Date(NaN), [[2, 1], [3]], { toJSON: () => 1, u: undefined }, root, () => 1])\n"
	 "	}\n"
	 "}\n"},
	{"Echo.js", "WorkerScript.onMessage = m => WorkerScript.sendMessage(m)\n"},
	{"Spin.js", "WorkerScript.onMessage = m => { WorkerScript.sendMessage('in'); while (true) {} }\n"},
	{"SpinTop.js", "WorkerScript.sendMessage('in'); while (true) {}\n"},
	{"SpinMod.mjs", "WorkerScript.sendMessage('in'); while (true) {}\n"},
	{"SpinAwait.mjs", "WorkerScript.sendMessage('in'); while (true) await 0\n"},
	{"SpinJobs.js", "const f = () => Promise.resolve().then(f); f(); WorkerScript.sendMessage('in')\n"},
	{"SpinAsync.js", "function* g() { while (true) {} }; (async () => { await 0; WorkerScript.sendMessage('in'); try { for (const x of g()); } finally { while (true) {} } })()\n"},
	{"SpinRegExp.js", "WorkerScript.sendMessage('in'); /^(a+)+$/.test('a'.repeat(60) + 'b')\n"},
	{"SpinLog.js", "WorkerScript.sendMessage('in'); for (;;) console.log('x'.repeat(100000))\n"},
	{"Flood.js", "WorkerScript.sendMessage('in'); for (let i = 0;; i++) WorkerScript.sendMessage(i)\n"},
	{"Big.js", "WorkerScript.sendMessage('in'); const s = 'x'.repeat(8 << 20); for (;;) WorkerScript.sendMessage(s)\n"},
	{"SpinCatch.js", "WorkerScript.sendMessage('in'); const s = JSON.stringify(new Array(1 << 20).fill(1)); for (;;) try { JSON.parse(s) } catch (e) {}\n"},
	{"Memory.js",
	 "WorkerScript.onMessage = m => {\n"
	 "	if (m !== 'eat') return WorkerScript.sendMessage(m)\n"
	 "	const keep = []\n"
	 "	for (;;) keep.push(new Array(1000).fill(1))\n"
	 "}\n"},
	{"MemoryObj.js", "WorkerScript.onMessage = m => { let o = null; for (;;) o = { o, s: 'k' + m } }\n"},
	{"Recurse.js", "WorkerScript.onMessage = m => { const f = () => f() + 1; if (m === 'deep') f(); WorkerScript.sendMessage(m) }\n"},
	{"One.js", "const same = 1; let other = 'one'\nWorkerScript.onMessage = m => WorkerScript.sendMessage(other)\n"},
	{"Two.js", "const same = 2; let other = 'two'\nvar shared = 7\nfunction named() {}\nWorkerScript.onMessage = m => WorkerScript.sendMessage(other + shared + typeof globalThis.shared + typeof globalThis.named)\n"},
	{"Odd.js",
	 "WorkerScript.onMessage = m => WorkerScript.sendMessage([Object.keys(m[0]).join(), JSON.stringify(m[0]), m[1] instanceof Date && isNaN(m[1]), JSON.stringify(m[2]), Object.keys(m[3]).join(), typeof m[4], typeof m[5]].join('|'))\n"},
	{"Throw.mjs", "null.x\n"},
	{"Import.mjs", "import { v } from 'sub/Part.mjs'\nWorkerScript.sendMessage(v)\n"},
	{"sub/Part.mjs", "import { u } from '../Up.mjs'\nexport const v = 'part ' + u\n"},
	{"Up.mjs", "export const u = 'up'\n"},
	{"Remote.mjs", "import x from 'http://127.0.0.1:1/x.mjs'\n"},
	{"Missing.mjs", "import x from './None.mjs'\n"},
};
static char dir[64];
static void cleanup(void) {
	char p[128];
	for (int i = 0; i < LEN(files); i++) snprintf(p, sizeof p, "%s/%s", dir, files[i].name), unlink(p);
	snprintf(p, sizeof p, "%s/fifo.js", dir), unlink(p);
	snprintf(p, sizeof p, "%s/sub", dir), rmdir(p);
	rmdir(dir);
}
static void write_files(void) {
	const char* tmp = getenv("TMPDIR");
	snprintf(dir, sizeof dir, "%s/qswrkXXXXXX", tmp && strlen(tmp) < 45 ? tmp : "/tmp");
	if (!mkdtemp(dir)) die("mkdtemp failed");
	atexit(cleanup);
	char p[128];
	snprintf(p, sizeof p, "%s/sub", dir);
	if (mkdir(p, 0700)) die("mkdir failed");
	snprintf(p, sizeof p, "%s/fifo.js", dir);
	if (mkfifo(p, 0600)) die("mkfifo failed");
	for (int i = 0; i < LEN(files); i++) {
		snprintf(p, sizeof p, "%s/%s", dir, files[i].name);
		if (write_file(p, files[i].text, strlen(files[i].text), false)) die("cannot write the scripts");
	}
}

static QObj* root;
static char* log_buf;
static size_t log_len;
static void call(const char* fn, const char* arg) {
	JSValue f = obj_get(root, fn), a = arg ? js_str(arg) : JS_UNDEFINED;
	JS_FreeValue(js, js_callv(f, JS_UNDEFINED, 1, (JSValueConst*) &a));
	JS_FreeValue(js, a);
	JS_FreeValue(js, f);
}
static void send_many(int n) {
	JSValue f = obj_get(root, "sendMany"), k = JS_NewInt32(js, n);
	JS_FreeValue(js, js_callv(f, JS_UNDEFINED, 1, (JSValueConst*) &k));
	JS_FreeValue(js, f);
}
static bool flag(QObj* o, const char* n) {
	JSValue v = obj_get(o, n);
	bool b = JS_ToBool(js, v) > 0;
	JS_FreeValue(js, v);
	return b;
}
static QObj* script(void) {
	JSValue v = obj_get(root, "w");
	QObj* o = js_obj(v);
	JS_FreeValue(js, v);
	return o;
}
static QObj* make(const char* src) {
	call("make", src);
	QObj* o = script();
	if (!o) die("no worker");
	return o;
}
static bool got(const char* s) {
	JSValue v = obj_get(root, "got");
	char* t = js_cstr(v);
	JS_FreeValue(js, v);
	bool yes = !strcmp(t, s);
	free(t);
	return yes;
}
static bool wait_got(const char* s) {
	for (double t0 = now_ms(); now_ms() - t0 < 20000;) {
		if (got(s)) return true;
		loop_iterate(10);
	}
	JSValue v = obj_get(root, "got");
	char* t = js_cstr(v);
	fprintf(stderr, "waited for '%s', have '%.200s'\n", s, t);
	free(t);
	JS_FreeValue(js, v);
	return false;
}
static bool wait_n(int n) {
	for (double t0 = now_ms(); now_ms() - t0 < 60000 && host_int(root, "n") < n;) loop_iterate(10);
	return host_int(root, "n") == n;
}
static int logged(const char* s) {
	fflush(log_out);
	int n = 0;
	for (const char* p = log_buf; p && (p = strstr(p, s)); p++) n++;
	return n;
}
static bool wait_log(const char* s) {
	for (double t0 = now_ms(); now_ms() - t0 < 20000;) {
		if (logged(s)) return true;
		loop_iterate(10);
	}
	fprintf(stderr, "waited for '%s' in the log, which ends with %s\n", s, log_buf + (log_len > 500 ? log_len - 500 : 0));
	return false;
}
static double destroy(QObj* o) {
	double t0 = now_ms();
	obj_destroy(o);
	return now_ms() - t0;
}
static JSValue drop_now(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	QObj* o = script();
	if (o) obj_destroy(o);
	return JS_UNDEFINED;
}
static int threads(void) { // of WorkerScript; a joined thread can stay in /proc for a moment
	int n = 0;
	for (double t0 = now_ms(); now_ms() - t0 < 2000; usleep(5000)) {
		n = 0;
		DIR* d = opendir("/proc/self/task");
		if (!d) die("no /proc");
		for (struct dirent* e; (e = readdir(d));) {
			char p[300], *name;
			snprintf(p, sizeof p, "/proc/self/task/%s/comm", e->d_name);
			if (*e->d_name != '.' && (name = read_file(p, NULL))) n += starts_with(name, "qs-worker"), free(name);
		}
		closedir(d);
		if (!n) break;
	}
	return n;
}

int main(void) {
	signal(SIGALRM, too_long);
	alarm(LIMIT);
	write_files();
	log_out = open_memstream(&log_buf, &log_len);
	loop_init();
	engine_init();
	reg_qtcore(), reg_item(), reg_text(), reg_palette(), reg_image(), reg_anim(), reg_input(), reg_views(), reg_shape(), reg_controls();
	reg_worker();
	char p[128];
	snprintf(p, sizeof p, "%s/T.qml", dir);
	root = host_load(p);

	QObj* o = make("");
	host_run(20);
	CHECK(threads() == 0); // unused: no thread
	obj_destroy(o);

	// Destruction, whatever the thread is doing
	const char* spin[] = {"Spin.js", "SpinTop.js", "SpinMod.mjs", "SpinAwait.mjs", "SpinJobs.js", "SpinAsync.js", "SpinRegExp.js", "SpinLog.js", "SpinCatch.js", "Big.js"};
	for (int i = 0; i < LEN(spin); i++) {
		o = make(spin[i]);
		call("setMode", "tally");
		if (i == 0) call("send", "go");
		for (double t0 = now_ms(); now_ms() - t0 < 20000 && !host_int(root, "n");) loop_iterate(10);
		CHECK(host_int(root, "n"));
		usleep(i == LEN(spin) - 1 ? 1500000 : 100000); // into the loop; the last one gets blocked on the full queue
		double ms = destroy(o);
		if (ms >= 1000) fprintf(stderr, "%s: %.0f ms\n", spin[i], ms);
		CHECK(ms < 1000);
	}
	CHECK(threads() == 0);

	// With messages on their way in both directions
	double worst = 0;
	for (int i = 0; i < 200; i++) {
		o = make(i % 3 ? "Echo.js" : "Flood.js");
		send_many(50);
		if (i % 4) loop_iterate(0);
		if (i % 5 == 0) usleep(2000);
		double ms = destroy(o);
		worst = MAX(worst, ms);
	}
	CHECK(worst < 1000);
	CHECK(threads() == 0);
	host_run(20); // nothing of them is left in the loop

	// From inside a handler, with more messages behind the current one
	obj_set(root, "dropNow", JS_NewCFunction(js, drop_now, "drop", 0));
	make("Flood.js");
	call("setMode", "drop");
	CHECK(wait_n(1));
	host_run(30);
	CHECK(host_int(root, "n") == 1 && !script());
	make("Echo.js"); // by the value it is sending, as the only worker
	call("getter", NULL);
	CHECK(!script());
	o = make("One.js");
	call("setMode", "source");
	call("send", "x");
	call("send", "x"); // was sent before the change, so the first source answers
	CHECK(wait_got("one one two7numberfunction two7numberfunction ")); // and the second may declare the same names
	obj_destroy(o);

	// Order, in one burst
	o = make("Echo.js");
	send_many(10000);
	CHECK(wait_n(10000));
	CHECK(flag(root, "ordered"));
	obj_destroy(o);

	// A worker that never stops sending does not stop the main loop
	o = make("Flood.js");
	call("setMode", "tally");
	int ticks = host_int(root, "ticks");
	host_run(500);
	CHECK(host_int(root, "ticks") - ticks > 10);
	CHECK(host_int(root, "n") > 100);
	obj_destroy(o);

	// The queue to a worker that does not read is bounded
	o = make("Spin.js");
	call("send", "go");
	CHECK(wait_got("in "));
	send_many(70000);
	CHECK(logged("messages are dropped") == 1);
	CHECK(destroy(o) < 1000);

	// Memory: the script fails, neither the worker nor the program does
	QObj* other = make("Echo.js");
	o = make("Memory.js");
	call("send", "eat");
	call("send", "after");
	CHECK(wait_got("after "));
	CHECK(logged("out of memory") == 1);
	obj_destroy(o);
	o = make("MemoryObj.js");
	call("send", "eat");
	CHECK(wait_log("WorkerScript: out of memory"));
	CHECK(logged("out of memory") == 2);
	CHECK(destroy(o) < 2000);
	CHECK(obj_alive(other));
	obj_set(root, "w", obj_js(other));
	call("setMode", "");
	call("send", "alive");
	CHECK(wait_got("alive "));
	obj_destroy(other);
	o = make("Recurse.js");
	call("send", "deep");
	call("send", "on");
	CHECK(wait_got("on "));
	CHECK(logged("Maximum call stack size exceeded") == 1);
	obj_destroy(o);

	// Values
	o = make("Odd.js");
	call("cycle", NULL);
	call("odd", NULL);
	CHECK(wait_got("TypeError __proto__,a|{\"__proto__\":5,\"a\":[0,[1,\"k\"],[]]}|true|[[2,1],[3]]|toJSON,u|undefined|undefined "));
	obj_destroy(o);

	// Modules, and sources that cannot be loaded
	o = make("Import.mjs");
	CHECK(wait_got("part up "));
	const struct { const char *src, *log; } bad[] = {{"Throw.mjs", "Throw.mjs:1: TypeError"}, {"Remote.mjs", "cannot import 'http://127.0.0.1:1/x.mjs'"}, {"Missing.mjs", "None.mjs': No such file"},
	    {"None.js", "None.js: No such file"}, {"fifo.js", "fifo.js: not a regular file"}, {"sub", "sub: not a regular file"}, {"http://127.0.0.1:1/x.js", "x.js: only local files"}};
	for (int i = 0; i < LEN(bad); i++) {
		call("setSource", bad[i].src);
		CHECK(!flag(o, "ready"));
		CHECK(wait_log(bad[i].log));
		host_run(30);
		CHECK(flag(o, "ready"));
	}
	call("setSource", "Echo.js"); // still usable
	call("setMode", "tally");
	call("send", "x");
	CHECK(wait_n(1));
	call("setSource", "");
	host_run(30);
	CHECK(!flag(o, "ready"));
	obj_destroy(o);
	CHECK(threads() == 0);

	make("Flood.js"); // left to the end of the program
	obj_destroy(root);
	extern void item_shutdown(void);
	item_shutdown();
	engine_shutdown();
	fclose(log_out);
	log_out = NULL;
	free(log_buf);
	struct rusage ru;
	getrusage(RUSAGE_SELF, &ru);
	printf("test_worker: %d checks, %d failed (at most %ld MB)\n", checks, fails, ru.ru_maxrss / 1024);
	return fails != 0;
}
