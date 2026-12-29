// Quickshell.Io: processes and stream parsers.
#include "engine_int.h"
#include "loop.h"
#include "modules.h"
#include "stream.h"
void reg_qs_file(void); // qs_file.c
void reg_qs_socket(void); // qs_socket.c
#include <errno.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

enum { READ_CHUNK = 65536, STREAM_MAX = 256 << 20, WRITE_MAX = 64 << 20 };

// ---- Stream parsers -------------------------------------------------------
static const SigDef parser_sigs[] = {{"read", "data"}};
TypeDef t_parser = {
    .name = "DataStreamParser", .module = "Quickshell.Io", .size = sizeof(QObj), .fl = TF_UNCREATABLE, SIGS(parser_sigs)};

enum { SP_MARKER, SP_NSLOTS };
typedef struct { QObj o; bool rescan; } Split;
static void marker_changed(QObj* o, int slot) { ((Split*) o)->rescan = true; }
static const PropDef split_props[] = {{SP_MARKER, "splitMarker", T_STR, .sdef = "\n", .changed = marker_changed}};
static TypeDef t_split = {.name = "SplitParser", .module = "Quickshell.Io", .super = &t_parser, .size = sizeof(Split),
    .nslots = SP_NSLOTS, PROPS(split_props)};

enum { SC_TEXT, SC_DATA, SC_WAIT, SC_NSLOTS };
typedef struct { QObj o; Buf data; const Buf* src; } Collector;
static JSValue collector_get(QObj* o, int slot) {
	Buf* b = &((Collector*) o)->data;
	return slot == SC_TEXT ? js_strn(b->d ? b->d : "", b->n) : js_bytes(b->d, b->n);
}
static void collector_destroy(QObj* o) { buf_free(&((Collector*) o)->data); }
static const PropDef collector_props[] = {{SC_TEXT, "text", T_STR, PF_RO, .js_get = collector_get},
    {SC_DATA, "data", T_VAR, PF_RO, .js_get = collector_get}, {SC_WAIT, "waitForEnd", T_BOOL, .def = 1}};
static const SigDef collector_sigs[] = {{"streamFinished", NULL}};
static TypeDef t_collector = {.name = "StdioCollector", .module = "Quickshell.Io", .super = &t_parser,
    .size = sizeof(Collector), .nslots = SC_NSLOTS, PROPS(collector_props), SIGS(collector_sigs), .destroy = collector_destroy};

static void emit_read(QObj* p, const char* d, size_t n) {
	JSValue v = js_strn(n ? d : "", n);
	emit_name(p, "read", 1, &v);
	JS_FreeValue(js, v);
}
static void collector_notify(QObj* p) {
	slot_notify(p, SC_TEXT);
	if (obj_alive(p)) slot_notify(p, SC_DATA);
}
// Bytes at the end of the buffer that start a character but do not finish it.
static size_t utf8_tail(const char* d, size_t n) {
	for (size_t i = 1; i <= 3 && i <= n; i++) {
		unsigned char c = (unsigned char) d[n - i];
		if ((c & 0xC0) == 0x80) continue;
		return (c >= 0xF0 ? 4u : c >= 0xE0 ? 3u : c >= 0xC0 ? 2u : 1u) > i ? i : 0;
	}
	return 0;
}
// Hands new bytes to a parser. `b` belongs to `owner` and holds what was not consumed yet; handlers may
// destroy either object, so the buffer is taken out while they run.
void stream_feed(QObj* owner, QObj* p, Buf* b, const char* d, size_t n) {
	bool split = obj_isa(p, &t_split);
	if (b->n + n > STREAM_MAX) {
		if (b->n > STREAM_MAX) return; // told already
		warn("%s: stream exceeds %d MiB without being consumed, dropping data", p->type->name, STREAM_MAX >> 20);
		if (split) b->n = 0; // the next marker sets things right again
		else n = MIN(n, STREAM_MAX + 1 - b->n);
	}
	size_t had = b->n;
	if (n) buf_add(b, d, n);
	if (obj_isa(p, &t_collector)) {
		Collector* c = (Collector*) p;
		if (p->v[SC_WAIT].b) return;
		if (c->src == b && c->data.n == had) buf_add(&c->data, d, n);
		else {
			c->data.n = 0;
			if (b->n) buf_add(&c->data, b->d, b->n);
			c->src = b;
		}
		collector_notify(p);
		return;
	}
	if (!obj_isa(p, &t_split)) return;
	obj_ref(owner);
	obj_ref(p);
	Split* s = (Split*) p;
	Buf w = *b;
	*b = (Buf) {0};
	size_t start = 0, pos = 0;
	bool first = true;
	while (obj_alive(p) && w.n) {
		Str* m = str_ref(p->v[SP_MARKER].s); // handlers may change it
		size_t ml = (size_t) str_len(m);
		if (!ml) {
			size_t end = w.n - utf8_tail(w.d, w.n);
			if (end > start) emit_read(p, w.d + start, end - start);
			start = end;
			str_unref(m);
			break;
		}
		if (first && n && !s->rescan) pos = had > ml - 1 ? had - (ml - 1) : 0;
		if (s->rescan) pos = start;
		first = s->rescan = false;
		char* hit = memmem(w.d + pos, w.n - pos, m->s, ml);
		str_unref(m);
		if (!hit) break;
		size_t at = (size_t) (hit - w.d), from = start;
		start = pos = at + ml;
		emit_read(p, w.d + from, at - from);
	}
	if (obj_alive(owner) && !start && !b->n) { // nothing was used: keep it as it is, a long line is not copied again and again
		buf_free(b);
		*b = w;
		w = (Buf) {0};
	} else if (obj_alive(owner) && start < w.n) buf_add(b, w.d + start, w.n - start);
	buf_free(&w);
	obj_unref(p);
	obj_unref(owner);
}
static void stream_end(QObj* p, Buf* b) {
	if (obj_isa(p, &t_collector)) {
		Collector* c = (Collector*) p;
		c->src = NULL;
		obj_ref(p);
		if (p->v[SC_WAIT].b) {
			buf_free(&c->data);
			c->data = *b;
			*b = (Buf) {0};
			collector_notify(p);
		}
		if (obj_alive(p)) emit_name(p, "streamFinished", 0, NULL);
		obj_unref(p);
	} else if (b->n && obj_isa(p, &t_split)) emit_read(p, b->d, b->n);
}

// ---- Process --------------------------------------------------------------
enum { PR_RUNNING, PR_PID, PR_COMMAND, PR_CWD, PR_ENV, PR_CLEAR, PR_STDOUT, PR_STDERR, PR_STDIN, PR_NSLOTS };
typedef struct Process Process;
typedef struct {
	Process* p;
	int fd;
	FdSrc* src;
	Buf buf;
	bool discard; // no parser at start, or parser replaced: the rest of this run is thrown away
	QObj* last;   // parser before the current change
} Chan;
struct Process {
	QObj o;
	pid_t pid;
	bool active, target, ready, announce;
	int fail; // errno of a start that is still to be reported
	Chan ch[2];
	int in;
	FdSrc* in_src;
	Buf inq;
	size_t in_off;
	bool in_close;
	char key; // identity for deferred calls; the object's own address is used by obj_delete_later
};
static void start_if_ready(Process* p);

static void chan_close(Chan* c) {
	if (c->fd < 0) return;
	loop_del_fd(c->src);
	close(c->fd);
	c->fd = -1;
}
// What is written may be a password: no copy of it stays in freed memory.
static void inq_free(Process* p) {
	if (p->inq.d) explicit_bzero(p->inq.d, p->inq.cap);
	buf_free(&p->inq);
	p->in_off = 0;
}
static void inq_add(Process* p, const char* s, size_t n) {
	Buf* b = &p->inq;
	if (p->in_off > b->n / 2) { // a reader that always lags behind
		size_t left = b->n - p->in_off;
		memmove(b->d, b->d + p->in_off, left);
		explicit_bzero(b->d + left, b->n - left);
		b->n = left, p->in_off = 0;
	}
	if (b->n + n + 1 > b->cap) {
		size_t cap = MAX(b->n + n + 1, b->cap * 2);
		char* d = xmalloc(cap);
		if (b->d) {
			memcpy(d, b->d, b->n);
			explicit_bzero(b->d, b->cap);
			free(b->d);
		}
		b->d = d, b->cap = cap;
	}
	buf_add(b, s, n);
}
static void in_shut(Process* p) {
	if (p->in >= 0) {
		loop_del_fd(p->in_src);
		close(p->in);
		p->in = -1;
	}
	inq_free(p);
}
static void in_flush(Process* p) {
	while (p->in_off < p->inq.n) {
		ssize_t r = write(p->in, p->inq.d + p->in_off, p->inq.n - p->in_off);
		if (r > 0) p->in_off += (size_t) r;
		else if (r < 0 && errno == EINTR) continue;
		else if (r < 0 && errno == EAGAIN) {
			loop_mod_fd(p->in_src, EPOLLOUT);
			return;
		} else {
			in_shut(p);
			return;
		}
	}
	inq_free(p);
	if (p->in_close) in_shut(p);
	else loop_mod_fd(p->in_src, 0);
}
static void on_in(void* ud, int fd, uint32_t ev) {
	if (ev & (EPOLLERR | EPOLLHUP)) in_shut(ud); // reader gone: epoll would report it forever
	else in_flush(ud);
}
static void chan_data(Chan* c, const char* d, size_t n) {
	QObj* par = c->discard ? NULL : slot_obj(&c->p->o, c == c->p->ch ? PR_STDOUT : PR_STDERR);
	if (par) stream_feed(&c->p->o, par, &c->buf, d, n);
}
static void on_out(void* ud, int fd, uint32_t ev) {
	static char b[READ_CHUNK];
	ssize_t n = read(fd, b, sizeof b);
	if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
	if (n <= 0) chan_close(ud);
	else chan_data(ud, b, (size_t) n);
}

static char** cmd_argv(Process* p, bool expand) {
	JSValueConst cmd = val_js(&p->o.v[PR_COMMAND]);
	bool arr = JS_IsArray(cmd);
	int n = arr ? js_len(cmd) : JS_IsString(cmd) ? 1 : 0;
	if (n <= 0) return NULL;
	char** a = xcalloc((size_t) n + 1, sizeof *a);
	for (int i = 0; i < n; i++) {
		JSValue v = arr ? js_at(cmd, i) : JS_DupValue(js, cmd);
		a[i] = js_cstr(v);
		JS_FreeValue(js, v);
	}
	bool root = starts_with(a[0], "root://");
	if (expand && (root || starts_with(a[0], "file://"))) {
		const char* rel = a[0] + 7;
		char* s = root && shell_root ? path_join(shell_root, *rel == '/' ? rel + 1 : rel) : xstrdup(rel);
		free(a[0]);
		a[0] = s;
	}
	return a;
}
static void strv_free(char** a) {
	for (char** s = a; s && *s; s++) free(*s);
	free(a);
}
static const char* start_var(const char* k) {
	size_t n = strlen(k);
	for (char** s = start_env ? start_env : environ; *s; s++)
		if (!strncmp(*s, k, n) && (*s)[n] == '=') return *s + n + 1;
	return NULL;
}
static char** build_env(Process* p) {
	Vec(char*) e = {0};
	bool clear = p->o.v[PR_CLEAR].b;
	if (!clear)
		for (char** s = start_env ? start_env : environ; *s; s++) vec_push(&e, xstrdup(*s));
	JSValueConst env = val_js(&p->o.v[PR_ENV]);
	JSPropertyEnum* tab = NULL;
	uint32_t n = 0;
	if (JS_IsObject(env) && JS_GetOwnPropertyNames(js, &tab, &n, env, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
		js_report("environment");
		n = 0;
	}
	for (uint32_t i = 0; i < n; i++) {
		const char* k = JS_AtomToCString(js, tab[i].atom);
		JSValue v = k ? js_prop(env, k) : JS_UNDEFINED;
		if (k && *k && !strchr(k, '=') && !JS_IsUndefined(v)) {
			size_t kl = strlen(k);
			for (int j = 0; j < e.n; j++)
				if (!strncmp(e.d[j], k, kl) && e.d[j][kl] == '=') {
					free(e.d[j]);
					vec_del(&e, j);
					j--;
				}
			// null removes an inherited variable, or passes it through a cleared environment
			char* s = !JS_IsNull(v) ? js_cstr(v) : clear && start_var(k) ? xstrdup(start_var(k)) : NULL;
			if (s) vec_push(&e, xasprintf("%s=%s", k, s));
			free(s);
		}
		JS_FreeValue(js, v);
		if (k) JS_FreeCString(js, k);
		JS_FreeAtom(js, tab[i].atom);
	}
	js_free(js, tab);
	vec_push(&e, NULL);
	return e.d;
}

static void on_exit_status(void* ud, int st);
// Start results are reported from the loop, like QProcess does; a handler that restarts a missing
// program would otherwise recurse.
static void announce(void* ud) {
	Process* p = container_of(ud, Process, key);
	QObj* o = &p->o;
	if (!p->announce) return;
	p->announce = false;
	obj_ref(o);
	if (p->fail) {
		char** a = cmd_argv(p, true);
		warn("Process failed to start: %s: %s", a ? a[0] : "", strerror(p->fail));
		strv_free(a);
		p->fail = 0;
		p->active = false;
		slot_store(o, PR_RUNNING, v_bool(false));
		slot_notify(o, PR_RUNNING);
	} else {
		slot_notify(o, PR_PID);
		if (obj_alive(o)) slot_notify(o, PR_RUNNING);
		if (obj_alive(o)) emit_name(o, "started", 0, NULL);
	}
	obj_unref(o);
}
static void start_if_ready(Process* p) {
	if (p->active || !p->ready || !p->target) return;
	char** argv = cmd_argv(p, true);
	if (!argv) return;
	p->target = false;
	char** envp = build_env(p);
	int fds[3] = {-1, -1, -1};
	bool in = p->o.v[PR_STDIN].b;
	pid_t pid = spawn(&(SpawnOpts) {.argv = (const char* const*) argv, .cwd = str_len(p->o.v[PR_CWD].s) ? str_c(p->o.v[PR_CWD].s) : NULL,
	    .envp = envp, .in = in ? &fds[0] : NULL, .out = &fds[1], .err = &fds[2]});
	strv_free(argv);
	strv_free(envp);
	p->active = p->announce = true;
	p->fail = pid < 0 ? -pid : 0;
	p->pid = pid < 0 ? 0 : pid;
	slot_store(&p->o, PR_RUNNING, v_bool(true));
	loop_defer(announce, &p->key);
	if (pid < 0) return;
	loop_watch_child(pid, on_exit_status, p);
	p->in_close = false;
	if (in) {
		set_nonblock(p->in = fds[0]);
		p->in_src = loop_add_fd(p->in, 0, on_in, p);
	}
	for (int i = 0; i < 2; i++) {
		Chan* c = &p->ch[i];
		buf_free(&c->buf);
		set_nonblock(c->fd = fds[i + 1]);
		c->discard = !slot_obj(&p->o, PR_STDOUT + i);
		c->src = loop_add_fd(c->fd, EPOLLIN, on_out, c);
	}
}
static void on_exit_status(void* ud, int st) {
	Process* p = ud;
	QObj* o = &p->o;
	obj_ref(o);
	p->pid = 0;
	in_shut(p);
	if (p->announce) announce(&p->key);
	// Only what is in the pipe now: a background grandchild may keep it open, or keep writing.
	for (int i = 0; i < 2 && obj_alive(o); i++) {
		Chan* c = &p->ch[i];
		int left = 0;
		if (c->fd >= 0 && ioctl(c->fd, FIONREAD, &left) == 0 && left > 0) {
			char* b = xmalloc((size_t) left);
			ssize_t n = read(c->fd, b, (size_t) left);
			if (n > 0) chan_data(c, b, (size_t) n);
			free(b);
		}
	}
	if (obj_alive(o)) {
		Buf rest[2]; // a handler may start the next run, which uses the channels again
		for (int i = 0; i < 2; i++) {
			chan_close(&p->ch[i]);
			rest[i] = p->ch[i].buf;
			p->ch[i].buf = (Buf) {0};
		}
		p->active = false;
		slot_store(o, PR_RUNNING, v_bool(false));
		for (int i = 0; i < 2; i++) {
			QObj* par = obj_alive(o) ? slot_obj(o, PR_STDOUT + i) : NULL;
			if (par) stream_end(par, &rest[i]);
			buf_free(&rest[i]);
		}
		JSValue a[2] = {JS_NewInt32(js, WIFEXITED(st) ? WEXITSTATUS(st) : WTERMSIG(st)), JS_NewInt32(js, !WIFEXITED(st))};
		if (obj_alive(o)) emit_name(o, "exited", 2, a);
		if (obj_alive(o)) slot_notify(o, PR_RUNNING);
		if (obj_alive(o)) slot_notify(o, PR_PID);
		if (obj_alive(o)) start_if_ready(p);
	}
	obj_unref(o);
}

static void run(Process* p, bool on) {
	p->target = on;
	if (on) start_if_ready(p);
	else if (p->pid > 0) kill(p->pid, SIGTERM);
}
static bool set_running(QObj* o, int slot, const Val* v) {
	run((Process*) o, v->b);
	return true;
}
static JSValue get_pid(QObj* o, int slot) {
	Process* p = (Process*) o;
	return p->pid > 0 ? JS_NewInt32(js, p->pid) : JS_NULL;
}
static void command_changed(QObj* o, int slot) { start_if_ready((Process*) o); }
static char* cwd_now(void) {
	char* s = getcwd(NULL, 0);
	return s ? s : xstrdup("/");
}
static bool set_cwd(QObj* o, int slot, const Val* v) {
	const char* s = str_c(v->s);
	char* abs = NULL;
	if (*s) {
		char* base = *s == '/' ? xstrdup("/") : cwd_now();
		char* j = *s == '/' ? xstrdup(s) : path_join(base, s);
		abs = path_norm(j);
		free(j);
		free(base);
	}
	if (strcmp(abs ? abs : "", str_c(o->v[slot].s))) {
		slot_store(o, slot, v_str(str_new(abs ? abs : "")));
		slot_notify(o, slot);
	}
	free(abs);
	return true;
}
static JSValue get_cwd(QObj* o, int slot) {
	if (str_len(o->v[slot].s)) return js_str(str_c(o->v[slot].s));
	char* s = cwd_now();
	JSValue v = js_str(s);
	free(s);
	return v;
}
static void clear_changed(QObj* o, int slot) { emit_name(o, "environmentClearChanged", 0, NULL); }
static void stdin_changed(QObj* o, int slot) {
	Process* p = (Process*) o;
	if (o->v[slot].b || p->in < 0) return;
	p->in_close = true;
	in_flush(p);
}
static void parser_changed(QObj* o, int slot) {
	Process* p = (Process*) o;
	Chan* c = &p->ch[slot - PR_STDOUT];
	if (obj_alive(c->last) && p->active) {
		c->discard = true;
		c->buf.n = 0;
	}
	obj_unref(c->last);
	QObj* par = slot_obj(o, slot);
	c->last = par ? obj_ref(par) : NULL;
	emit_name(o, slot == PR_STDOUT ? "stdoutParserChanged" : "stderrParserChanged", 0, NULL);
	if (obj_alive(o) && c->buf.n && slot_obj(o, slot) == par && par) stream_feed(o, par, &c->buf, NULL, 0);
}

static bool take_context(QObj* o, JSValueConst a) { // a command list or an object describing a process
	if (JS_IsArray(a) || JS_IsString(a)) return set_js(o, PR_COMMAND, JS_DupValue(js, a)), true;
	if (!JS_IsObject(a)) return false;
	static const struct { const char* k; int slot; } f[] = {{"command", PR_COMMAND}, {"environment", PR_ENV}, {"clearEnvironment", PR_CLEAR}, {"workingDirectory", PR_CWD}};
	for (int i = 0; i < LEN(f) && obj_alive(o); i++) {
		JSValue v = js_prop(a, f[i].k);
		if (!JS_IsUndefined(v)) set_slot_js(o, f[i].slot, v, false);
		JS_FreeValue(js, v);
	}
	return true;
}
static JSValue m_exec(QObj* o, int argc, JSValueConst* argv) {
	Process* p = (Process*) o;
	JSValueConst a = ARG(0);
	run(p, false);
	if (!take_context(o, a)) return js_throw("exec: expected a command list or a process context");
	if (!obj_alive(o)) return JS_UNDEFINED;
	char** c = cmd_argv(p, false);
	if (c) run(p, true);
	else warn("Cannot start process as command is empty.");
	strv_free(c);
	return JS_UNDEFINED;
}
static JSValue m_signal(QObj* o, int argc, JSValueConst* argv) {
	Process* p = (Process*) o;
	if (p->pid > 0) kill(p->pid, js_int(ARG(0)));
	return JS_UNDEFINED;
}
static JSValue m_write(QObj* o, int argc, JSValueConst* argv) {
	Process* p = (Process*) o;
	size_t n;
	const char* s = JS_ToCStringLen(js, &n, ARG(0));
	if (!s) return JS_EXCEPTION;
	if (p->in >= 0 && !p->in_close && n) {
		if (p->inq.n - p->in_off + n > WRITE_MAX) warn("Process.write: the process is not reading its input, dropping data");
		else {
			inq_add(p, s, n);
			in_flush(p);
		}
	}
	// Text that is not ASCII is always a converted copy, ours to wipe; ASCII may be the script's own string.
	for (size_t i = 0; i < n; i++)
		if (s[i] & 0x80) {
			explicit_bzero((char*) s, n);
			break;
		}
	JS_FreeCString(js, s);
	return JS_UNDEFINED;
}
static JSValue m_detached(QObj* o, int argc, JSValueConst* argv) {
	Process* p = (Process*) o;
	char** a = cmd_argv(p, false);
	if (!a) {
		warn("Cannot start process as command is empty.");
		return JS_UNDEFINED;
	}
	char** e = build_env(p);
	pid_t r = spawn(&(SpawnOpts) {.argv = (const char* const*) a, .envp = e, .detach = true,
	    .cwd = str_len(o->v[PR_CWD].s) ? str_c(o->v[PR_CWD].s) : NULL});
	if (r < 0) warn("Process failed to start: %s: %s", a[0], strerror(-r));
	strv_free(a);
	strv_free(e);
	return JS_UNDEFINED;
}
static void process_init(QObj* o) {
	Process* p = (Process*) o;
	p->in = -1;
	for (int i = 0; i < 2; i++) p->ch[i].p = p, p->ch[i].fd = -1;
	slot_store(o, PR_COMMAND, v_js(js_array()));
	slot_store(o, PR_ENV, v_js(JS_NewObject(js)));
}
static void process_complete(QObj* o) {
	((Process*) o)->ready = true;
	start_if_ready((Process*) o);
}
static void process_destroy(QObj* o) {
	Process* p = (Process*) o;
	loop_defer_cancel(announce, &p->key);
	if (p->pid > 0) {
		loop_unwatch_child(p->pid);
		kill(p->pid, SIGKILL);
		p->pid = 0;
	}
	in_shut(p);
	for (int i = 0; i < 2; i++) {
		chan_close(&p->ch[i]);
		buf_free(&p->ch[i].buf);
		obj_unref(p->ch[i].last);
		p->ch[i].last = NULL;
	}
}
static const PropDef process_props[] = {
    {PR_RUNNING, "running", T_BOOL, .set = set_running}, {PR_PID, "processId", T_VAR, PF_RO, .js_get = get_pid},
    {PR_COMMAND, "command", T_VAR, .changed = command_changed},
    {PR_CWD, "workingDirectory", T_STR, .set = set_cwd, .js_get = get_cwd}, {PR_ENV, "environment", T_VAR},
    {PR_CLEAR, "clearEnvironment", T_BOOL, .changed = clear_changed},
    {PR_STDOUT, "stdout", T_OBJ, .changed = parser_changed}, {PR_STDERR, "stderr", T_OBJ, .changed = parser_changed},
    {PR_STDIN, "stdinEnabled", T_BOOL, .changed = stdin_changed}};
static const SigDef process_sigs[] = {{"started", NULL}, {"exited", "exitCode,exitStatus"},
    {"environmentClearChanged", NULL}, {"stdoutParserChanged", NULL}, {"stderrParserChanged", NULL}};
static const MethodDef process_methods[] = {
    {"exec", m_exec, 1}, {"signal", m_signal, 1}, {"write", m_write, 1}, {"startDetached", m_detached, 0}};
static TypeDef t_process = {.name = "Process", .module = "Quickshell.Io", .size = sizeof(Process), .nslots = PR_NSLOTS,
    PROPS(process_props), SIGS(process_sigs), METHODS(process_methods), .init = process_init,
    .complete = process_complete, .destroy = process_destroy};

void proc_detached(JSValueConst context) {
	QObj* o = obj_new(&t_process, NULL);
	if (take_context(o, context)) m_detached(o, 0, NULL);
	else warn("execDetached: expected a command list or a process context");
	obj_destroy(o);
}
void reg_qs_io(void) {
	type_register(&t_parser);
	type_register(&t_split);
	type_register(&t_collector);
	type_register(&t_process);
	reg_qs_file();
	reg_qs_socket();
}
