// net: HTTP(S) client on libcurl's multi-socket interface, and XMLHttpRequest for QML's JavaScript.
//
// libcurl is opened on first use and never linked. Its callbacks only collect data: everything that can
// run foreign code (reply functions, JS) is delivered from loop_defer, outside of libcurl.
#include "net.h"
#include "engine_int.h"
#include "loop.h"
#define CURL_DISABLE_TYPECHECK
#include <ctype.h>
#include <curl/curl.h>
#include <dlfcn.h>
#include <iconv.h>
#include <sys/stat.h>

#define DEF_LIMIT ((size_t) 64 << 20)
#define CACHE_TOTAL ((size_t) 8 << 20)
#define CACHE_ENTRY ((size_t) 4 << 20)
#define MAX_REDIRECTS 10L
#define USER_AGENT "Mozilla/5.0" // what Qt sends

// ---- libcurl ----------------------------------------------------------------------
#define CURL_FNS(X) \
	X(global_init) X(global_cleanup) X(slist_append) X(slist_free_all) X(easy_init) X(easy_cleanup) X(easy_setopt) X(easy_getinfo) \
	X(easy_strerror) X(easy_perform) X(multi_init) X(multi_cleanup) X(multi_setopt) X(multi_add_handle) X(multi_remove_handle) \
	X(multi_socket_action) X(multi_assign) X(multi_info_read)
static struct {
#define X(n) typeof(curl_##n)* n;
	CURL_FNS(X)
#undef X
} C;
static CURLM* multi;
static Tmr curl_tmr;
static char* load_err;
static int nreqs;     // NetReq not yet freed
static bool closing;  // the engine is gone: clean up with the last request

static void collect(void);
static void on_fd(void* ud, int fd, uint32_t ev) {
	int run, m = (ev & EPOLLIN ? CURL_CSELECT_IN : 0) | (ev & EPOLLOUT ? CURL_CSELECT_OUT : 0) | (ev & (EPOLLERR | EPOLLHUP) ? CURL_CSELECT_ERR : 0);
	C.multi_socket_action(multi, fd, m, &run);
	collect();
}
static void on_timeout(void* ud) {
	int run;
	C.multi_socket_action(multi, CURL_SOCKET_TIMEOUT, 0, &run);
	collect();
}
static int on_socket(CURL* e, curl_socket_t s, int what, void* ud, void* src) {
	if (what == CURL_POLL_REMOVE) {
		loop_del_fd(src);
		C.multi_assign(multi, s, NULL);
		return 0;
	}
	uint32_t ev = (what & CURL_POLL_IN ? (uint32_t) EPOLLIN : 0) | (what & CURL_POLL_OUT ? (uint32_t) EPOLLOUT : 0);
	if (src) loop_mod_fd(src, ev);
	else C.multi_assign(multi, s, loop_add_fd(s, ev, on_fd, NULL));
	return 0;
}
static int on_timer(CURLM* m, long ms, void* ud) {
	if (ms < 0) timer_stop(&curl_tmr);
	else timer_start(&curl_tmr, (double) ms, 0, on_timeout, NULL);
	return 0;
}
static bool curl_ready(void) {
	static void* lib;
	if (multi) return true;
	free(load_err);
	load_err = NULL;
	if (!lib) {
		void* h = dlopen("libcurl.so.4", RTLD_NOW | RTLD_LOCAL);
		if (!h) {
			const char* e = dlerror();
			load_err = xasprintf("no network support: %s", e ? e : "libcurl.so.4 cannot be loaded");
			return false;
		}
#define X(n) \
	if (!(C.n = (typeof(C.n)) dlsym(h, "curl_" #n))) { \
		load_err = xstrdup("no network support: libcurl lacks curl_" #n); \
		dlclose(h); \
		return false; \
	}
		CURL_FNS(X)
#undef X
		lib = h; // stays: TLS libraries do not survive being unloaded
	}
	if (C.global_init(CURL_GLOBAL_DEFAULT)) {
		load_err = xstrdup("no network support: libcurl does not start");
		return false;
	}
	if (!(multi = C.multi_init())) {
		C.global_cleanup();
		load_err = xstrdup("no network support: libcurl does not start");
		return false;
	}
	C.multi_setopt(multi, CURLMOPT_SOCKETFUNCTION, on_socket);
	C.multi_setopt(multi, CURLMOPT_TIMERFUNCTION, on_timer);
	C.multi_setopt(multi, CURLMOPT_MAX_HOST_CONNECTIONS, 6L);
	C.multi_setopt(multi, CURLMOPT_MAX_TOTAL_CONNECTIONS, 16L);
	C.multi_setopt(multi, CURLMOPT_MAXCONNECTS, 6L);
	return true;
}

// ---- Replies and the image cache ----------------------------------------------------
typedef struct Blob { int refs, status; char *url, *reason, *err; Buf head, body; } Blob; // a reply; shared with the cache
static Blob* blob_ref(Blob* b) { return b->refs++, b; }
static void blob_unref(Blob* b) {
	if (!b || --b->refs) return;
	free(b->url);
	free(b->reason);
	free(b->err);
	buf_free(&b->head);
	buf_free(&b->body);
	free(b);
}
static Blob* blob_new(void) {
	Blob* b = xcalloc(1, sizeof *b);
	b->refs = 1;
	return b;
}
// Next "Name: value" line; the lengths exclude blanks around the value.
static bool head_next(const char** p, const char** n, int* nl, const char** v, int* vl) {
	while (*p && **p) {
		const char *s = *p, *e = strchrnul(s, '\n'), *c = memchr(s, ':', (size_t) (e - s));
		*p = *e ? e + 1 : e;
		if (!c || c == s) continue;
		*n = s, *nl = (int) (c - s);
		for (c++; c < e && (*c == ' ' || *c == '\t'); c++) {}
		while (e > c && isspace((unsigned char) e[-1])) e--;
		*v = c, *vl = (int) (e - c);
		return true;
	}
	return false;
}
static bool is_name(const char* n, int nl, const char* want) { return (int) strlen(want) == nl && !strncasecmp(n, want, (size_t) nl); }

typedef struct { char* url; Blob* b; double from, till; } Cached;
static Vec(Cached) cache; // least recently used first
static size_t cache_size;
static size_t blob_size(const Blob* b) { return b->body.n + b->head.n + 256; }
static void cache_del(int i) {
	cache_size -= blob_size(cache.d[i].b);
	free(cache.d[i].url);
	blob_unref(cache.d[i].b);
	vec_del(&cache, i);
}
static Blob* cache_get(const char* url) {
	double now = wall_ms();
	for (int i = 0; i < cache.n; i++) {
		if (strcmp(cache.d[i].url, url)) continue;
		if (now >= cache.d[i].till || now < cache.d[i].from) { // expired, or the clock was set back
			cache_del(i);
			return NULL;
		}
		Cached c = cache.d[i];
		vec_del(&cache, i);
		vec_push(&cache, c);
		return blob_ref(c.b);
	}
	return NULL;
}
static double fresh_seconds(const Blob* b) { // 0: must not be reused
	double age = 0, max = 0;
	const char *p = b->head.d, *n, *v;
	int nl, vl;
	while (head_next(&p, &n, &nl, &v, &vl)) {
		if (is_name(n, nl, "age")) age = MAX(strtod(v, NULL), 0);
		else if (is_name(n, nl, "vary") && memchr(v, '*', (size_t) vl)) return 0;
		else if (is_name(n, nl, "cache-control")) {
			for (const char *s = v, *end = v + vl; s < end;) {
				while (s < end && (*s == ',' || *s == ' ' || *s == '\t')) s++;
				const char* c = memchr(s, ',', (size_t) (end - s));
				int l = (int) ((c ? c : end) - s);
				if (l >= 8 && (!strncasecmp(s, "no-store", 8) || !strncasecmp(s, "no-cache", 8))) return 0;
				if (l > 8 && !strncasecmp(s, "max-age=", 8)) max = (double) strtoul(s + 8 + (s[8] == '"'), NULL, 10);
				s += l;
			}
		}
	}
	return CLAMP(max - age, 0, 86400);
}
static void cache_put(const char* url, Blob* b) {
	double s = fresh_seconds(b), now = wall_ms();
	if (s <= 0 || blob_size(b) > CACHE_ENTRY) return;
	for (int i = cache.n - 1; i >= 0; i--)
		if (!strcmp(cache.d[i].url, url) || now >= cache.d[i].till) cache_del(i);
	while (cache.n && cache_size + blob_size(b) > CACHE_TOTAL) cache_del(0);
	if (b->body.n + 1 < b->body.cap) { // drop the growth reserve
		b->body.d = xrealloc(b->body.d, b->body.n + 1);
		b->body.cap = b->body.n + 1;
	}
	Cached c = {xstrdup(url), blob_ref(b), now, now + s * 1000};
	vec_push(&cache, c);
	cache_size += blob_size(b);
}

// ---- Requests -------------------------------------------------------------------------
struct NetReq {
	CURL* e; // NULL once finished
	struct curl_slist* hl;
	Blob* b;
	char* url;
	size_t limit;
	bool queued, done, running, cacheable, too_big;
	NetFn fn;
	void (*ev)(NetReq* r); // XMLHttpRequest: more data, or `done`
	void* ud;
	char err[CURL_ERROR_SIZE];
};
static void cleanup(void) {
	if (!closing || nreqs) return;
	closing = false;
	while (cache.n) cache_del(cache.n - 1);
	vec_free(&cache);
	free(load_err);
	load_err = NULL;
	if (!multi) return;
	C.multi_cleanup(multi);
	multi = NULL;
	timer_stop(&curl_tmr);
	C.global_cleanup();
}
static void detach(NetReq* r) {
	if (!r->e) return;
	if (multi) C.multi_remove_handle(multi, r->e);
	C.easy_cleanup(r->e);
	C.slist_free_all(r->hl);
	r->e = NULL;
	r->hl = NULL;
}
static void fire(void* ud);
static void req_free(NetReq* r) {
	detach(r);
	loop_defer_cancel(fire, r);
	blob_unref(r->b);
	free(r->url);
	free(r);
	nreqs--;
	cleanup();
}
static void fire(void* ud) {
	NetReq* r = ud;
	r->queued = false;
	if (!r->done) {
		r->ev(r); // may cancel r
		return;
	}
	r->running = true; // net_cancel is a no-op from here on
	if (r->ev) r->ev(r);
	else {
		Blob* b = r->b;
		NetReply p = {b->status, b->head.d ? b->head.d : "", b->body.d ? b->body.d : "", b->body.n, b->err, b->url};
		r->fn(r->ud, &p);
	}
	req_free(r);
}
static void queue(NetReq* r) {
	if (r->queued) return;
	r->queued = true;
	loop_defer(fire, r);
}
void net_cancel(NetReq* r) {
	if (r && !r->running) req_free(r);
}

static size_t on_header(char* p, size_t sz, size_t n, void* ud) {
	Blob* b = ((NetReq*) ud)->b;
	n *= sz;
	if (b->body.n) return n; // trailers
	size_t l = n;
	while (l && (p[l - 1] == '\n' || p[l - 1] == '\r')) l--;
	if (l >= 5 && !memcmp(p, "HTTP/", 5)) { // a new reply: after a redirect or a 1xx one
		buf_free(&b->head);
		free(b->reason);
		const char *s = memchr(p, ' ', l), *t = s ? memchr(s + 1, ' ', (size_t) (p + l - s - 1)) : NULL;
		b->status = s ? CLAMP((int) strtol(s, NULL, 10), 0, 999) : 0;
		b->reason = t ? xstrndup(t + 1, (size_t) (p + l - t - 1)) : NULL;
	} else if (l) {
		buf_add(&b->head, p, l);
		buf_putc(&b->head, '\n');
	}
	return n;
}
static size_t on_body(char* p, size_t sz, size_t n, void* ud) {
	NetReq* r = ud;
	n *= sz;
	if (n > r->limit - r->b->body.n) {
		r->too_big = true;
		return CURL_WRITEFUNC_ERROR;
	}
	buf_add(&r->b->body, p, n);
	if (r->ev && multi) queue(r);
	return n;
}
static void finish(NetReq* r, CURLcode c) {
	Blob* b = r->b;
	long code = 0, hops = 0;
	char* url = NULL;
	C.easy_getinfo(r->e, CURLINFO_RESPONSE_CODE, &code);
	C.easy_getinfo(r->e, CURLINFO_REDIRECT_COUNT, &hops);
	C.easy_getinfo(r->e, CURLINFO_EFFECTIVE_URL, &url);
	b->status = (int) code;
	b->url = xstrdup(url ? url : r->url);
	if (c) {
		b->err = r->too_big || c == CURLE_FILESIZE_EXCEEDED ? xasprintf("the reply is larger than %zu bytes", r->limit) : xstrdup(*r->err ? r->err : C.easy_strerror(c));
		if (r->fn) buf_free(&b->body);
	} else if (r->cacheable && code == 200) cache_put(hops ? b->url : r->url, b); // a redirect itself is not cached
	detach(r);
	r->done = true;
}
static void collect(void) {
	int left;
	for (CURLMsg* m; multi && (m = C.multi_info_read(multi, &left));) {
		if (m->msg != CURLMSG_DONE) continue;
		CURLcode c = m->data.result;
		NetReq* r = NULL;
		C.easy_getinfo(m->easy_handle, CURLINFO_PRIVATE, &r);
		finish(r, c);
		queue(r);
	}
}

static bool is_http(const char* u) { return !strncasecmp(u, "http://", 7) || !strncasecmp(u, "https://", 8); }
static bool is_token(const char* s) {
	if (!*s) return false;
	for (; *s; s++)
		if (!isalnum((unsigned char) *s) && !strchr("!#$%&'*+-.^_`|~", *s)) return false;
	return true;
}
// Percent-encodes what QUrl would accept but libcurl refuses, leaving the host alone.
static char* url_fix(const char* u) {
	const char* h = strstr(u, "://");
	size_t skip = h ? (size_t) (h + 3 - u) + strcspn(h + 3, "/?#") : 0;
	Buf b = {0};
	buf_add(&b, u, skip);
	for (const char* p = u + skip; *p; p++) {
		unsigned char c = (unsigned char) *p;
		if (c <= 0x20 || c >= 0x7f || strchr("\"<>\\^`{|}", c)) buf_printf(&b, "%%%02X", c);
		else buf_putc(&b, (char) c);
	}
	return b.d ? b.d : xstrdup("");
}
static NetReq* req_new(const char* url, size_t limit, void* ud) {
	NetReq* r = xcalloc(1, sizeof *r);
	r->b = blob_new();
	r->url = url_fix(url);
	r->limit = limit ? limit : DEF_LIMIT;
	r->ud = ud;
	nreqs++;
	return r;
}
static void req_fail(NetReq* r, const char* err) {
	r->b->err = xstrdup(err);
	r->b->url = xstrdup(r->url);
	r->done = true;
}
static bool add_header(NetReq* r, const char* line) {
	struct curl_slist* l = C.slist_append(r->hl, line);
	if (l) r->hl = l;
	return l != NULL;
}
static bool add_headers(NetReq* r, const char* h) {
	bool ok = true, type = false;
	const char *n, *v;
	int nl, vl;
	while (ok && head_next(&h, &n, &nl, &v, &vl)) {
		type |= is_name(n, nl, "content-type");
		char* l = vl ? xasprintf("%.*s: %.*s", nl, n, vl, v) : xasprintf("%.*s;", nl, n); // libcurl's spelling of an empty value
		ok = add_header(r, l);
		free(l);
	}
	return ok && (type || add_header(r, "Content-Type:")) && add_header(r, "Expect:"); // no defaults of libcurl's
}
// Prepares the transfer; on failure the request is done, with an error.
static bool req_setup(NetReq* r, const char* method, const char* headers, const void* body, size_t len) {
	if (!is_http(r->url)) return req_fail(r, "only http and https are supported"), false;
	if (!is_token(method)) return req_fail(r, "invalid method"), false;
	if (!curl_ready()) return req_fail(r, load_err), false;
	CURL* e = r->e = C.easy_init();
	if (!e) return req_fail(r, "out of memory"), false;
	bool ok = true;
#define SET(o, v) (ok = ok && C.easy_setopt(e, CURLOPT_##o, v) == CURLE_OK)
	SET(URL, r->url);
	SET(PROTOCOLS_STR, "http,https");
	SET(REDIR_PROTOCOLS_STR, "http,https");
	SET(FOLLOWLOCATION, CURLFOLLOW_OBEYCODE);
	SET(MAXREDIRS, MAX_REDIRECTS);
	SET(SSL_VERIFYPEER, 1L);
	SET(SSL_VERIFYHOST, 2L);
	SET(CONNECTTIMEOUT, 20L);
	SET(NOSIGNAL, 1L);
	SET(USERAGENT, USER_AGENT);
	SET(MAXFILESIZE_LARGE, (curl_off_t) r->limit);
	SET(HEADERFUNCTION, on_header);
	SET(HEADERDATA, r);
	SET(WRITEFUNCTION, on_body);
	SET(WRITEDATA, r);
	SET(ERRORBUFFER, r->err);
	SET(PRIVATE, r);
	if (r->fn) { // XMLHttpRequest may be a long poll
		SET(LOW_SPEED_LIMIT, 1L);
		SET(LOW_SPEED_TIME, 60L);
	}
	bool get = !strcmp(method, "GET"), head = !strcmp(method, "HEAD"), post = !strcmp(method, "POST");
	if (head) SET(NOBODY, 1L);
	else if (!get) {
		if (len || post || !strcmp(method, "PUT") || !strcmp(method, "PATCH")) {
			SET(POST, 1L);
			SET(POSTFIELDSIZE_LARGE, (curl_off_t) len);
			SET(COPYPOSTFIELDS, len ? body : "");
		}
		if (!post) SET(CUSTOMREQUEST, method);
	}
	ok = ok && add_headers(r, headers);
	SET(HTTPHEADER, r->hl);
#undef SET
	C.easy_setopt(e, CURLOPT_ACCEPT_ENCODING, ""); // optional: whatever libcurl can decode
	if (ok) return true;
	C.easy_cleanup(e);
	C.slist_free_all(r->hl);
	r->e = NULL;
	r->hl = NULL;
	req_fail(r, "libcurl refuses the request or is too old");
	return false;
}
static void req_go(NetReq* r) { // on the event loop
	if (!r->e) queue(r);
	else if (C.multi_add_handle(multi, r->e)) {
		detach(r);
		req_fail(r, "libcurl refuses the request");
		queue(r);
	}
}
NetReq* net_start(const char* method, const char* url, const char* headers, const void* body, size_t len, size_t limit, NetFn fn, void* ud) {
	NetReq* r = req_new(url, limit, ud);
	r->fn = fn;
	r->cacheable = !strcmp(method, "GET") && !(headers && *headers) && !len;
	Blob* hit = r->cacheable ? cache_get(r->url) : NULL;
	if (hit && hit->body.n <= r->limit) {
		blob_unref(r->b);
		r->b = hit;
		r->done = true;
	} else {
		blob_unref(hit);
		req_setup(r, method, headers, body, len);
	}
	req_go(r);
	return r;
}

// ---- XMLHttpRequest ---------------------------------------------------------------------
enum { UNSENT, OPENED, HEADERS_RECEIVED, LOADING, DONE };
enum { SYNTAX_ERR = 12, INVALID_STATE_ERR = 11 };
typedef struct Guard Guard;
typedef struct Xhr {
	JSValue self; // borrowed
	int state;
	bool sent, err, async, held;
	unsigned gen; // changes when the current request is given up
	char *method, *url, *type;
	Vec(struct { char *n, *v; }) out;
	Vec(struct { char *n, *v; }) in;
	NetReq* net;
	Blob* b;
	QObj* owner; // whose code created it; may be NULL
	Guard* guard;
} Xhr;
struct Guard { QObj o; Xhr* x; }; // child of the owner while a request runs
static JSClassID cls_xhr, cls_live;
static Vec(JSValue) live; // objects with a request; referenced through the cls_live object, so that the GC sees them

static void xhr_release(Xhr* x);
static void guard_destroy(QObj* o) {
	Xhr* x = ((Guard*) o)->x;
	((Guard*) o)->x = NULL;
	if (!x) return;
	x->guard = NULL;
	x->gen++;
	xhr_release(x);
}
static TypeDef t_guard = {.name = "XMLHttpRequestGuard", .size = sizeof(Guard), .destroy = guard_destroy};

#define clear_pairs(l) \
	do { \
		for (int _k = 0; _k < (l)->n; _k++) free((l)->d[_k].n), free((l)->d[_k].v); \
		vec_free(l); \
	} while (0)
static void xhr_hold(Xhr* x) {
	if (x->held) return;
	x->held = true;
	vec_push(&live, JS_DupValue(js, x->self));
}
// The request is over: cancels it if it still runs and drops the references. May free x.
static void xhr_release(Xhr* x) {
	if (x->net) net_cancel(x->net);
	x->net = NULL;
	if (x->guard) {
		Guard* g = x->guard;
		g->x = NULL;
		x->guard = NULL;
		obj_destroy(&g->o);
	}
	if (!x->held) return;
	x->held = false;
	for (int i = 0; i < live.n; i++) {
		if (JS_VALUE_GET_PTR(live.d[i]) != JS_VALUE_GET_PTR(x->self)) continue;
		JSValue v = live.d[i];
		vec_del(&live, i);
		JS_FreeValueRT(rt, v);
		break;
	}
}
static void xhr_fin(JSRuntime* r, JSValueConst v) {
	Xhr* x = JS_GetOpaque(v, cls_xhr);
	if (!x) return;
	if (x->guard) x->guard->x = NULL;
	if (x->net) net_cancel(x->net);
	clear_pairs(&x->out);
	clear_pairs(&x->in);
	blob_unref(x->b);
	if (x->owner) obj_unref(x->owner);
	free(x->method);
	free(x->url);
	free(x->type);
	free(x);
}
static void live_mark(JSRuntime* r, JSValueConst v, JS_MarkFunc* f) {
	for (int i = 0; i < live.n; i++) JS_MarkValue(r, live.d[i], f);
}
static void live_fin(JSRuntime* r, JSValueConst v) { // the JS context goes away
	typeof(live) l = live;
	memset(&live, 0, sizeof live);
	for (int i = 0; i < l.n; i++) JS_FreeValueRT(r, l.d[i]);
	vec_free(&l);
	closing = true;
	cleanup();
}

static JSValue dom_throw(int code, const char* msg) {
	JSValue e = JS_NewError(js);
	js_set(e, "message", js_str(msg));
	js_set(e, "code", JS_NewInt32(js, code));
	return JS_Throw(js, e);
}
static Xhr* xhr_of(JSValueConst v) {
	Xhr* x = JS_GetOpaque(v, cls_xhr);
	if (!x) JS_ThrowReferenceError(js, "Not an XMLHttpRequest object");
	return x;
}
// Tells the script about x->state; false when it gave up this request meanwhile. The caller keeps x alive.
static bool dispatch(Xhr* x) {
	unsigned gen = x->gen;
	JSValue f = js_prop(x->self, "onreadystatechange");
	if (JS_IsFunction(js, f)) JS_FreeValue(js, js_callv(f, x->self, 0, NULL));
	JS_FreeValue(js, f);
	return x->gen == gen;
}
static const Buf* xhr_body(const Xhr* x) {
	static const Buf none;
	return x->net ? &x->net->b->body : x->b ? &x->b->body : &none;
}
static bool to_headers(Xhr* x, const Blob* b) {
	clear_pairs(&x->in);
	const char *p = b->head.d, *n, *v;
	int nl, vl;
	while (head_next(&p, &n, &nl, &v, &vl)) {
		if (is_name(n, nl, "set-cookie") || is_name(n, nl, "set-cookie2")) continue;
		int i = 0;
		while (i < x->in.n && !is_name(n, nl, x->in.d[i].n)) i++;
		if (i < x->in.n) {
			char* j = xasprintf("%s, %.*s", x->in.d[i].v, vl, v);
			free(x->in.d[i].v);
			x->in.d[i].v = j;
			continue;
		}
		typeof(*x->in.d) h = {xstrndup(n, (size_t) nl), xstrndup(v, (size_t) vl)};
		for (char* c = h.n; *c; c++) *c = (char) tolower((unsigned char) *c);
		vec_push(&x->in, h);
	}
	x->state = HEADERS_RECEIVED;
	return dispatch(x);
}
static void xhr_event(NetReq* r) {
	Xhr* x = r->ud;
	JSValue keep = JS_DupValue(js, x->self);
	if (!r->done) {
		if (x->state >= HEADERS_RECEIVED || to_headers(x, r->b)) {
			x->state = LOADING;
			dispatch(x);
		}
		JS_FreeValue(js, keep);
		return;
	}
	unsigned gen = x->gen;
	x->net = NULL; // freed by the caller
	blob_unref(x->b);
	x->b = blob_ref(r->b);
	if (r->b->err) {
		// Data that came along with the failure is announced first.
		if (r->b->body.n && x->state < HEADERS_RECEIVED && to_headers(x, r->b)) {
			x->state = LOADING;
			dispatch(x);
		}
		if (gen == x->gen) x->err = true;
		dbg("XMLHttpRequest: %s: %s", x->url, r->b->err);
	} else if (x->state < HEADERS_RECEIVED) to_headers(x, r->b);
	if (gen == x->gen && !r->b->err && x->state < LOADING) {
		x->state = LOADING;
		dispatch(x);
	}
	if (gen == x->gen) {
		x->state = DONE;
		x->sent = false;
		dispatch(x);
	}
	if (gen == x->gen) xhr_release(x);
	JS_FreeValue(js, keep);
}

// The object whose code runs, or NULL. Provided by the engine; without it requests are not tied to an object.
extern QObj* js_caller(void) __attribute__((weak));
static char* resolve(JSValueConst url) { // against the calling document
	JSValue g = JS_GetGlobalObject(js), q = js_prop(g, "Qt"), f = js_prop(q, "resolvedUrl"), s = js_callv(f, q, 1, &url);
	char* r = js_cstr(s);
	JS_FreeValue(js, s);
	JS_FreeValue(js, f);
	JS_FreeValue(js, q);
	JS_FreeValue(js, g);
	return r;
}

static JSValue xhr_open(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	static const char* const methods[] = {"GET", "PUT", "HEAD", "POST", "DELETE", "OPTIONS", "PROPFIND", "PATCH"};
	Xhr* x = xhr_of(self);
	if (!x) return JS_EXCEPTION;
	if (argc < 2 || argc > 5) return dom_throw(SYNTAX_ERR, "Incorrect argument count");
	char* m = js_cstr(argv[0]);
	int k = 0;
	while (k < LEN(methods) && strcasecmp(m, methods[k])) k++;
	free(m);
	if (k == LEN(methods)) return dom_throw(SYNTAX_ERR, "Unsupported HTTP method type");
	char* url = resolve(argv[1]);
	x->gen++;
	free(x->method);
	free(x->url);
	x->method = xstrdup(methods[k]);
	x->url = url;
	x->async = argc < 3 || JS_ToBool(js, argv[2]) > 0;
	clear_pairs(&x->out);
	clear_pairs(&x->in);
	blob_unref(x->b);
	x->b = NULL;
	x->sent = x->err = false;
	x->state = OPENED;
	xhr_release(x); // `self` is held by the caller
	dispatch(x);
	return JS_UNDEFINED;
}
static bool forbidden(const char* n) {
	static const char* const l[] = {"accept-charset", "accept-encoding", "connection", "content-length", "cookie", "cookie2", "content-transfer-encoding", "date", "expect", "host",
	    "keep-alive", "referer", "te", "trailer", "transfer-encoding", "upgrade", "via"};
	for (int i = 0; i < LEN(l); i++)
		if (!strcasecmp(n, l[i])) return true;
	return !strncasecmp(n, "proxy-", 6) || !strncasecmp(n, "sec-", 4);
}
static JSValue xhr_set_header(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	Xhr* x = xhr_of(self);
	if (!x) return JS_EXCEPTION;
	if (argc != 2) return dom_throw(SYNTAX_ERR, "Incorrect argument count");
	if (x->state != OPENED || x->sent) return dom_throw(INVALID_STATE_ERR, "Invalid state");
	char *n = js_cstr(argv[0]), *v = js_cstr(argv[1]);
	bool ok = is_token(n);
	for (const char* p = v; *p; p++) ok = ok && ((unsigned char) *p >= 0x20 || *p == '\t') && *p != 0x7f;
	if (!ok) warn("XMLHttpRequest: ignoring a malformed header");
	int i = 0;
	while (i < x->out.n && strcasecmp(x->out.d[i].n, n)) i++;
	if (!ok || forbidden(n)) {
	} else if (i < x->out.n) {
		char* j = xasprintf("%s,%s", x->out.d[i].v, v);
		free(x->out.d[i].v);
		x->out.d[i].v = j;
	} else {
		typeof(*x->out.d) h = {n, v};
		vec_push(&x->out, h);
		return JS_UNDEFINED;
	}
	free(n);
	free(v);
	return JS_UNDEFINED;
}
// Qt always sends text as UTF-8 and says so.
static void put_type(Buf* h, const char* v) {
	const char* cs = v ? strcasestr(v, "charset=") : NULL;
	if (!v) buf_puts(h, "Content-Type: text/plain;charset=UTF-8\n");
	else if (!cs) buf_printf(h, "Content-Type: %s%scharset=UTF-8\n", v, *v ? ";" : "");
	else buf_printf(h, "Content-Type: %.*scharset=UTF-8%s\n", (int) (cs - v), v, cs + 8 + strcspn(cs + 8, ";"));
}
static bool file_allowed(const char* method) {
	bool get = !strcmp(method, "GET");
	const char* e = getenv(get ? "QML_XHR_ALLOW_FILE_READ" : "QML_XHR_ALLOW_FILE_WRITE");
	if (get && e && atoi(e)) return true;
	if (get) warn("XMLHttpRequest: Using GET on a local file is disabled by default.\nSet QML_XHR_ALLOW_FILE_READ to 1 to enable this feature.");
	else warn("XMLHttpRequest: %s on a local file is not supported", method);
	return false;
}
static void read_local(NetReq* r, const char* url) {
	char* p = url_to_path(url);
	size_t n = 0;
	if (!p || !(r->b->body.d = read_regular(p, r->limit, &n))) req_fail(r, "cannot read the file");
	else {
		r->b->body.n = n;
		r->b->body.cap = n + 1;
		r->b->status = 200;
		r->b->reason = xstrdup("OK");
		r->b->url = xstrdup(url);
		r->done = true;
	}
	free(p);
}
static JSValue xhr_send(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	Xhr* x = xhr_of(self);
	if (!x) return JS_EXCEPTION;
	if (x->state != OPENED || x->sent) return dom_throw(INVALID_STATE_ERR, "Invalid state");
	x->sent = true;
	x->err = false;
	bool local = starts_with(x->url, "file:") || *x->url == '/';
	if (local && !file_allowed(x->method)) return JS_UNDEFINED;
	if (x->owner && !obj_alive(x->owner)) return JS_UNDEFINED;
	NetReq* r = x->net = req_new(x->url, 0, x);
	r->ev = xhr_event;
	if (local) read_local(r, x->url);
	else {
		size_t n = 0;
		char* text = NULL;
		const void* body = NULL;
		if (argc && JS_IsArrayBuffer(argv[0])) body = JS_GetArrayBuffer(js, &n, argv[0]);
		else if (argc && !JS_IsUndefined(argv[0]) && !JS_IsNull(argv[0])) body = text = js_cstr(argv[0]), n = strlen(text);
		Buf h = {0};
		bool typed = !strcmp(x->method, "POST") || !strcmp(x->method, "PUT");
		const char* type = NULL;
		for (int i = 0; i < x->out.n; i++) {
			if (typed && !strcasecmp(x->out.d[i].n, "content-type")) type = x->out.d[i].v;
			else buf_printf(&h, "%s: %s\n", x->out.d[i].n, x->out.d[i].v);
		}
		if (typed) put_type(&h, type);
		req_setup(r, x->method, h.d, body, n);
		buf_free(&h);
		free(text);
	}
	xhr_hold(x);
	if (x->owner) {
		x->guard = (Guard*) obj_new(&t_guard, x->owner);
		x->guard->x = x;
	}
	if (x->async) {
		req_go(r);
		return JS_UNDEFINED;
	}
	// Synchronous: a transfer of its own, because the event loop cannot be entered twice.
	if (r->e) {
		CURL* e = r->e;
		C.easy_setopt(e, CURLOPT_TIMEOUT, 30L);
		finish(r, C.easy_perform(e));
	}
	fire(r);
	return JS_UNDEFINED;
}
static JSValue xhr_abort(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	Xhr* x = xhr_of(self);
	if (!x) return JS_EXCEPTION;
	bool tell = x->state != UNSENT && x->state != DONE && (x->state != OPENED || x->sent);
	unsigned gen = ++x->gen;
	xhr_release(x);
	blob_unref(x->b);
	x->b = NULL;
	x->err = true;
	clear_pairs(&x->out);
	if (tell) {
		x->state = DONE;
		x->sent = false;
		dispatch(x);
	}
	if (x->gen == gen) x->state = UNSENT;
	return JS_UNDEFINED;
}
static JSValue xhr_header(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	Xhr* x = xhr_of(self);
	if (!x) return JS_EXCEPTION;
	if (argc != 1) return dom_throw(SYNTAX_ERR, "Incorrect argument count");
	if (x->state < HEADERS_RECEIVED) return dom_throw(INVALID_STATE_ERR, "Invalid state");
	char* n = js_cstr(argv[0]);
	int i = 0;
	while (i < x->in.n && strcasecmp(n, x->in.d[i].n)) i++;
	free(n);
	return js_str(i < x->in.n ? x->in.d[i].v : "");
}
static JSValue xhr_headers(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	Xhr* x = xhr_of(self);
	if (!x) return JS_EXCEPTION;
	if (argc) return dom_throw(SYNTAX_ERR, "Incorrect argument count");
	if (x->state < HEADERS_RECEIVED) return dom_throw(INVALID_STATE_ERR, "Invalid state");
	Buf b = {0};
	for (int i = 0; i < x->in.n; i++) buf_printf(&b, "%s%s: %s", i ? "\r\n" : "", x->in.d[i].n, x->in.d[i].v);
	JSValue r = js_strn(b.d ? b.d : "", b.n);
	buf_free(&b);
	return r;
}
static JSValue body_text(Xhr* x) {
	const Buf* b = xhr_body(x);
	if (!b->n) return js_str("");
	char cs[32] = "";
	for (int i = 0; i < x->in.n; i++) {
		const char* p = strcmp(x->in.d[i].n, "content-type") ? NULL : strcasestr(x->in.d[i].v, "charset=");
		if (p) p += 8 + (p[8] == '"'), snprintf(cs, sizeof cs, "%.*s", (int) strspn(p, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-:."), p);
	}
	const char* s = b->d;
	size_t n = b->n;
	iconv_t ic = !*cs || !strcasecmp(cs, "utf-8") || !strcasecmp(cs, "utf8") ? (iconv_t) -1 : iconv_open("UTF-8", cs);
	if (ic == (iconv_t) -1) {
		if (n >= 3 && !memcmp(s, "\xef\xbb\xbf", 3)) s += 3, n -= 3;
		return js_strn(s, n);
	}
	Buf o = {0};
	char *in = (char*) s, tmp[4096];
	while (n) {
		char* out = tmp;
		size_t room = sizeof tmp, was = n;
		size_t k = iconv(ic, &in, &n, &out, &room);
		buf_add(&o, tmp, sizeof tmp - room);
		if (k == (size_t) -1 && was == n && room == sizeof tmp) { // malformed
			buf_puts(&o, "\xef\xbf\xbd");
			in++;
			n--;
		}
	}
	iconv_close(ic);
	JSValue r = js_strn(o.d ? o.d : "", o.n);
	buf_free(&o);
	return r;
}
enum { X_STATE, X_STATUS, X_STATUS_TEXT, X_TEXT, X_XML, X_RESPONSE, X_TYPE, X_URL };
static JSValue xhr_get(JSContext* c, JSValueConst self, int what) {
	Xhr* x = xhr_of(self);
	if (!x) return JS_EXCEPTION;
	bool body = x->state >= LOADING && !x->err;
	const Blob* b = x->net ? x->net->b : x->b;
	switch (what) {
	case X_STATE: return JS_NewInt32(js, x->state);
	case X_STATUS:
	case X_STATUS_TEXT:
		if (x->state < HEADERS_RECEIVED) return dom_throw(INVALID_STATE_ERR, "Invalid state");
		if (what == X_STATUS) return JS_NewInt32(js, x->err || !b ? 0 : b->status);
		return js_str(x->err || !b || !b->reason ? "" : b->reason);
	case X_TEXT: return body ? body_text(x) : js_str("");
	case X_XML: return JS_NULL;
	case X_TYPE: return js_str(x->type ? x->type : "");
	case X_URL: return js_str(x->state >= LOADING && b && b->url ? b->url : "");
	case X_RESPONSE:
		if (x->type && !strcmp(x->type, "arraybuffer")) return body ? js_bytes(xhr_body(x)->d, xhr_body(x)->n) : js_str("");
		if (x->type && !strcmp(x->type, "json")) {
			if (!body || x->state != DONE) return JS_NULL;
			JSValue v = js_json_parse(xhr_body(x)->d ? xhr_body(x)->d : "", xhr_body(x)->n);
			return JS_IsUndefined(v) ? JS_ThrowSyntaxError(js, "JSON.parse: Parse error") : v;
		}
		if (x->type && *x->type && strcmp(x->type, "text")) return js_str("");
		return body ? body_text(x) : js_str("");
	}
	return JS_UNDEFINED;
}
static JSValue xhr_set_type(JSContext* c, JSValueConst self, JSValueConst v, int what) {
	Xhr* x = xhr_of(self);
	if (!x) return JS_EXCEPTION;
	free(x->type);
	x->type = js_cstr(v);
	return JS_UNDEFINED;
}
static JSValue xhr_new(JSContext* c, JSValueConst target, int argc, JSValueConst* argv) {
	JSValue o = JS_NewObjectClass(js, cls_xhr);
	if (JS_IsException(o)) return o;
	Xhr* x = xcalloc(1, sizeof *x);
	x->self = o;
	QObj* by = js_caller ? js_caller() : NULL;
	x->owner = by ? obj_ref(by) : NULL;
	JS_SetOpaque(o, x);
	return o;
}
static const JSCFunctionListEntry xhr_consts[] = {JS_PROP_INT32_DEF("UNSENT", UNSENT, JS_PROP_ENUMERABLE), JS_PROP_INT32_DEF("OPENED", OPENED, JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("HEADERS_RECEIVED", HEADERS_RECEIVED, JS_PROP_ENUMERABLE), JS_PROP_INT32_DEF("LOADING", LOADING, JS_PROP_ENUMERABLE), JS_PROP_INT32_DEF("DONE", DONE, JS_PROP_ENUMERABLE)};
static const JSCFunctionListEntry xhr_proto[] = {JS_CFUNC_DEF("open", 2, xhr_open), JS_CFUNC_DEF("setRequestHeader", 2, xhr_set_header), JS_CFUNC_DEF("send", 1, xhr_send),
    JS_CFUNC_DEF("abort", 0, xhr_abort), JS_CFUNC_DEF("getResponseHeader", 1, xhr_header), JS_CFUNC_DEF("getAllResponseHeaders", 0, xhr_headers),
    JS_CGETSET_MAGIC_DEF("readyState", xhr_get, NULL, X_STATE), JS_CGETSET_MAGIC_DEF("status", xhr_get, NULL, X_STATUS), JS_CGETSET_MAGIC_DEF("statusText", xhr_get, NULL, X_STATUS_TEXT),
    JS_CGETSET_MAGIC_DEF("responseText", xhr_get, NULL, X_TEXT), JS_CGETSET_MAGIC_DEF("responseXML", xhr_get, NULL, X_XML), JS_CGETSET_MAGIC_DEF("response", xhr_get, NULL, X_RESPONSE),
    JS_CGETSET_MAGIC_DEF("responseType", xhr_get, xhr_set_type, X_TYPE), JS_CGETSET_MAGIC_DEF("responseURL", xhr_get, NULL, X_URL)};

void reg_net(void);
void reg_net(void) {
	closing = false;
	JS_NewClassID(rt, &cls_xhr);
	JS_NewClassID(rt, &cls_live);
	JS_NewClass(rt, cls_xhr, &(JSClassDef) {.class_name = "XMLHttpRequest", .finalizer = xhr_fin});
	JS_NewClass(rt, cls_live, &(JSClassDef) {.class_name = "XMLHttpRequests", .finalizer = live_fin, .gc_mark = live_mark});
	JS_SetClassProto(js, cls_live, JS_NewObjectClass(js, cls_live)); // owned by the context, out of reach for scripts
	JSValue p = JS_NewObject(js), f = JS_NewCFunction2(js, xhr_new, "XMLHttpRequest", 0, JS_CFUNC_constructor, 0), g = JS_GetGlobalObject(js);
	JS_SetPropertyFunctionList(js, p, xhr_proto, LEN(xhr_proto));
	JS_SetPropertyFunctionList(js, p, xhr_consts, LEN(xhr_consts));
	JS_SetPropertyFunctionList(js, f, xhr_consts, LEN(xhr_consts));
	JS_SetConstructor(js, f, p);
	JS_SetClassProto(js, cls_xhr, p);
	js_set(g, "XMLHttpRequest", f);
	JS_FreeValue(js, g);
}
