// worker: WorkerScript. Every object that is used gets a thread with a JavaScript runtime of its own; nothing is
// shared with the main thread except two bounded queues of text. The worker sleeps on a condition variable, the
// main loop on an eventfd.
#include "engine.h"
#include "loop.h"
#include "modules.h"
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_MSGS 65536            // waiting in one direction
#define MAX_BYTES (64u << 20)     // same; a larger message passes alone
#define MAX_FILE (64u << 20)
#define MEM_LIMIT (256u << 20)
#define JS_STACK (1u << 20)
#define THREAD_STACK (8u << 20)   // sanitizer builds need several times JS_STACK
#define SLICE_MS 8                // for delivering messages before the main loop gets its turn

// ---- Values as text -------------------------------------------------------
// JSON in which every array starts with a tag: 0 array, 1 object (key, value, ...), 2 non-finite number,
// 3 undefined, 4 date, 5 regular expression. What cannot be copied becomes undefined. toJSON is not used.
static const char codec_src[] =
    "(function (opaque) {\n"
    "'use strict'\n"
    "const isArray = Array.isArray, isFinite = Number.isFinite, keys = Object.keys, define = Object.defineProperty\n"
    "const stringify = JSON.stringify, parse = JSON.parse, D = Date, R = RegExp\n"
    "function enc(v, depth) {\n"
    "	const t = typeof v\n"
    "	if (v === null || t === 'string' || t === 'boolean') return v\n"
    "	if (t === 'number') return isFinite(v) ? v : [2, v > 0 ? 1 : v < 0 ? -1 : 0]\n"
    "	if (t !== 'object' || opaque(v)) return [3]\n"
    "	if (depth > 1000) throw new TypeError('sendMessage: the value is nested too deeply or contains itself')\n"
    "	if (v instanceof D) { const ms = v.getTime(); return isFinite(ms) ? [4, ms] : [4] }\n"
    "	if (v instanceof R) return [5, v.source, v.flags]\n"
    "	const out = [isArray(v) ? 0 : 1]\n"
    "	let n = 1\n"
    "	if (out[0] === 0) for (let i = 0; i < v.length; i++) out[n++] = enc(v[i], depth + 1)\n"
    "	else for (const k of keys(v)) out[n++] = k, out[n++] = enc(v[k], depth + 1)\n"
    "	return out\n"
    "}\n"
    "function dec(v) {\n"
    "	if (!isArray(v)) return v\n"
    "	switch (v[0]) {\n"
    "	case 0: { const a = []; for (let i = 1; i < v.length; i++) a[i - 1] = dec(v[i]); return a }\n"
    "	case 1: {\n"
    "		const o = {}\n"
    "		for (let i = 1; i < v.length; i += 2)\n"
    "			if (v[i] === '__proto__') define(o, v[i], { value: dec(v[i + 1]), writable: true, enumerable: true, configurable: true })\n"
    "			else o[v[i]] = dec(v[i + 1])\n"
    "		return o\n"
    "	}\n"
    "	case 2: return v[1] / 0\n"
    "	case 4: return new D(v.length > 1 ? v[1] : NaN)\n"
    "	case 5: return new R(v[1], v[2])\n"
    "	}\n"
    "}\n"
    "return [v => stringify(enc(v, 0)), s => dec(parse(s))]\n"
    "})";
// The globals of a worker; returns the function that delivers a message.
static const char prelude_src[] =
    "(function (codec, post, log) {\n"
    "'use strict'\n"
    "const [enc, dec] = codec\n"
    "const isArray = Array.isArray, now = Date.now, times = new Map, counts = new Map\n"
    "const text = (v, d) => isArray(v) ? d > 3 ? '[]' : '[' + v.map(x => text(x, d + 1)).join() + ']' : String(v)\n"
    "const put = level => (...a) => log(level, a.map(v => text(v, 0)).join(' '))\n"
    "const [debug, info, warn, error] = [0, 1, 2, 3].map(put)\n"
    "const hidden = (name, value) => Object.defineProperty(globalThis, name, { value, writable: true, configurable: true })\n"
    "hidden('console', { log: debug, debug, info, warn, error, exception: error,\n"
    "	assert(ok, ...a) { if (!ok) error(...a) },\n"
    "	trace() { debug(new Error().stack) },\n"
    "	time(k = 'default') { times.set(k, now()) },\n"
    "	timeEnd(k = 'default') { if (times.has(k)) debug(k + ': ' + (now() - times.get(k)) + 'ms'), times.delete(k) },\n"
    "	count(k = 'default') { counts.set(k, (counts.get(k) ?? 0) + 1); debug(k + ': ' + counts.get(k)) } })\n"
    "hidden('Qt', { platform: { os: 'linux' } })\n"
    "const ws = { onMessage: undefined, sendMessage(v) { post(enc(v)) } }\n"
    "hidden('WorkerScript', ws)\n"
    "return s => { if (typeof ws.onMessage === 'function') ws.onMessage(dec(s)) }\n"
    "})";

// ---- Queues ---------------------------------------------------------------
enum { M_LOAD, M_VALUE, M_READY, M_LOG_SCENE, M_LOG_QML };
typedef struct Msg Msg;
struct Msg {
	Msg* next;
	int kind;
	int n; // M_LOAD, M_READY: which change of source; M_LOG_*: level
	size_t len;
	char s[];
};
typedef struct { Msg *head, *tail; int n; size_t bytes; } Queue; // counts values and log lines only

static Msg* msg_new(int kind, int n, const char* s, size_t len) {
	Msg* m = xmalloc(sizeof *m + len + 1);
	*m = (Msg) {.kind = kind, .n = n, .len = len};
	if (len) memcpy(m->s, s, len);
	m->s[len] = 0;
	return m;
}
static bool counted(const Msg* m) { return m->kind != M_LOAD && m->kind != M_READY; }
static bool q_full(const Queue* q, const Msg* m) { return counted(m) && q->n && (q->n >= MAX_MSGS || q->bytes + m->len > MAX_BYTES); }
static void q_push(Queue* q, Msg* m) {
	if (q->tail) q->tail->next = m;
	else q->head = m;
	q->tail = m;
	if (counted(m)) q->n++, q->bytes += m->len;
}
static Msg* q_pop(Queue* q) {
	Msg* m = q->head;
	if (!m) return NULL;
	if (!(q->head = m->next)) q->tail = NULL;
	if (counted(m)) q->n--, q->bytes -= m->len;
	return m;
}
static void q_free(Queue* q) {
	for (Msg* m; (m = q_pop(q));) free(m);
}

typedef struct Worker {
	pthread_mutex_t mu; // guards the queues
	pthread_cond_t cv;  // only the worker waits: for messages, or for room in `out`
	Queue in, out;
	atomic_bool stop;   // written with the mutex held, so that no wait misses it
	int efd;            // readable while `out` may have something
	bool scripts;       // the thread's own: `stop` makes allocations fail
	// Main thread only:
	pthread_t th;
	bool running, dropped, failed;
	int gen;            // changes of source so far
	FdSrc* src;
} Worker;

// ---- In the thread --------------------------------------------------------
static void post(Worker* w, Msg* m) {
	pthread_mutex_lock(&w->mu);
	while (!w->stop && q_full(&w->out, m)) pthread_cond_wait(&w->cv, &w->mu);
	bool stop = w->stop, first = !w->out.head;
	if (!stop) q_push(&w->out, m);
	pthread_mutex_unlock(&w->mu);
	if (stop) free(m);
	else if (first) eventfd_write(w->efd, 1);
}
static void post_text(Worker* w, int kind, int n, const char* s) { post(w, msg_new(kind, n, s, strlen(s))); }

// Reports the pending exception. Nothing here may rely on an allocation: the runtime can be out of memory.
static void report(Worker* w, JSContext* c) {
	JSValue e = JS_GetException(c);
	bool null = JS_IsNull(e); // QuickJS throws it when there is no memory left for an Error
	const char* msg = null ? NULL : JS_ToCString(c, e);
	if (!msg) JS_FreeValue(c, JS_GetException(c));
	JSValue sv = JS_IsObject(e) ? JS_GetPropertyStr(c, e, "stack") : JS_UNDEFINED;
	const char* st = JS_IsString(sv) ? JS_ToCString(c, sv) : NULL;
	if (JS_HasException(c)) JS_FreeValue(c, JS_GetException(c));
	char loc[512] = "";
	for (const char* l = st; l && *l && !*loc;) { // the first frame in a file, like js_report
		const char* end = strchrnul(l, '\n');
		const char* sl = memchr(l, '/', (size_t) (end - l));
		if (sl) {
			int n = (int) (end - sl);
			if (sl[n - 1] == ')') n--;
			snprintf(loc, sizeof loc, "%.*s", n, sl);
			char* col = strrchr(loc, ':');
			if (col && strchr(loc, ':') != col) *col = 0;
		}
		l = *end ? end + 1 : end;
	}
	char* s = xasprintf("%s: %s", *loc ? loc : "WorkerScript", msg ? msg : null ? "out of memory (or null was thrown)" : "out of memory");
	post_text(w, M_LOG_SCENE, LOG_WARN, s);
	free(s);
	if (st) JS_FreeCString(c, st);
	if (msg) JS_FreeCString(c, msg);
	JS_FreeValue(c, sv);
	JS_FreeValue(c, e);
}

static JSValue js_post(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	size_t n;
	const char* s = JS_ToCStringLen(c, &n, argv[0]);
	if (!s) return JS_EXCEPTION;
	post(JS_GetContextOpaque(c), msg_new(M_VALUE, 0, s, n));
	JS_FreeCString(c, s);
	return JS_UNDEFINED;
}
static JSValue js_log(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	int32_t level;
	if (JS_ToInt32(c, &level, argv[0])) return JS_EXCEPTION;
	const char* s = JS_ToCString(c, argv[1]);
	if (!s) return JS_EXCEPTION;
	post_text(JS_GetContextOpaque(c), M_LOG_QML, level, s);
	JS_FreeCString(c, s);
	return JS_UNDEFINED;
}
static JSValue js_never(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) { return JS_FALSE; }

// QuickJS asks interrupted() only once in ten thousand turns of a loop, which takes minutes when each turn copies
// megabytes. With no memory left after `stop`, such turns end at once.
static bool halted(void* ud) { return ((Worker*) ud)->scripts && atomic_load_explicit(&((Worker*) ud)->stop, memory_order_relaxed); }
static void* mem_calloc(void* ud, size_t n, size_t size) { return halted(ud) ? NULL : calloc(n, size); }
static void* mem_alloc(void* ud, size_t size) { return halted(ud) ? NULL : malloc(size); }
static void mem_free(void* ud, void* p) { free(p); }
static void* mem_realloc(void* ud, void* p, size_t size) { return size > malloc_usable_size(p) && halted(ud) ? NULL : realloc(p, size); }
static size_t mem_size(const void* p) { return malloc_usable_size((void*) p); }
static const JSMallocFunctions mem = {mem_calloc, mem_alloc, mem_free, mem_realloc, mem_size};
static int interrupted(JSContext* c, void* ud) { return atomic_load_explicit(&((Worker*) ud)->stop, memory_order_relaxed); }

// Regular files only: opening or reading anything else could block for good.
static char* slurp(const char* path, size_t* len, const char** error) {
	struct stat st;
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0 || fstat(fd, &st)) *error = strerror(errno);
	else if (!S_ISREG(st.st_mode)) *error = "not a regular file";
	else if (st.st_size > MAX_FILE) *error = "the file is too large";
	else {
		char* s = xmalloc((size_t) st.st_size + 1);
		size_t n = 0;
		for (ssize_t r; n < (size_t) st.st_size; n += (size_t) r) {
			r = read(fd, s + n, (size_t) st.st_size - n);
			if (r < 0 && errno == EINTR) r = 0;
			else if (r <= 0) break;
		}
		close(fd);
		s[n] = 0;
		*len = n;
		return s;
	}
	if (fd >= 0) close(fd);
	return NULL;
}
static bool has_scheme(const char* s) {
	size_t n = strcspn(s, ":/?#");
	return n > 1 && s[n] == ':';
}
static char* mod_name(JSContext* c, const char* base, const char* name, void* ud) {
	char* p = url_to_path(name);
	if (!p && has_scheme(name)) {
		JS_ThrowReferenceError(c, "cannot import '%s': only local files can be loaded", name);
		return NULL;
	}
	if (!p) {
		char* dir = path_dir(base);
		p = path_join(dir, name);
		free(dir);
	}
	char* norm = path_norm(p);
	char* r = js_strdup(c, norm);
	free(norm);
	free(p);
	return r;
}
static JSModuleDef* mod_load(JSContext* c, const char* path, void* ud) {
	size_t n;
	const char* error;
	char* s = slurp(path, &n, &error);
	if (!s) {
		JS_ThrowReferenceError(c, "cannot import '%s': %s", path, error);
		return NULL;
	}
	JSValue v = JS_Eval(c, s, n, path, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
	free(s);
	if (JS_IsException(v)) return NULL;
	JSModuleDef* m = JS_VALUE_GET_PTR(v);
	JS_FreeValue(c, v); // the context keeps it
	return m;
}

static void run_jobs(Worker* w, JSRuntime* r) {
	JSContext* c;
	for (int e; !w->stop && (e = JS_ExecutePendingJob(r, &c));)
		if (e < 0) report(w, c);
}
// True if the pending exception says that a `let` or `const` of an earlier source is declared again.
static bool redeclared(JSContext* c) {
	JSValue e = JS_GetException(c), m = JS_IsObject(e) ? JS_GetPropertyStr(c, e, "message") : JS_UNDEFINED;
	const char* s = JS_IsString(m) ? JS_ToCString(c, m) : NULL;
	bool yes = s && starts_with(s, "redeclaration of");
	if (s) JS_FreeCString(c, s);
	JS_FreeValue(c, m);
	if (yes) JS_FreeValue(c, e);
	else JS_Throw(c, e);
	return yes;
}
static void load(Worker* w, JSContext* c, const char* url) {
	const char* error = "only local files can be loaded";
	size_t n;
	char *path = url_to_path(url), *s = path ? slurp(path, &n, &error) : NULL;
	if (!s) {
		char* m = xasprintf("%s: %s", path ? path : url, error);
		post_text(w, M_LOG_SCENE, LOG_WARN, m);
		free(m);
		free(path);
		return;
	}
	bool mod = ends_with(path, ".mjs");
	JSValue v = JS_Eval(c, s, n, path, mod ? JS_EVAL_TYPE_MODULE : JS_EVAL_TYPE_GLOBAL);
	if (!mod && JS_IsException(v) && redeclared(c)) {
		// Sources share their globals, but each may declare the same names. Nothing has run yet; in a block
		// `var` and functions still reach the global object.
		char* b = xasprintf("{%s\n}", s);
		v = JS_Eval(c, b, strlen(b), path, JS_EVAL_TYPE_GLOBAL);
		free(b);
	}
	free(s);
	free(path);
	if (JS_IsException(v)) report(w, c);
	run_jobs(w, JS_GetRuntime(c));
	if (mod && JS_PromiseState(c, v) == JS_PROMISE_REJECTED) {
		JS_Throw(c, JS_PromiseResult(c, v));
		report(w, c);
	}
	JS_FreeValue(c, v);
}
// Returns the function that delivers messages, or an exception.
static JSValue setup(JSContext* c) {
	JSValue make = JS_Eval(c, codec_src, sizeof codec_src - 1, "<worker>", JS_EVAL_TYPE_GLOBAL);
	JSValue init = JS_Eval(c, prelude_src, sizeof prelude_src - 1, "<worker>", JS_EVAL_TYPE_GLOBAL);
	JSValue never = JS_NewCFunction(c, js_never, "opaque", 1);
	JSValue a[] = {JS_Call(c, make, JS_UNDEFINED, 1, (JSValueConst*) &never), JS_NewCFunction(c, js_post, "post", 1), JS_NewCFunction(c, js_log, "log", 2)};
	JSValue deliver = JS_Call(c, init, JS_UNDEFINED, LEN(a), (JSValueConst*) a);
	for (int i = 0; i < LEN(a); i++) JS_FreeValue(c, a[i]);
	JS_FreeValue(c, never);
	JS_FreeValue(c, init);
	JS_FreeValue(c, make);
	return deliver;
}
static void* thread(void* ud) {
	Worker* w = ud;
	pthread_setname_np(pthread_self(), "qs-worker");
	JSRuntime* r = JS_NewRuntime2(&mem, w);
	JSContext* c = r ? JS_NewContext(r) : NULL;
	if (!c) {
		post_text(w, M_LOG_SCENE, LOG_ERROR, "WorkerScript: out of memory");
		if (r) JS_FreeRuntime(r);
		return NULL;
	}
	JS_SetMaxStackSize(r, JS_STACK);
	JS_SetMemoryLimit(r, MEM_LIMIT);
	JS_SetInterruptHandler(r, interrupted, w);
	JS_SetModuleLoaderFunc(r, mod_name, mod_load, NULL);
	JS_SetContextOpaque(c, w);
	JSValue deliver = setup(c);
	if (JS_IsException(deliver)) report(w, c);
	w->scripts = true;
	pthread_mutex_lock(&w->mu);
	while (!w->stop) {
		Msg* m = q_pop(&w->in);
		if (!m) {
			pthread_cond_wait(&w->cv, &w->mu);
			continue;
		}
		pthread_mutex_unlock(&w->mu);
		if (m->kind == M_LOAD) {
			load(w, c, m->s);
			post(w, msg_new(M_READY, m->n, NULL, 0)); // also after an error
		} else {
			JSValue s = JS_NewStringLen(c, m->s, m->len);
			JSValue v = JS_IsException(s) ? s : JS_Call(c, deliver, JS_UNDEFINED, 1, (JSValueConst*) &s);
			if (JS_IsException(v)) report(w, c);
			else JS_FreeValue(c, v);
			JS_FreeValue(c, s);
			run_jobs(w, r);
		}
		free(m);
		pthread_mutex_lock(&w->mu);
	}
	pthread_mutex_unlock(&w->mu);
	w->scripts = false;
	JS_FreeValue(c, deliver);
	JS_FreeContext(c);
	JS_FreeRuntime(r);
	return NULL;
}

// ---- In the main thread ---------------------------------------------------
enum { WS_SOURCE, WS_READY, WS_NSLOTS };
typedef struct { QObj o; Worker* w; } Script;

static struct { JSValue enc, dec; int users; } codec; // made for the first worker, freed with the last
static JSValue js_opaque(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) { return JS_NewBool(c, js_obj(argv[0]) != NULL); }
static void codec_ref(void) {
	if (codec.users++) return;
	JSValue make = JS_Eval(js, codec_src, sizeof codec_src - 1, "<worker>", JS_EVAL_TYPE_GLOBAL);
	JSValue f = JS_NewCFunction(js, js_opaque, "opaque", 1);
	JSValue pair = JS_Call(js, make, JS_UNDEFINED, 1, (JSValueConst*) &f);
	codec.enc = js_at(pair, 0);
	codec.dec = js_at(pair, 1);
	JS_FreeValue(js, pair);
	JS_FreeValue(js, f);
	JS_FreeValue(js, make);
}
static void codec_unref(void) {
	if (--codec.users) return;
	JS_FreeValue(js, codec.enc);
	JS_FreeValue(js, codec.dec);
}

static Msg* take(Worker* w) {
	pthread_mutex_lock(&w->mu);
	Msg* m = q_pop(&w->out);
	pthread_cond_signal(&w->cv);
	pthread_mutex_unlock(&w->mu);
	return m;
}
static void deliver(void* ud, int fd, uint32_t events) {
	QObj* o = ud;
	Worker* w = ((Script*) o)->w;
	eventfd_t v;
	eventfd_read(fd, &v);
	double t0 = now_ms();
	obj_ref(o);
	for (Msg* m; (m = take(w));) {
		switch (m->kind) {
		case M_LOG_SCENE: log_raw((LogLevel) m->n, "scene", m->s); break;
		case M_LOG_QML: log_raw((LogLevel) m->n, "qml", m->s); break;
		case M_READY:
			if (m->n == w->gen) set_bool(o, WS_READY, true);
			break;
		default: {
			JSValue s = js_strn(m->s, m->len);
			JS_UpdateStackTop(rt);
			JSValue x = JS_Call(js, codec.dec, JS_UNDEFINED, 1, (JSValueConst*) &s);
			JS_FreeValue(js, s);
			if (JS_IsException(x)) js_report("WorkerScript");
			else emit_name(o, "message", 1, (JSValueConst*) &x);
			JS_FreeValue(js, x);
		}
		}
		free(m);
		if (!obj_alive(o)) break; // and `w` is gone
		if (now_ms() - t0 > SLICE_MS) {
			eventfd_write(w->efd, 1);
			break;
		}
	}
	obj_unref(o);
}

static Worker* worker(QObj* o) {
	Script* s = (Script*) o;
	if (s->w) return s->w;
	Worker* w = s->w = xcalloc(1, sizeof *w);
	pthread_mutex_init(&w->mu, NULL);
	pthread_cond_init(&w->cv, NULL);
	w->efd = -1;
	codec_ref();
	return w;
}
static void start(QObj* o) {
	Worker* w = worker(o);
	if (w->running) return;
	if (w->efd < 0) w->efd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	int e = w->efd < 0 ? errno : 0;
	if (!e) {
		sigset_t all, old;
		pthread_attr_t at;
		pthread_attr_init(&at);
		pthread_attr_setstacksize(&at, THREAD_STACK);
		sigfillset(&all);
		pthread_sigmask(SIG_SETMASK, &all, &old);
		e = pthread_create(&w->th, &at, thread, w);
		pthread_sigmask(SIG_SETMASK, &old, NULL);
		pthread_attr_destroy(&at);
	}
	if (!e) {
		w->running = true;
		w->src = loop_add_fd(w->efd, EPOLLIN, deliver, o);
	} else if (!w->failed) {
		w->failed = true;
		warn("WorkerScript: cannot start a thread: %s", strerror(e));
	}
}
static bool give(Worker* w, Msg* m) {
	pthread_mutex_lock(&w->mu);
	bool ok = !q_full(&w->in, m);
	if (ok) q_push(&w->in, m);
	pthread_cond_signal(&w->cv);
	pthread_mutex_unlock(&w->mu);
	if (!ok) free(m);
	return ok;
}

static void source_changed(QObj* o, int slot) {
	if (!(o->fl & OF_COMPLETE)) return;
	const Str* url = o->v[WS_SOURCE].s;
	Worker* w = worker(o);
	w->gen++; // without a source it never becomes ready, but the previous one still answers
	if (str_len(url)) {
		give(w, msg_new(M_LOAD, w->gen, str_c(url), (size_t) str_len(url)));
		start(o);
	}
	set_bool(o, WS_READY, false); // last: a handler may destroy the object
}
static void ws_complete(QObj* o) {
	const Str* url = o->v[WS_SOURCE].s;
	Worker* w = ((Script*) o)->w;
	if (str_len(url)) {
		w = worker(o);
		Queue early = w->in; // messages sent before the source was known; the thread is not running yet
		w->in = (Queue) {0};
		q_push(&w->in, msg_new(M_LOAD, ++w->gen, str_c(url), (size_t) str_len(url)));
		for (Msg* m; (m = q_pop(&early));) m->next = NULL, q_push(&w->in, m);
	}
	if (w) start(o);
}
static void ws_destroy(QObj* o) {
	Worker* w = ((Script*) o)->w;
	if (!w) return;
	((Script*) o)->w = NULL;
	loop_del_fd(w->src);
	if (w->running) {
		pthread_mutex_lock(&w->mu);
		w->stop = true;
		pthread_cond_signal(&w->cv);
		pthread_mutex_unlock(&w->mu);
		pthread_join(w->th, NULL);
	}
	if (w->efd >= 0) close(w->efd);
	q_free(&w->in);
	q_free(&w->out);
	pthread_cond_destroy(&w->cv);
	pthread_mutex_destroy(&w->mu);
	free(w);
	codec_unref();
}
static JSValue ws_send(QObj* o, int argc, JSValueConst* argv) {
	worker(o);
	// A getter in the value can destroy the object, and the codec with it
	JSValueConst v = ARG(0);
	JSValue enc = JS_DupValue(js, codec.enc);
	obj_ref(o);
	JSValue t = JS_Call(js, enc, JS_UNDEFINED, 1, &v);
	Worker* w = obj_alive(o) ? ((Script*) o)->w : NULL;
	size_t n;
	const char* s = JS_IsException(t) ? NULL : JS_ToCStringLen(js, &n, t);
	if (s && w) {
		if (!give(w, msg_new(M_VALUE, 0, s, n)) && !w->dropped) {
			const char* url = str_c(o->v[WS_SOURCE].s);
			w->dropped = true;
			warn("WorkerScript: %s does not keep up, messages are dropped", *url ? url : "the script");
		}
		if (o->fl & OF_COMPLETE) start(o);
	}
	JSValue r = s ? JS_UNDEFINED : JS_EXCEPTION;
	if (s) JS_FreeCString(js, s);
	JS_FreeValue(js, t);
	JS_FreeValue(js, enc);
	obj_unref(o);
	return r;
}

static const PropDef ws_props[] = {{WS_SOURCE, "source", T_URL, .changed = source_changed}, {WS_READY, "ready", T_BOOL, PF_RO}};
static const SigDef ws_sigs[] = {{"message", "messageObject"}};
static const MethodDef ws_methods[] = {{"sendMessage", ws_send, 1}};
#define WORKER_SCRIPT(mod) {.name = "WorkerScript", .module = mod, .size = sizeof(Script), .nslots = WS_NSLOTS, PROPS(ws_props), SIGS(ws_sigs), METHODS(ws_methods), .complete = ws_complete, .destroy = ws_destroy}
static TypeDef t_script = WORKER_SCRIPT("QtQml.WorkerScript"), t_script_quick = WORKER_SCRIPT("QtQuick");

void reg_worker(void) {
	type_register(&t_script);
	type_register(&t_script_quick);
}
