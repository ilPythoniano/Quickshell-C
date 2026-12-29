// The HTTP client and XMLHttpRequest against a server in a child process, on loopback only.
#include "net.h"
#include "engine_int.h"
#include "host.h"
#include "loop.h"
#include "modules.h"
#include <arpa/inet.h>
#include <poll.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>

__attribute__((weak)) void item_set_visual_parent(void* a, void* b) {}
static QObj* owner; // the object whose code "runs"
QObj* js_caller(void);
QObj* js_caller(void) { return owner; } // instead of the engine's

// ---- Server ---------------------------------------------------------------------------
typedef struct { _Atomic int hits, dropped, hanging; } Shared;
static Shared* sh;
static char* bomb;
static size_t bomb_len;
static void put(int c, const void* p, size_t n) {
	while (n) {
		ssize_t k = send(c, p, n, MSG_NOSIGNAL);
		if (k <= 0) _exit(0);
		p = (const char*) p + k;
		n -= (size_t) k;
	}
}
static void puts_(int c, const char* s) { put(c, s, strlen(s)); }
static void reply(int c, const char* status, const char* head, const char* body) {
	char* h = xasprintf("HTTP/1.1 %s\r\nConnection: close\r\nContent-Length: %zu\r\n%s\r\n%s", status, strlen(body), head, body);
	puts_(c, h);
	free(h);
}
static void chunk(int c, const char* s) {
	char* h = xasprintf("%zx\r\n%s\r\n", strlen(s), s);
	puts_(c, h);
	free(h);
}
#define OK_HEAD "Content-Type: text/plain\r\nX-One: 1\r\nX-Two: a\r\nX-Two: b\r\nSet-Cookie: s=1\r\n"
#define CHUNKED "HTTP/1.1 200 OK\r\nConnection: close\r\nTransfer-Encoding: chunked\r\n\r\n"
static void serve(int c) {
	Buf q = {0};
	char tmp[4096], *end;
	while (!(end = q.d ? strstr(q.d, "\r\n\r\n") : NULL)) {
		ssize_t k = recv(c, tmp, sizeof tmp, 0);
		if (k <= 0) _exit(0);
		buf_add(&q, tmp, (size_t) k);
	}
	size_t hl = (size_t) (end - q.d) + 4;
	char *cl = strcasestr(q.d, "\r\nContent-Length:"), path[256] = "", method[16] = "";
	size_t want = cl && cl < end ? strtoul(cl + 17, NULL, 10) : 0;
	while (q.n < hl + want) {
		ssize_t k = recv(c, tmp, sizeof tmp, 0);
		if (k <= 0) _exit(0);
		buf_add(&q, tmp, (size_t) k);
	}
	sscanf(q.d, "%15s %255s", method, path);
	int hit = ++sh->hits;
#define IS(p) (!strcmp(path, p))
	if (!strcmp(method, "HEAD")) puts_(c, "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 5\r\n\r\n");
	else if (IS("/ok")) reply(c, "200 OK", OK_HEAD, "hello");
	else if (IS("/404")) reply(c, "404 Not Found", "", "nothing here");
	else if (IS("/500")) reply(c, "500 Oops", "", "broken");
	else if (IS("/401")) reply(c, "401 Unauthorized", "WWW-Authenticate: Basic realm=\"x\"\r\n", "no");
	else if (IS("/empty")) reply(c, "200 OK", "", "");
	else if (IS("/204")) puts_(c, "HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n");
	else if (IS("/json")) reply(c, "200 OK", "Content-Type: application/json\r\n", "{\"a\":[1,2]}");
	else if (IS("/latin1")) reply(c, "200 OK", "Content-Type: text/plain; charset=iso-8859-1\r\n", "caf\xe9");
	else if (IS("/early")) {
		puts_(c, "HTTP/1.1 103 Early Hints\r\nX-Early: 1\r\n\r\n");
		reply(c, "200 OK", "X-Late: 1\r\n", "late");
	} else if (starts_with(path, "/redir/")) {
		int n = atoi(path + 7);
		char* h = n ? xasprintf("X-Hop: 1\r\nLocation: /redir/%d\r\n", n - 1) : xstrdup("Location: /ok\r\n");
		reply(c, "302 Found", h, "moved");
	} else if (IS("/tofile")) reply(c, "302 Found", "Location: file:///etc/hostname\r\n", "");
	else if (IS("/toftp")) reply(c, "302 Found", "Location: ftp://127.0.0.1/x\r\n", "");
	else if (IS("/303")) reply(c, "303 See Other", "Location: /echo\r\n", "");
	else if (IS("/echo")) reply(c, "200 OK", "Content-Type: text/plain\r\n", q.d);
	else if (IS("/chunked")) {
		puts_(c, CHUNKED);
		chunk(c, "one,"), chunk(c, "two,"), chunk(c, "three");
		puts_(c, "0\r\nX-Trailer: 1\r\n\r\n");
	} else if (IS("/slow")) {
		puts_(c, "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 6\r\nX-S: 1\r\n\r\n");
		for (int i = 0; i < 3; i++) usleep(100000), puts_(c, "ab");
	} else if (IS("/trunc")) puts_(c, "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 100\r\n\r\n0123456789");
	else if (IS("/truncchunk")) puts_(c, CHUNKED "ff\r\nabc");
	else if (IS("/garbage")) puts_(c, "\x01\x02 what\r\n\r\n");
	else if (IS("/bigchunked")) {
		puts_(c, CHUNKED);
		char b[1001];
		memset(b, 'x', 1000), b[1000] = 0;
		for (int i = 0; i < 100000; i++) chunk(c, b); // 100 MB, unless the client gives up
	} else if (IS("/biglength")) puts_(c, "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 99999999\r\n\r\nx");
	else if (IS("/bomb")) {
		char* h = xasprintf("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Encoding: gzip\r\nContent-Length: %zu\r\n\r\n", bomb_len);
		puts_(c, h);
		put(c, bomb, bomb_len);
	} else if (starts_with(path, "/cache/")) {
		char* b = xasprintf("%d", hit);
		reply(c, "200 OK", ends_with(path, "max") ? "Cache-Control: public, max-age=600\r\n" : ends_with(path, "short") ? "Cache-Control: max-age=1\r\n" : ends_with(path, "nostore") ? "Cache-Control: max-age=600, no-store\r\n"
			: ends_with(path, "aged") ? "Cache-Control: max-age=600\r\nAge: 600\r\n" : "", b);
	} else if (starts_with(path, "/cachebig")) {
		char* b = xmalloc(3000001);
		memset(b, 'y', 3000000), b[3000000] = 0;
		reply(c, "200 OK", "Cache-Control: max-age=600\r\n", b);
	} else if (IS("/cacheredir")) reply(c, "302 Found", "Location: /cache/max\r\n", "");
	else if (IS("/hang") || IS("/hangbody")) {
		if (IS("/hangbody")) puts_(c, "HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\npart");
		sh->hanging++;
		if (recv(c, tmp, 1, 0) <= 0) sh->dropped++;
	} else reply(c, "404 Not Found", "", "?");
	shutdown(c, SHUT_WR);
	while (recv(c, tmp, sizeof tmp, 0) > 0) {} // no reset that would destroy data under way
	_exit(0);
}
static pid_t server(int* port) {
	int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	socklen_t l = sizeof a;
	if (s < 0 || bind(s, (void*) &a, l) || listen(s, 128) || getsockname(s, (void*) &a, &l)) perror("server"), exit(2);
	*port = ntohs(a.sin_port);
	sh = mmap(NULL, sizeof *sh, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	FILE* f = popen("head -c 5000000 /dev/zero | gzip -c", "r");
	bomb = xmalloc(65536);
	bomb_len = f ? fread(bomb, 1, 65536, f) : 0;
	if (!f || pclose(f) || !bomb_len) fprintf(stderr, "gzip failed\n"), exit(2);
	pid_t me = getpid(), p = fork();
	if (p) return close(s), p;
	prctl(PR_SET_PDEATHSIG, SIGKILL);
	if (getppid() != me) _exit(0);
	signal(SIGCHLD, SIG_IGN);
	for (;;) {
		int c = accept(s, NULL, NULL);
		if (c < 0) continue;
		pid_t srv = getpid();
		if (!fork()) {
			prctl(PR_SET_PDEATHSIG, SIGKILL);
			if (getppid() == srv) serve(c);
			_exit(0);
		}
		close(c);
	}
}

// ---- Checks -----------------------------------------------------------------------------
static int checks, fails, port;
static void check(bool ok, const char* what) {
	checks++;
	if (!ok) fails++, printf("FAIL %s\n", what);
}
typedef struct { int calls, status; char *err, *body, *head, *url; size_t len; NetReq *r, *other; } Got;
static void got_free(Got* g) {
	free(g->err), free(g->body), free(g->head), free(g->url);
	*g = (Got) {0};
}
static void on_reply(void* ud, const NetReply* r) {
	Got* g = ud;
	g->calls++;
	g->status = r->status;
	g->err = r->error ? xstrdup(r->error) : NULL;
	g->body = xstrndup(r->data, r->len);
	g->head = xstrdup(r->headers);
	g->url = xstrdup(r->url);
	g->len = r->len;
	if (g->other) net_cancel(g->other);
	net_cancel(g->r); // harmless by now
}
static void wait_for(int* n, int want, double ms) {
	double t = now_ms();
	while (*n < want && now_ms() - t < ms) loop_iterate(20);
}
static bool settle(_Atomic int* n, int want) {
	double t = now_ms();
	while (*n < want && now_ms() - t < 3000) loop_iterate(10);
	return *n >= want;
}
static char* at(const char* path) {
	static char b[4][256];
	static int i;
	i = (i + 1) % 4;
	snprintf(b[i], sizeof b[i], "http://127.0.0.1:%d%s", port, path);
	return b[i];
}
static Got fetch(const char* m, const char* url, const char* h, const char* body, size_t limit) {
	Got g = {0};
	g.r = net_start(m, url, h, body, body ? strlen(body) : 0, limit, on_reply, &g);
	if (g.calls) check(false, "called from within net_start");
	wait_for(&g.calls, 1, 10000);
	if (g.calls != 1) check(false, url);
	return g;
}
static bool is(const char* a, const char* b) { return a && !strcmp(a, b); }
#define FETCH(what, m, url, h, body, limit, cond) \
	do { \
		Got g = fetch(m, url, h, body, limit); \
		check(cond, what); \
		if (!(cond)) printf("  status %d, error %s, %zu bytes\n", g.status, g.err ? g.err : "-", g.len); \
		got_free(&g); \
	} while (0)

static void test_client(void) {
	FETCH("plain", "GET", at("/ok"), NULL, NULL, 0, !g.err && g.status == 200 && is(g.body, "hello") && strstr(g.head, "X-One: 1\n") && !strstr(g.head, "HTTP/") && is(g.url, at("/ok")));
	FETCH("404 is a reply", "GET", at("/404"), NULL, NULL, 0, !g.err && g.status == 404 && is(g.body, "nothing here"));
	FETCH("redirects", "GET", at("/redir/8"), NULL, NULL, 0, !g.err && g.status == 200 && is(g.body, "hello") && is(g.url, at("/ok")) && !strstr(g.head, "X-Hop"));
	FETCH("exactly 10 redirects", "GET", at("/redir/9"), NULL, NULL, 0, !g.err && is(g.body, "hello"));
	FETCH("too many redirects", "GET", at("/redir/10"), NULL, NULL, 0, g.err && !g.len);
	FETCH("redirect to file:", "GET", at("/tofile"), NULL, NULL, 0, g.err && !g.len);
	FETCH("redirect to ftp:", "GET", at("/toftp"), NULL, NULL, 0, g.err && !g.len);
	FETCH("file: URL", "GET", "file:///etc/hostname", NULL, NULL, 0, g.err && !g.len);
	FETCH("empty URL", "GET", "", NULL, NULL, 0, g.err != NULL);
	FETCH("bad method", "G T", at("/ok"), NULL, NULL, 0, g.err != NULL);
	FETCH("space in URL", "GET", at("/a b"), NULL, NULL, 0, !g.err && g.status == 404);
	FETCH("refused", "GET", "http://127.0.0.1:1/", NULL, NULL, 0, g.err != NULL);
	FETCH("chunked", "GET", at("/chunked"), NULL, NULL, 0, !g.err && is(g.body, "one,two,three") && !strstr(g.head, "Trailer"));
	FETCH("slow", "GET", at("/slow"), NULL, NULL, 0, !g.err && is(g.body, "ababab"));
	FETCH("truncated", "GET", at("/trunc"), NULL, NULL, 0, g.err && !g.len);
	FETCH("truncated chunk", "GET", at("/truncchunk"), NULL, NULL, 0, g.err && !g.len);
	FETCH("garbage", "GET", at("/garbage"), NULL, NULL, 0, g.err != NULL);
	FETCH("early hints", "GET", at("/early"), NULL, NULL, 0, !g.err && g.status == 200 && is(g.body, "late") && !strstr(g.head, "Early"));
	FETCH("oversized, announced", "GET", at("/biglength"), NULL, NULL, 1000, g.err && strstr(g.err, "larger than 1000") && !g.len);
	FETCH("oversized, streamed", "GET", at("/bigchunked"), NULL, NULL, 50000, g.err && strstr(g.err, "larger than 50000") && !g.len);
	FETCH("oversized once unpacked", "GET", at("/bomb"), NULL, NULL, 100000, g.err && strstr(g.err, "larger than") && !g.len);
	FETCH("unpacked", "GET", at("/bomb"), NULL, NULL, 0, !g.err && g.len == 5000000);
	FETCH("exactly the limit", "GET", at("/ok"), "X-Q: 1\n", NULL, 5, !g.err && g.len == 5);
	FETCH("POST", "POST", at("/echo"), "X-A: 1\nX-Empty:\nContent-Type: a/b\n", "body!", 0,
	    !g.err && starts_with(g.body, "POST /echo") && strstr(g.body, "\r\nX-A: 1\r\n") && strstr(g.body, "\r\nX-Empty:\r\n") && strstr(g.body, "\r\nContent-Type: a/b\r\n") && ends_with(g.body, "\r\n\r\nbody!"));
	FETCH("no identifying headers", "GET", at("/echo"), NULL, NULL, 0, !g.err && strstr(g.body, "\r\nUser-Agent: Mozilla/5.0\r\n") && !strcasestr(g.body, "quickshell") && !strcasestr(g.body, "curl"));
	FETCH("POST after 303", "POST", at("/303"), NULL, "x", 0, !g.err && starts_with(g.body, "GET /echo") && ends_with(g.body, "\r\n\r\n"));
	FETCH("PUT", "PUT", at("/echo"), NULL, "x", 0, !g.err && starts_with(g.body, "PUT /echo") && ends_with(g.body, "\r\n\r\nx"));
}
static void test_cache(void) {
	static const struct { const char* path; int hits; } t[] = {{"/cache/max", 1}, {"/cache/nostore", 2}, {"/cache/none", 2}, {"/cache/aged", 2}};
	for (int i = 0; i < LEN(t); i++) {
		int before = sh->hits;
		Got a = fetch("GET", at(t[i].path), NULL, NULL, 0), b = fetch("GET", at(t[i].path), NULL, NULL, 0);
		check(sh->hits - before == t[i].hits && a.status == 200 && b.status == 200 && is(a.body, b.body) == (t[i].hits == 1), t[i].path);
		got_free(&a), got_free(&b);
	}
	int n = sh->hits;
	FETCH("own headers bypass the cache", "GET", at("/cache/max"), "X: 1\n", NULL, 0, sh->hits == n + 1);
	FETCH("cached reply over the limit", "GET", at("/cache/max"), NULL, NULL, 1, sh->hits == n + 2 || g.len == 1);
	n = sh->hits;
	FETCH("redirect to a cached reply", "GET", at("/cacheredir"), NULL, NULL, 0, !g.err);
	FETCH("redirects are not cached", "GET", at("/cacheredir"), NULL, NULL, 0, sh->hits == n + 4);
	FETCH("short", "GET", at("/cache/short"), NULL, NULL, 0, !g.err);
	host_run(1100);
	n = sh->hits;
	FETCH("expired", "GET", at("/cache/short"), NULL, NULL, 0, sh->hits == n + 1);
	n = sh->hits;
	static const char* const big[] = {"/cachebig?1", "/cachebig?2", "/cachebig?3", "/cachebig?3", "/cachebig?1"}; // the third pushes the first out
	for (int i = 0; i < LEN(big); i++) FETCH("large replies", "GET", at(big[i]), NULL, NULL, 0, g.len == 3000000);
	check(sh->hits - n == 4, "total cap of the cache");
}
static void test_cancel(void) {
	int d = sh->dropped, h = sh->hanging;
	Got g[4] = {0};
	net_cancel(net_start("GET", at("/ok"), NULL, NULL, 0, 0, on_reply, &g[0])); // before it began
	NetReq* r = net_start("GET", at("/hang"), NULL, NULL, 0, 0, on_reply, &g[0]);
	NetReq* b = net_start("GET", at("/hangbody"), NULL, NULL, 0, 0, on_reply, &g[0]);
	check(settle(&sh->hanging, h + 2), "requests under way");
	net_cancel(r), net_cancel(b);
	check(settle(&sh->dropped, d + 2) && !g[0].calls, "cancel drops the connection");
	g[1].other = net_start("GET", at("/hang"), NULL, NULL, 0, 0, on_reply, &g[2]);
	net_start("GET", at("/ok"), NULL, NULL, 0, 0, on_reply, &g[1]);
	wait_for(&g[1].calls, 1, 3000);
	check(g[1].calls == 1 && settle(&sh->dropped, d + 3) && !g[2].calls, "cancel another from a callback");
	got_free(&g[1]);
	// Two that are finished in the same turn of the loop: the first cancels the second.
	g[3].other = NULL;
	net_start("GET", "bad:", NULL, NULL, 0, 0, on_reply, &g[3]);
	g[3].other = net_start("GET", "bad:", NULL, NULL, 0, 0, on_reply, &g[2]);
	wait_for(&g[3].calls, 1, 1000);
	check(g[3].calls == 1 && !g[2].calls, "cancel a finished request before delivery");
	got_free(&g[3]);
	Got many[40] = {0};
	int done = 0;
	for (int i = 0; i < LEN(many); i++) net_start("GET", at("/ok"), NULL, NULL, 0, 0, on_reply, &many[i]);
	double t = now_ms();
	while (done < LEN(many) && now_ms() - t < 5000) {
		loop_iterate(20);
		done = 0;
		for (int i = 0; i < LEN(many); i++) done += many[i].calls;
	}
	for (int i = 0; i < LEN(many); i++) done -= is(many[i].body, "hello"), got_free(&many[i]);
	check(!done, "40 at once");
}
static void test_idle(void) {
	host_run(2500); // connection shutdown may take a moment
	double t = now_ms();
	loop_iterate(400);
	check(now_ms() - t > 380, "no wakeups when idle");
}
// Runs a script whose `out` is a string or, when it is a function, computes one after `ms`.
static void script(const char* what, const char* src, double ms, const char* want) {
	char* s = xasprintf("(function(){const base='http://127.0.0.1:%d';globalThis.out='';%s})()", port, src);
	JSValue v = JS_Eval(js, s, strlen(s), "<test>", JS_EVAL_TYPE_GLOBAL);
	if (JS_IsException(v)) js_report(what);
	JS_FreeValue(js, v);
	free(s);
	JSValue g = JS_GetGlobalObject(js);
	char* o = NULL;
	double t = now_ms();
	do {
		if (ms > 0) loop_iterate(10);
		free(o);
		o = js_prop_str(g, "out");
	} while (now_ms() - t < ms && !(o && *want && !strcmp(o, want)));
	check(is(o, want), what);
	if (!is(o, want)) printf("  got  %s\n  want %s\n", o ? o : "-", want);
	free(o);
	JS_FreeValue(js, g);
}
#define X "const x=new XMLHttpRequest();"
static void test_scripts(void) {
	script("latin1", X "x.onreadystatechange=()=>{if(x.readyState==4)out=x.responseText};x.open('GET',base+'/latin1');x.send()", 3000, "caf\xc3\xa9");
	script("synchronous", X "let s='';x.onreadystatechange=()=>{s+=x.readyState};x.open('GET',base+'/slow',false);x.send();out=s+x.responseText+x.status", 0, "1234ababab200");
	script("synchronous failure", X "x.open('GET','http://127.0.0.1:1/',false);x.send();out=x.readyState+' '+x.status", 0, "4 0");
	script("array buffer body", X "x.onreadystatechange=()=>{if(x.readyState==4)out=x.responseText.split('\\r\\n\\r\\n')[1]};x.open('POST',base+'/echo');x.send(new Uint8Array([65,66]).buffer)", 3000, "AB");
	script("header injection", X "x.onreadystatechange=()=>{if(x.readyState==4)out=''+/cookie|x-b/i.test(x.responseText)};x.open('GET',base+'/echo');x.setRequestHeader('X-A','1\\r\\nCookie: a');x.setRequestHeader('X-B: 1\\nX','1');x.send()", 3000, "false");
	script("partial text", X "let l=[];x.onreadystatechange=()=>{if(x.readyState>=3&&!l.includes(x.responseText))l.push(x.responseText);if(x.readyState==4)out=l.join()};x.open('GET',base+'/slow');x.send()", 3000, "ab,abab,ababab");
	script("open from a callback", X "let s='';x.onreadystatechange=()=>{s+=x.readyState;if(x.readyState==3&&s.length<4){x.open('GET',base+'/404');x.send()}if(x.readyState==4)out=s+x.status};x.open('GET',base+'/slow');x.send()", 3000, "1231234404");
	script("redirect", X "let s='';x.onreadystatechange=()=>{s+=x.readyState;if(x.readyState==4)out=s+' '+x.status+x.responseText+x.responseURL.slice(-3)};x.open('GET',base+'/redir/3');x.send()", 3000, "1234 200hello/ok");
	script("redirect to a file", X "let s='';x.onreadystatechange=()=>{s+=x.readyState;if(x.readyState==4)out=s+' '+x.status+x.responseText};x.open('GET',base+'/tofile');x.send()", 3000, "14 0");
	script("abort at 2", X "let s='';x.onreadystatechange=()=>{s+=x.readyState;if(x.readyState==2){x.abort();out=s+x.readyState}};x.open('GET',base+'/ok');x.send()", 3000, "1240");
	host_run(100);
	script("abort in the middle of a body", X "let s='';x.onreadystatechange=()=>{s+=x.readyState;if(x.readyState==3){x.abort();setOut()}};const setOut=()=>{out=s+x.readyState};x.open('GET',base+'/hangbody');x.send()", 3000, "12340");
	script("collected while running", "(()=>{" X "x.onreadystatechange=()=>{if(x.readyState==4)out=x.responseText};x.open('GET',base+'/slow');x.send()})();", 0, "");
	JS_RunGC(rt);
	script("still delivered", "", 600, "ababab");
	script("foreign this", "try{XMLHttpRequest.prototype.open.call({},'GET',base)}catch(e){out=e.name}", 0, "ReferenceError");
	unsetenv("QML_XHR_ALLOW_FILE_READ");
	script("files are refused", X "x.onreadystatechange=()=>{out+=x.readyState};x.open('GET','file:///etc/hostname');x.send()", 200, "1");
	char p[] = "/tmp/test_net.XXXXXX";
	int fd = mkstemp(p);
	if (fd < 0 || write(fd, "local", 5) != 5) exit(2);
	close(fd);
	setenv("QML_XHR_ALLOW_FILE_READ", "1", 1);
	char* s = xasprintf(X "let s='';x.onreadystatechange=()=>{s+=x.readyState;if(x.readyState==4)out=s+x.responseText};x.open('GET','file://%s');x.send()", p);
	script("files when allowed", s, 3000, "1234local");
	free(s);
	script("files cannot be written", X "x.onreadystatechange=()=>{out+=x.readyState};x.open('PUT','file:///nonexistent/x');x.send('a')", 200, "1");
	script("missing file", X "x.onreadystatechange=()=>{if(x.readyState==4)out='4 '+x.responseText};x.open('GET','file:///nonexistent/x');x.send()", 3000, "4 ");
	script("device", X "x.onreadystatechange=()=>{if(x.readyState==4)out='4 '+x.responseText};x.open('GET','file:///dev/zero');x.send()", 3000, "4 ");
	unsetenv("QML_XHR_ALLOW_FILE_READ");
	unlink(p);
}
static void test_owner(void) {
	int d = sh->dropped, h = sh->hanging;
	owner = obj_ref(obj_new(&t_object, NULL));
	script("owner alive", X "x.onreadystatechange=()=>{if(x.readyState==4)out=x.responseText};x.open('GET',base+'/ok');x.send()", 3000, "hello");
	check(!owner->nkids, "nothing left on the owner");
	script("owner's requests", "globalThis.keep=[];for(const p of ['/hang','/hangbody','/hang']){" X "keep.push(x);x.onreadystatechange=()=>{out+=x.readyState};x.open('GET',base+p);x.send()}", 200, "11123");
	check(settle(&sh->hanging, h + 3), "owner's requests under way");
	obj_destroy(owner);
	check(settle(&sh->dropped, d + 3), "destroying the owner cancels");
	script("dead owner", X "x.onreadystatechange=()=>{out+=x.readyState};x.open('GET',base+'/ok');x.send()", 200, "1");
	obj_unref(owner);
	owner = NULL;
}
static void test_qml(void) {
	size_t n;
	char *src = read_file("tests/net_xhr.qml.in", &n), *want = read_file("tests/net_xhr.expected", &n), dir[] = "/tmp/test_net.XXXXXX";
	if (!src || !want || !mkdtemp(dir)) fprintf(stderr, "run from the project directory\n"), exit(2);
	Buf b = {0};
	for (char *p = src, *q; *p; p = q + 6) {
		if (!(q = strstr(p, "@PORT@"))) {
			buf_puts(&b, p);
			break;
		}
		buf_add(&b, p, (size_t) (q - p));
		buf_printf(&b, "%d", port);
	}
	char* f = path_join(dir, "Xhr.qml");
	write_file(f, b.d, b.n, false);
	buf_free(&b);
	QObj* o = host_load(f);
	host_run(2000);
	JSValue r = obj_get(o, "results");
	char* w = want;
	int len = js_len(r);
	check(len > 50, "the QML file ran");
	for (int i = 0; i < len; i++) {
		JSValue v = js_at(r, i);
		char *s = js_cstr(v), *e = strchrnul(w, '\n');
		bool ok = strlen(s) == (size_t) (e - w) && !strncmp(s, w, strlen(s));
		check(ok, "same as Qt:");
		if (!ok) printf("  got %s\n  Qt  %.*s\n", s, (int) (e - w), w);
		w = *e ? e + 1 : e;
		free(s);
		JS_FreeValue(js, v);
	}
	check(!*w, "all results compared");
	JS_FreeValue(js, r);
	obj_destroy(o);
	unlink(f), rmdir(dir);
	free(f), free(src), free(want);
}
int main(int argc, char** argv) {
	static const char* const proxy[] = {"http_proxy", "https_proxy", "all_proxy", "HTTP_PROXY", "HTTPS_PROXY", "ALL_PROXY", "no_proxy", "NO_PROXY"};
	for (int i = 0; i < LEN(proxy); i++) unsetenv(proxy[i]);
	pid_t srv = server(&port);
	if (argc > 1 && !strcmp(argv[1], "--serve")) {
		printf("%d\n", port);
		fflush(stdout);
		waitpid(srv, NULL, 0);
		return 0;
	}
	loop_init();
	engine_init();
	reg_qtcore();
	if (argc > 1 && !strcmp(argv[1], "--no-curl")) {
		FETCH("unusable libcurl", "GET", at("/ok"), NULL, NULL, 0, g.err && strstr(g.err, "no network support"));
		script("unusable libcurl, script", X "x.onreadystatechange=()=>{if(x.readyState==4)out='4 '+x.status};x.open('GET',base+'/ok');x.send()", 1000, "4 0");
	} else {
		test_client(), test_cache(), test_cancel(), test_scripts(), test_owner(), test_qml(), test_idle();
		// Shut down with requests in every phase.
		int h = sh->hanging;
		script("last requests", "for(const p of ['/hang','/hangbody']){" X "x.onreadystatechange=()=>{out+='';globalThis.last=x};x.open('GET',base+p);x.send()}", 100, "");
		check(settle(&sh->hanging, h + 2), "last requests under way");
		script("queued request", X "x.onreadystatechange=()=>{};x.open('GET',base+'/ok');x.send()", 0, "");
	}
	engine_shutdown();
	kill(srv, SIGKILL);
	waitpid(srv, NULL, 0);
	free(bomb);
	printf("net: %d checks, %d failures\n", checks, fails);
	fflush(stdout);
	return fails != 0;
}
