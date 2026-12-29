#include "ipc.h"
#include "engine_int.h"
#include "loop.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

// ---- IpcHandler ---------------------------------------------------------------------------------
enum { IH_ENABLED, IH_TARGET, IH_NSLOTS };
static Vec(QObj*) handlers; // completed ones, oldest first
static void ih_complete(QObj* o) { vec_push(&handlers, o); }
static void conns_forget(QObj* o);
static void ih_destroy(QObj* o) {
	for (int i = 0; i < handlers.n; i++)
		if (handlers.d[i] == o) {
			vec_del(&handlers, i);
			break;
		}
	if (!handlers.n) vec_free(&handlers);
	conns_forget(o);
}
static const PropDef ih_props[] = {{IH_ENABLED, "enabled", T_BOOL, .def = 1}, {IH_TARGET, "target", T_STR}};
static TypeDef t_handler = {.name = "IpcHandler", .module = "Quickshell.Io", .size = sizeof(QObj), .nslots = IH_NSLOTS, PROPS(ih_props), .complete = ih_complete, .destroy = ih_destroy};
static bool usable(const QObj* o) { return o->v[IH_ENABLED].b && str_len(o->v[IH_TARGET].s); }
static QObj* find_handler(const char* target) { // the newest: during a reload both generations exist
	for (int i = handlers.n - 1; i >= 0; i--)
		if (usable(handlers.d[i]) && !strcmp(str_c(handlers.d[i]->v[IH_TARGET].s), target)) return handlers.d[i];
	return NULL;
}

typedef enum { IT_NONE, IT_VOID, IT_STRING, IT_INT, IT_BOOL, IT_REAL, IT_COLOR } IpcType;
static const char* const type_names[] = {"", "void", "string", "int", "bool", "real", "color"};
static IpcType type_of(const char* s) {
	if (!s) return IT_NONE;
	if (!strcmp(s, "double")) return IT_REAL;
	for (int i = 1; i < LEN(type_names); i++)
		if (!strcmp(s, type_names[i])) return i;
	return IT_NONE;
}
static IpcType type_of_slot(const QObj* o, int slot) {
	switch (slot_type(o, slot)) {
	case T_STR: return IT_STRING;
	case T_INT: return IT_INT;
	case T_BOOL: return IT_BOOL;
	case T_REAL: return IT_REAL;
	case T_COLOR: return IT_COLOR;
	default: return IT_NONE;
	}
}
static bool exposed(const Mem* m) { // only what is fully typed can be converted to and from text
	const QMember* d = m->decl;
	if (!d) return false;
	if (m->k == K_FUNC) {
		if (!type_of(d->type)) return false;
	} else if (m->k != K_SIGNAL || d->params.n > 1) return false;
	for (int i = 0; i < d->params.n; i++)
		if (type_of(d->params.d[i].type) <= IT_VOID) return false;
	return true;
}
// Names from clients are compared as text: atoms are never given back.
static bool changes(const QObj* o, const char* name) { // is it the "…Changed" of a property declared in QML
	size_t n = strlen(name);
	if (!ends_with(name, "Changed")) return false;
	for (int l = o->nlv - 1; l >= 0; l--) {
		const Shape* s = o->lv[l].shape;
		for (int i = 0; i < s->m.n; i++) {
			const char* p = atom_str(s->m.d[i].name);
			if ((s->m.d[i].k == K_PROP || s->m.d[i].k == K_ALIAS) && s->m.d[i].idx >= IH_NSLOTS && strlen(p) == n - 7 && !memcmp(p, name, n - 7)) return true;
		}
	}
	return false;
}
static const Mem* own_mem(const QObj* o, const char* name, MKind k) {
	for (int l = o->nlv - 1; l >= 0; l--) {
		const Shape* s = o->lv[l].shape;
		for (int i = 0; i < s->m.n; i++)
			if (s->m.d[i].k == k && !strcmp(atom_str(s->m.d[i].name), name) && (k == K_PROP ? s->m.d[i].idx >= IH_NSLOTS && type_of_slot(o, s->m.d[i].idx) : exposed(&s->m.d[i]))) return &s->m.d[i];
	}
	return NULL;
}
static void describe(Buf* b, const QObj* o, const Mem* m) {
	const char* n = atom_str(m->name);
	if (m->k == K_PROP) {
		buf_printf(b, "property %s: %s", n, type_names[type_of_slot(o, m->idx)]);
		return;
	}
	buf_printf(b, m->k == K_FUNC ? "function %s(" : "signal %s(", n);
	for (int i = 0; i < m->decl->params.n; i++) buf_printf(b, "%s%s: %s", i ? ", " : "", m->decl->params.d[i].name, type_names[type_of(m->decl->params.d[i].type)]);
	buf_puts(b, ")");
	if (m->k == K_FUNC) buf_printf(b, ": %s", type_names[type_of(m->decl->type)]);
}
static void describe_all(Buf* b, const QObj* o) {
	static const MKind kinds[] = {K_FUNC, K_PROP, K_SIGNAL};
	buf_printf(b, "target %s", str_c(o->v[IH_TARGET].s));
	for (int k = 0; k < 3; k++)
		for (int l = 0; l < o->nlv; l++) {
			const Shape* s = o->lv[l].shape;
			if (l && s == o->lv[l - 1].shape) continue;
			for (int i = 0; i < s->m.n; i++)
				if (s->m.d[i].k == kinds[k] && own_mem(o, atom_str(s->m.d[i].name), kinds[k]) == &s->m.d[i]) {
					buf_puts(b, "\n  ");
					describe(b, o, &s->m.d[i]);
				}
		}
	buf_putc(b, '\n');
}
static bool from_text(IpcType t, const char* s, JSValue* out) {
	char* end;
	errno = 0;
	switch (t) {
	case IT_STRING: *out = js_str(s); return true;
	case IT_INT: {
		long v = strtol(s, &end, 10);
		*out = JS_NewInt32(js, (int) v);
		return *s && !*end && !errno && v >= INT32_MIN && v <= INT32_MAX;
	}
	case IT_BOOL: {
		bool t1 = !strcmp(s, "true"), f = !strcmp(s, "false");
		long v = strtol(s, &end, 10);
		*out = JS_NewBool(js, t1 || (!f && v));
		return t1 || f || (*s && !*end && !errno);
	}
	case IT_REAL: *out = JS_NewFloat64(js, strtod(s, &end)); return *s && !*end;
	case IT_COLOR: {
		uint32_t c = 0;
		bool ok = color_parse(s, &c);
		*out = js_make_color(c);
		return ok;
	}
	default: *out = JS_UNDEFINED; return false;
	}
}
static void to_text(Buf* b, IpcType t, JSValueConst v) {
	uint32_t c;
	switch (t) {
	case IT_INT: buf_printf(b, "%d", js_int(v)); break;
	case IT_BOOL: buf_puts(b, JS_ToBool(js, v) > 0 ? "true" : "false"); break;
	case IT_REAL: buf_printf(b, "%.6g", js_num(v)); break;
	case IT_COLOR:
		if (js_to_color(v, &c)) buf_printf(b, "#%08x", c);
		break;
	case IT_STRING: {
		char* s = JS_IsUndefined(v) || JS_IsNull(v) ? xstrdup("") : js_cstr(v);
		buf_puts(b, s);
		free(s);
		break;
	}
	default: return;
	}
	buf_putc(b, '\n');
}

// ---- Server ------------------------------------------------------------------------------------------
enum { MAX_CONNS = 64, MAX_REQUEST = 1 << 20, MAX_QUEUE = 4 << 20 };
typedef struct Conn {
	int fd;
	FdSrc* src;
	Buf in, out;
	QObj* on; // signal being listened to
	int key;
	IpcType arg;
	bool closing;
} Conn;
static struct { int fd; FdSrc* src; char* path; Vec(Conn*) c; Tmr rest; } srv = {.fd = -1};
static void unlisten(Conn* c);
static void conn_free(void* ud) {
	Conn* c = ud;
	for (int i = 0; i < srv.c.n; i++)
		if (srv.c.d[i] == c) {
			vec_del(&srv.c, i);
			break;
		}
	unlisten(c);
	loop_defer_cancel(conn_free, c);
	if (c->src) loop_del_fd(c->src);
	close(c->fd);
	buf_free(&c->in);
	buf_free(&c->out);
	free(c);
}
static void conn_close(Conn* c) { // from anywhere, even from within a signal handler
	if (c->closing) return;
	c->closing = true;
	loop_del_fd(c->src);
	c->src = NULL;
	loop_defer(conn_free, c);
}
static void conn_flush(Conn* c) {
	while (c->out.n && !c->closing) {
		ssize_t r = send(c->fd, c->out.d, c->out.n, MSG_NOSIGNAL | MSG_DONTWAIT);
		if (r < 0 && errno == EINTR) continue;
		if (r < 0 && errno == EAGAIN) break;
		if (r <= 0) {
			conn_close(c);
			return;
		}
		memmove(c->out.d, c->out.d + r, c->out.n - (size_t) r);
		c->out.n -= (size_t) r;
	}
	if (!c->closing) loop_mod_fd(c->src, EPOLLIN | (c->out.n ? EPOLLOUT : 0));
}
static void reply(Conn* c, int code, bool more, const char* text) {
	if (c->closing) return;
	if (c->out.n > MAX_QUEUE) { // the client stopped reading
		conn_close(c);
		return;
	}
	buf_printf(&c->out, "{\"code\":%d,\"more\":%s,\"out\":", code, more ? "true" : "false");
	buf_json_str(&c->out, text ? text : "");
	buf_puts(&c->out, "}\n");
	conn_flush(c);
}
static void heard(void* ud, QObj* o, int argc, JSValueConst* argv) {
	Conn* c = ud;
	Buf b = {0};
	if (c->arg) to_text(&b, c->arg, ARG(0));
	else buf_putc(&b, '\n');
	reply(c, 0, true, b.d);
	buf_free(&b);
}
static void unlisten(Conn* c) {
	if (!c->on) return;
	if (obj_alive(c->on)) obj_disconnect(c->on, c->key, heard, c);
	obj_unref(c->on);
	c->on = NULL;
}
static void conns_forget(QObj* o) {
	for (int i = 0; i < srv.c.n; i++)
		if (srv.c.d[i]->on == o) reply(srv.c.d[i], 255, false, "Target not found.\n"), unlisten(srv.c.d[i]);
}
static void call(Conn* c, QObj* h, const char* name, JSValueConst args) {
	const Mem* m = own_mem(h, name, K_FUNC);
	if (!m) {
		reply(c, 255, false, "Function not found.\n");
		return;
	}
	const QMember* d = m->decl;
	int n = js_len(args), want = d->params.n;
	Buf b = {0};
	JSValue v[16];
	int got = 0;
	if (n != want || want > LEN(v)) {
		buf_printf(&b, "Too %s arguments provided (%d required but %d were provided.)\nFunction definition: ", want < n ? "many" : "few", want, n);
		describe(&b, h, m);
		buf_putc(&b, '\n');
		reply(c, 255, false, b.d);
		goto end;
	}
	for (; got < n; got++) {
		JSValue a = js_at(args, got);
		char* s = js_cstr(a);
		JS_FreeValue(js, a);
		IpcType t = type_of(d->params.d[got].type);
		bool ok = from_text(t, s, &v[got]);
		if (!ok) {
			JS_FreeValue(js, v[got]);
			buf_printf(&b, "Unable to parse argument %d as %s. Provided argument: %s\nFunction definition: ", got + 1, type_names[t], s);
			describe(&b, h, m);
			buf_putc(&b, '\n');
			reply(c, 255, false, b.d);
		}
		free(s);
		if (!ok) goto end;
	}
	IpcType ret = type_of(d->type);
	JSValue f = obj_get(h, name), r = js_callv(f, JS_UNDEFINED, n, (JSValueConst*) v);
	JS_FreeValue(js, f);
	to_text(&b, ret, r);
	JS_FreeValue(js, r);
	reply(c, 0, false, b.d);
end:
	for (int i = 0; i < got; i++) JS_FreeValue(js, v[i]);
	buf_free(&b);
}
static void request(Conn* c, const char* line, size_t len) {
	JSValue q = js_json_parse(line, len);
	char *cmd = js_prop_str(q, "cmd"), *target = js_prop_str(q, "target"), *name = js_prop_str(q, "name");
	Buf b = {0};
	QObj* h = target && *target ? find_handler(target) : NULL;
	bool named = name && *name;
	if (!cmd) reply(c, 255, false, "Invalid request.\n");
	else if (!strcmp(cmd, "kill")) {
		reply(c, 0, false, "");
		loop_quit(0);
	} else if (!strcmp(cmd, "show") && !(target && *target)) {
		for (int i = 0; i < handlers.n; i++)
			if (usable(handlers.d[i]) && find_handler(str_c(handlers.d[i]->v[IH_TARGET].s)) == handlers.d[i]) describe_all(&b, handlers.d[i]);
		reply(c, 0, false, b.d);
	} else if (!h) reply(c, 255, false, "Target not found.\n");
	else if (!strcmp(cmd, "show")) {
		const Mem* m = named ? own_mem(h, name, K_FUNC) : NULL;
		if (named && !m) m = own_mem(h, name, K_PROP);
		if (named && !m) m = own_mem(h, name, K_SIGNAL);
		if (m) describe(&b, h, m), buf_putc(&b, '\n');
		else if (!named) describe_all(&b, h);
		reply(c, named && !m ? 255 : 0, false, named && !m ? "Function not found.\n" : b.d);
	} else if (!strcmp(cmd, "prop")) {
		const Mem* m = named ? own_mem(h, name, K_PROP) : NULL;
		if (m) {
			JSValue v = mem_read(h, m);
			to_text(&b, type_of_slot(h, m->idx), v);
			JS_FreeValue(js, v);
		}
		reply(c, m ? 0 : 255, false, m ? b.d : "Property not found.\n");
	} else if (!strcmp(cmd, "listen")) {
		const Mem* m = named ? own_mem(h, name, K_SIGNAL) : NULL;
		int key = m || (named && changes(h, name)) ? sig_find(h, name) : -1;
		if (key < 0) reply(c, 255, false, "Signal not found.\n");
		else {
			unlisten(c);
			c->on = obj_ref(h);
			c->key = key;
			c->arg = m && m->decl->params.n ? type_of(m->decl->params.d[0].type) : IT_NONE;
			obj_connect(h, c->key, heard, c);
		}
	} else if (!strcmp(cmd, "call")) {
		JSValue args = js_prop(q, "args");
		obj_ref(h);
		if (!JS_IsArray(args)) reply(c, 255, false, "Invalid request.\n");
		else call(c, h, named ? name : "", args);
		obj_unref(h);
		JS_FreeValue(js, args);
	} else reply(c, 255, false, "Invalid request.\n");
	buf_free(&b);
	free(cmd);
	free(target);
	free(name);
	JS_FreeValue(js, q);
}
static void on_conn(void* ud, int fd, uint32_t ev) {
	Conn* c = ud;
	if (ev & EPOLLOUT) conn_flush(c);
	if (c->closing || !(ev & (EPOLLIN | EPOLLHUP | EPOLLERR))) return;
	char b[8192];
	ssize_t r = recv(fd, b, sizeof b, MSG_DONTWAIT);
	if (r < 0 && (errno == EAGAIN || errno == EINTR)) return;
	if (r <= 0 || c->in.n + (size_t) r > MAX_REQUEST) {
		conn_close(c);
		return;
	}
	buf_add(&c->in, b, (size_t) r);
	for (char* nl; !c->closing && c->in.n && (nl = memchr(c->in.d, '\n', c->in.n));) {
		size_t len = (size_t) (nl - c->in.d);
		char* line = xasprintf("%.*s", (int) len, c->in.d);
		memmove(c->in.d, nl + 1, c->in.n - len - 1);
		c->in.n -= len + 1;
		request(c, line, strlen(line));
		free(line);
	}
}
static void accept_again(void* ud) { loop_mod_fd(srv.src, EPOLLIN); }
static void on_accept(void* ud, int fd, uint32_t ev) {
	int k = accept4(fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
	if (k < 0) {
		if (errno == EAGAIN || errno == EINTR || errno == ECONNABORTED) return;
		loop_mod_fd(srv.src, 0); // out of descriptors or memory: the socket would stay readable and spin
		timer_start(&srv.rest, 250, 0, accept_again, NULL);
		return;
	}
	struct ucred cr = {.uid = (uid_t) -1};
	socklen_t n = sizeof cr;
	if (getsockopt(k, SOL_SOCKET, SO_PEERCRED, &cr, &n) || cr.uid != getuid() || srv.c.n >= MAX_CONNS) {
		close(k);
		return;
	}
	Conn* c = xcalloc(1, sizeof *c);
	c->fd = k;
	c->src = loop_add_fd(k, EPOLLIN, on_conn, c);
	vec_push(&srv.c, c);
}
static bool address(const char* path, struct sockaddr_un* a) {
	*a = (struct sockaddr_un) {.sun_family = AF_UNIX};
	if (strlen(path) >= sizeof a->sun_path) return false;
	strcpy(a->sun_path, path);
	return true;
}
bool ipc_serve(const char* path) {
	struct sockaddr_un a;
	if (!address(path, &a)) return false;
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0) return false;
	mode_t old = umask(0177);
	bool ok = !bind(fd, (struct sockaddr*) &a, sizeof a) && !listen(fd, 16);
	umask(old);
	if (!ok) {
		close(fd);
		return false;
	}
	srv.fd = fd;
	srv.path = xstrdup(path);
	srv.src = loop_add_fd(fd, EPOLLIN, on_accept, NULL);
	return true;
}
void ipc_stop(void) {
	if (srv.fd < 0) return;
	while (srv.c.n) {
		Conn* c = srv.c.d[srv.c.n - 1];
		if (!c->closing) conn_flush(c);
		conn_free(c);
	}
	vec_free(&srv.c);
	timer_stop(&srv.rest);
	loop_del_fd(srv.src);
	close(srv.fd);
	unlink(srv.path);
	free(srv.path);
	srv.fd = -1;
	srv.path = NULL;
}

// ---- Client --------------------------------------------------------------------------------------------
int ipc_request(const char* path, const char* json, bool once) {
	struct sockaddr_un a;
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0), code = 255;
	if (fd < 0 || !address(path, &a) || connect(fd, (struct sockaddr*) &a, sizeof a)) {
		printf("Could not connect to the instance: %s\n", strerror(errno));
		if (fd >= 0) close(fd);
		return 255;
	}
	size_t n = strlen(json);
	for (size_t i = 0; i < n;) {
		ssize_t r = send(fd, json + i, n - i, MSG_NOSIGNAL);
		if (r <= 0) break;
		i += (size_t) r;
	}
	(void) !send(fd, "\n", 1, MSG_NOSIGNAL);
	Buf in = {0};
	for (bool done = false; !done;) {
		char b[8192];
		ssize_t r = recv(fd, b, sizeof b, 0);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		buf_add(&in, b, (size_t) r);
		for (char* nl; !done && in.n && (nl = memchr(in.d, '\n', in.n));) {
			JSValue v = js_json_parse(in.d, (size_t) (nl - in.d));
			char* out = js_prop_str(v, "out");
			JSValue more = js_prop(v, "more");
			done = !JS_ToBool(js, more) || once;
			code = (int) js_prop_num(v, "code", 255);
			fputs(out ? out : "", stdout);
			fflush(stdout);
			free(out);
			JS_FreeValue(js, more);
			JS_FreeValue(js, v);
			size_t used = (size_t) (nl - in.d) + 1;
			memmove(in.d, in.d + used, in.n - used);
			in.n -= used;
		}
	}
	buf_free(&in);
	close(fd);
	return code;
}
void reg_ipc(void);
void reg_ipc(void) { type_register(&t_handler); }
