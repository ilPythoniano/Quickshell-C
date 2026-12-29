// Quickshell.I3: i3 and sway IPC.
#include "engine.h"
#include "loop.h"
#include "modules.h"
#include <errno.h>
#include <math.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define MOD "Quickshell.I3"
#define MAGIC "i3-ipc"
enum { MAGIC_LEN = 6, HEADER = 14, MAX_MSG = 16 << 20 };
enum { RUN_COMMAND, GET_WORKSPACES, SUBSCRIBE, GET_OUTPUTS, GET_TREE };
#define EV_WORKSPACE 0x80000000u
#define EV_OUTPUT 0x80000001u
#define EV_LAST 0x80000015u

enum { M_ID, M_NAME, M_POWER, M_WS, M_X, M_Y, M_W, M_H, M_SCALE, M_FOCUSED, M_IPC, M_NSLOTS };
enum { W_ID, W_NAME, W_NUM, W_URGENT, W_ACTIVE, W_FOCUSED, W_MON, W_IPC, W_NSLOTS };
enum { I_PATH, I_FWS, I_FMON, I_MONS, I_WSS, I_NSLOTS };
enum { E_TYPE, E_DATA, E_NSLOTS };
enum { L_SUBS, L_NSLOTS };

static TypeDef t_i3, t_monitor, t_workspace, t_event, t_listener;

// ---- Connection -----------------------------------------------------------
typedef struct Conn {
	QObj *owner, *ev;
	const char* sig;                                          // the owner's signal for every message
	void (*on_msg)(uint32_t type, JSValueConst data);         // before the signal; optional
	void (*on_open)(void);                                    // requests to send first; optional
	void (*on_ready)(void);                                   // later, from the loop; optional
	char *path, *events;
	int fd, tries;
	FdSrc* src;
	Tmr tmr;
	Buf in, out;
	double since, delay;
	bool busy, dead; // freed while its messages are being delivered
} Conn;

static int unix_connect(const char* path) { // fd or -errno
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	if (strlen(path) >= sizeof(a.sun_path)) return -ENAMETOOLONG;
	strcpy(a.sun_path, path);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0) return -errno;
	if (connect(fd, (struct sockaddr*) &a, sizeof(a)) == 0) return fd;
	int e = errno;
	close(fd);
	return -e;
}
static void conn_close(Conn* c) {
	timer_stop(&c->tmr);
	if (c->src) loop_del_fd(c->src);
	if (c->fd >= 0) close(c->fd);
	c->src = NULL;
	c->fd = -1;
	c->in.n = c->out.n = 0;
}
static void conn_free(Conn* c) {
	if (!c) return;
	conn_close(c);
	c->dead = true;
	if (c->busy) return;
	buf_free(&c->in);
	buf_free(&c->out);
	free(c->path);
	free(c->events);
	free(c);
}
static void conn_flush(Conn* c) {
	size_t at = 0;
	while (at < c->out.n) {
		ssize_t n = send(c->fd, c->out.d + at, c->out.n - at, MSG_NOSIGNAL);
		if (n > 0) at += (size_t) n;
		else if (errno == EAGAIN) break;
		else if (errno != EINTR) at = c->out.n; // reading reports the broken connection
	}
	if (at) memmove(c->out.d, c->out.d + at, c->out.n - at);
	c->out.n -= at;
	loop_mod_fd(c->src, c->out.n ? EPOLLIN | EPOLLOUT : EPOLLIN);
}
static void conn_send(Conn* c, uint32_t type, const char* payload) {
	size_t n = strlen(payload);
	if (!c || c->fd < 0) {
		warn("IPC connection is not open, ignoring request.");
		return;
	}
	if (n > MAX_MSG || c->out.n > MAX_MSG) {
		warn("I3 is not reading its socket, ignoring request.");
		return;
	}
	uint32_t head[2] = {(uint32_t) n, type}; // native byte order
	buf_add(&c->out, MAGIC, MAGIC_LEN);
	buf_add(&c->out, head, sizeof(head));
	buf_add(&c->out, payload, n);
	conn_flush(c);
}
static void conn_open(void* ud);
static void conn_fatal(Conn* c) { // the stream cannot be resynchronised
	warn("Fatal IPC error occurred, recreating connection");
	conn_close(c);
	c->delay = now_ms() - c->since > 5000 ? 0 : MIN(MAX(c->delay * 2, 50), 30000);
	timer_start(&c->tmr, c->delay, 0, conn_open, c);
}
static const char* event_name(uint32_t t) {
	static const char* const cmds[] = {"run_command", "get_workspaces", "subscribe", "get_outputs", "get_tree"};
	static const char* const evs[] = {"workspace", "output", "mode", "window", "barconfig_update", "binding", "shutdown", "tick"};
	if (t <= GET_TREE) return cmds[t];
	t -= EV_WORKSPACE;
	return t < (uint32_t) LEN(evs) ? evs[t] : t == 0x14 ? "bar_state_update" : t == 0x15 ? "input" : "unknown";
}
static void conn_message(Conn* c, uint32_t type, const char* p, size_t n) {
	if (type > GET_TREE && (type < EV_WORKSPACE || type > EV_LAST)) {
		warn("Received unknown event");
		return;
	}
	JSValue v = js_json_parse(p, n);
	if (JS_IsObject(v)) {
		slot_store(c->ev, E_TYPE, v_str(str_new(event_name(type))));
		slot_store(c->ev, E_DATA, v_str(str_newn(p, n)));
		if (c->on_msg) c->on_msg(type, v);
		if (!c->dead) {
			JSValue j = obj_js(c->ev);
			emit_name(c->owner, c->sig, 1, (JSValueConst*) &j);
			JS_FreeValue(js, j);
		}
	} else warn("Invalid JSON value in I3 message");
	JS_FreeValue(js, v);
}
static void conn_io(void* ud, int fd, uint32_t ev) {
	Conn* c = ud;
	if (ev & EPOLLOUT) conn_flush(c);
	char b[65536];
	ssize_t got = read(fd, b, sizeof(b)); // one read per wakeup, so a flood cannot starve the loop
	if (got < 0 && (errno == EAGAIN || errno == EINTR)) return;
	if (got <= 0) {
		warn("I3 event socket disconnected.");
		conn_close(c);
		return;
	}
	buf_add(&c->in, b, (size_t) got);
	c->busy = true;
	size_t at = 0;
	while (!c->dead && c->in.n - at >= HEADER) {
		const char* p = c->in.d + at;
		uint32_t head[2];
		memcpy(head, p + MAGIC_LEN, sizeof(head));
		if (memcmp(p, MAGIC, MAGIC_LEN)) warn("No magic sequence found in string.");
		else if (head[0] > MAX_MSG) warn("I3 message of %u bytes is too long", head[0]);
		else if (c->in.n - at - HEADER < head[0]) break;
		else {
			at += HEADER + head[0];
			conn_message(c, head[1], p + HEADER, head[0]);
			continue;
		}
		conn_fatal(c);
		at = 0;
		break;
	}
	c->busy = false;
	if (c->dead) return conn_free(c);
	if (at) memmove(c->in.d, c->in.d + at, c->in.n - at);
	c->in.n -= at;
}
static void conn_ready(void* ud) {
	Conn* c = ud;
	if (c->on_ready) c->on_ready();
}
static void conn_open(void* ud) {
	Conn* c = ud;
	c->fd = unix_connect(c->path);
	if (c->fd == -EAGAIN && c->tries++ < 100) { // the listen backlog is full
		timer_start(&c->tmr, 20, 0, conn_open, c);
		return;
	}
	c->tries = 0;
	if (c->fd < 0) {
		warn("Unable to connect to I3 socket: %s", strerror(-c->fd));
		c->fd = -1;
		return;
	}
	c->since = now_ms();
	c->src = loop_add_fd(c->fd, EPOLLIN, conn_io, c);
	conn_send(c, SUBSCRIBE, c->events);
	if (c->on_open) c->on_open();
	timer_start(&c->tmr, 0, 0, conn_ready, c); // handlers in the document do not exist yet
}
static Conn* conn_new(QObj* owner, const char* sig, const char* events) {
	const char* path = getenv("I3SOCK");
	if (!path || !*path) {
		warn("$I3SOCK is unset. Trying $SWAYSOCK.");
		path = getenv("SWAYSOCK");
	}
	if (!path || !*path) {
		warn("$SWAYSOCK and I3SOCK are unset. Cannot connect to socket.");
		return NULL;
	}
	Conn* c = xcalloc(1, sizeof(*c));
	*c = (Conn) {.owner = owner, .ev = obj_new(&t_event, owner), .sig = sig, .path = xstrdup(path), .events = xstrdup(events), .fd = -1};
	return c;
}

// ---- State ----------------------------------------------------------------
typedef struct { QObj o; Conn* c; } I3;
typedef struct { QObj o; char* json; } Node; // workspace or monitor; json: the text of lastIpcObject
static I3* i3;

// Related properties are stored first and signalled together, so a handler never sees half an update.
typedef struct { QObj* o; int slot; } Chg;
static Vec(Chg) chgs;

static void later(QObj* o, int slot, Val v) {
	if (val_eq(&o->v[slot], &v)) {
		if (v.t != T_OBJ) val_free(&v); // objects are borrowed
		return;
	}
	slot_store(o, slot, v);
	vec_push(&chgs, ((Chg) {obj_ref(o), slot}));
}
static bool alive(void) { return i3 && !(i3->o.fl & (OF_DEAD | OF_DESTROYING)); }
static QObj* mons(void) { return slot_obj(&i3->o, I_MONS); }
static QObj* wss(void) { return slot_obj(&i3->o, I_WSS); }
#define EACH(x, model) for (int _i = 0; _i < model_count(model); _i++) for (QObj* x = model_at(model, _i); x; x = NULL)

static void flush(void) {
	if (!alive()) return;
	QObj* fm = slot_obj(&i3->o, I_FMON);
	QObj* fw = fm ? slot_obj(fm, M_WS) : NULL;
	later(&i3->o, I_FWS, v_obj(fw));
	EACH(m, mons()) later(m, M_FOCUSED, v_bool(m == fm));
	EACH(w, wss()) {
		QObj* m = slot_obj(w, W_MON);
		later(w, W_ACTIVE, v_bool(m && slot_obj(m, M_WS) == w));
		later(w, W_FOCUSED, v_bool(w == fw));
	}
	typeof(chgs) c = chgs;
	memset(&chgs, 0, sizeof(chgs));
	for (int i = 0; i < c.n; i++) {
		if (obj_alive(c.d[i].o)) slot_notify(c.d[i].o, c.d[i].slot);
		obj_unref(c.d[i].o);
	}
	vec_free(&c);
}

// i3 uses pointers as ids; they are truncated like the original does.
static int jint(JSValueConst o, const char* k) {
	double d = js_prop_num(o, k, 0);
	return fabs(d) < 9e18 ? (int) (int64_t) d : 0;
}
static bool jbool(JSValueConst o, const char* k) {
	JSValue v = js_prop(o, k);
	bool r = JS_ToBool(js, v) > 0;
	JS_FreeValue(js, v);
	return r;
}
static char* jstr(JSValueConst o, const char* k) {
	char* s = js_prop_str(o, k);
	return s ? s : xstrdup("");
}
static QObj* find_name(QObj* model, int slot, const char* s) {
	EACH(x, model) if (!strcmp(str_c(x->v[slot].s), s)) return x;
	return NULL;
}
static QObj* find_ws(JSValueConst o, bool by_name) { // the name first: ids are only a fallback
	char* name = jstr(o, "name");
	QObj* w = by_name && *name ? find_name(wss(), W_NAME, name) : NULL;
	free(name);
	int id = jint(o, "id");
	if (!w && id) EACH(x, wss()) if (!w && x->v[W_ID].i == id) w = x;
	return w;
}
static QObj* find_monitor(const char* name, bool create) {
	QObj* m = find_name(mons(), M_NAME, name);
	if (m || !create) return m;
	m = obj_new(&t_monitor, &i3->o);
	later(m, M_NAME, v_str(str_new(name)));
	model_insert(mons(), -1, m);
	return m;
}
static void set_ipc(QObj* o, int slot, JSValueConst data) {
	JSValue t = JS_JSONStringify(js, data, JS_UNDEFINED, JS_UNDEFINED);
	char* s = js_cstr(t);
	JS_FreeValue(js, t);
	Node* n = (Node*) o;
	if (n->json && !strcmp(n->json, s)) return free(s);
	free(n->json);
	n->json = s;
	later(o, slot, v_js(JS_DupValue(js, data)));
}
static void ws_place(QObj* w) { // sorted by number
	int i = 0, n = model_count(wss());
	while (i < n && w->v[W_NUM].i > model_at(wss(), i)->v[W_NUM].i) i++;
	model_insert(wss(), i, w);
}
static void ws_update(QObj* w, JSValueConst o) {
	int num = jint(o, "num");
	bool listed = model_index(wss(), w) >= 0, moved = num != w->v[W_NUM].i;
	set_ipc(w, W_IPC, o);
	later(w, W_ID, v_int(jint(o, "id")));
	later(w, W_NUM, v_int(num));
	later(w, W_URGENT, v_bool(jbool(o, "urgent")));
	char *name = jstr(o, "name"), *out = jstr(o, "output");
	later(w, W_NAME, v_str(str_new(name)));
	later(w, W_MON, v_obj(*out ? find_monitor(out, true) : NULL));
	free(name);
	free(out);
	if (listed && moved) model_remove(wss(), w);
	if (!listed || moved) ws_place(w);
}
static void drop(QObj* model, QObj* o) {
	model_remove(model, o);
	obj_destroy(o);
}
// Removes the objects that a full reply no longer names.
static void prune(QObj* model, int slot, JSValueConst reply) {
	for (int i = model_count(model) - 1; i >= 0; i--) {
		QObj* o = model_at(model, i);
		bool found = false;
		for (int k = 0, n = js_len(reply); k < n && !found; k++) {
			JSValue e = js_at(reply, k);
			char* name = jstr(e, "name");
			found = !strcmp(name, str_c(o->v[slot].s));
			free(name);
			JS_FreeValue(js, e);
		}
		if (!found) drop(model, o);
	}
}
static bool named(JSValueConst o) {
	char* s = jstr(o, "name");
	bool r = *s;
	free(s);
	return r;
}
static void on_workspaces(JSValueConst a) {
	for (int i = 0, n = js_len(a); i < n; i++) {
		JSValue o = js_at(a, i);
		if (named(o)) {
			char* name = jstr(o, "name");
			QObj* w = find_name(wss(), W_NAME, name);
			free(name);
			if (!w) w = obj_new(&t_workspace, &i3->o);
			ws_update(w, o);
			QObj* fm = slot_obj(&i3->o, I_FMON);
			if (jbool(o, "focused") && !(fm && slot_obj(fm, M_WS))) later(&i3->o, I_FMON, v_obj(slot_obj(w, W_MON)));
		}
		JS_FreeValue(js, o);
	}
	prune(wss(), W_NAME, a);
}
static void on_outputs(JSValueConst a) {
	for (int i = 0, n = js_len(a); i < n; i++) {
		JSValue o = js_at(a, i), r = js_prop(o, "rect");
		char *name = jstr(o, "name"), *ws = jstr(o, "current_workspace");
		if (*name) {
			QObj* m = find_monitor(name, true);
			set_ipc(m, M_IPC, o);
			later(m, M_ID, v_int(jint(o, "id")));
			later(m, M_POWER, v_bool(jbool(o, "power")));
			later(m, M_X, v_int(jint(r, "x")));
			later(m, M_Y, v_int(jint(r, "y")));
			later(m, M_W, v_int(jint(r, "width")));
			later(m, M_H, v_int(jint(r, "height")));
			later(m, M_SCALE, v_real(js_prop_num(o, "scale", 0)));
			later(m, M_WS, v_obj(*ws ? find_name(wss(), W_NAME, ws) : NULL));
		}
		free(name);
		free(ws);
		JS_FreeValue(js, r);
		JS_FreeValue(js, o);
	}
	prune(mons(), M_NAME, a);
}
static void on_workspace_event(JSValueConst d) {
	char* what = jstr(d, "change");
	JSValue cur = js_prop(d, "current"), old = js_prop(d, "old");
	QObj* w;
	if (!strcmp(what, "reload")) conn_send(i3->c, GET_WORKSPACES, "");
	else if (!named(cur)) warn("I3 workspace event \"%s\" without a workspace", what);
	else if (!strcmp(what, "init")) {
		w = find_ws(cur, false);
		ws_update(w ? w : obj_new(&t_workspace, &i3->o), cur);
	} else if (!strcmp(what, "focus")) {
		if (named(old) && (w = find_ws(old, true))) ws_update(w, old);
		w = find_ws(cur, true);
		if (!w) w = obj_new(&t_workspace, &i3->o);
		ws_update(w, cur);
		QObj* m = slot_obj(w, W_MON);
		if (m) {
			later(m, M_WS, v_obj(w));
			later(&i3->o, I_FMON, v_obj(m));
		}
	} else if (!strcmp(what, "empty")) {
		if ((w = find_ws(cur, true))) drop(wss(), w);
	} else if (!strcmp(what, "move") || !strcmp(what, "rename") || !strcmp(what, "urgent")) {
		if ((w = find_ws(cur, true))) ws_update(w, cur);
		else warn("Workspace of I3 event \"%s\" doesn't exist", what);
	}
	free(what);
	JS_FreeValue(js, cur);
	JS_FreeValue(js, old);
}
static void on_command(JSValueConst a) {
	for (int i = 0, n = js_len(a); i < n; i++) {
		JSValue o = js_at(a, i);
		char* e = jstr(o, "error");
		if (!jbool(o, "success")) warn("Error occurred while running command: %s", e);
		free(e);
		JS_FreeValue(js, o);
	}
}
static void i3_message(uint32_t type, JSValueConst d) {
	if (!alive()) return;
	bool list = JS_IsArray(d);
	if (type == EV_WORKSPACE) on_workspace_event(d);
	else if (type == EV_OUTPUT) conn_send(i3->c, GET_OUTPUTS, ""); // the event does not say what changed
	else if (type == SUBSCRIBE) {}
	else if (type > GET_OUTPUTS) warn("Unhandled event: %s", event_name(type));
	else if (!list) warn("Unexpected I3 reply to %s", event_name(type));
	else if (type == GET_WORKSPACES) on_workspaces(d);
	else if (type == GET_OUTPUTS) on_outputs(d);
	else on_command(d);
	flush();
}
static void i3_open(void) { // workspaces first, or the initial focus is not found
	conn_send(i3->c, GET_WORKSPACES, "");
	conn_send(i3->c, GET_OUTPUTS, "");
}
static void i3_ready(void) { emit_name(&i3->o, "connected", 0, NULL); }

// ---- Types ----------------------------------------------------------------
static void node_init(QObj* o) { slot_store(o, o->type == &t_monitor ? M_IPC : W_IPC, v_js(JS_NewObject(js))); }
static void node_destroy(QObj* o) {
	free(((Node*) o)->json);
	if (!alive()) return;
	bool mon = o->type == &t_monitor;
	if (mon && i3->o.v[I_FMON].o == o) later(&i3->o, I_FMON, v_obj(NULL));
	EACH(x, mon ? wss() : mons()) if (x->v[mon ? W_MON : M_WS].o == o) later(x, mon ? W_MON : M_WS, v_obj(NULL));
}
static JSValue ws_activate(QObj* o, int argc, JSValueConst* argv) {
	char b[48];
	snprintf(b, sizeof(b), "workspace number %d", o->v[W_NUM].i);
	if (i3) conn_send(i3->c, RUN_COMMAND, b);
	return JS_UNDEFINED;
}
static JSValue i3_dispatch(QObj* o, int argc, JSValueConst* argv) {
	char* s = js_cstr(ARG(0));
	conn_send(((I3*) o)->c, RUN_COMMAND, s);
	free(s);
	return JS_UNDEFINED;
}
static JSValue i3_ref_mon(QObj* o, int argc, JSValueConst* argv) {
	conn_send(((I3*) o)->c, GET_OUTPUTS, "");
	return JS_UNDEFINED;
}
static JSValue i3_ref_ws(QObj* o, int argc, JSValueConst* argv) {
	conn_send(((I3*) o)->c, GET_WORKSPACES, "");
	return JS_UNDEFINED;
}
static JSValue by_name(QObj* model, int slot, JSValueConst name) {
	char* s = js_cstr(name);
	QObj* o = find_name(model, slot, s);
	free(s);
	return obj_js(o);
}
static JSValue i3_find_ws(QObj* o, int argc, JSValueConst* argv) { return by_name(wss(), W_NAME, ARG(0)); }
static JSValue i3_find_mon(QObj* o, int argc, JSValueConst* argv) { return by_name(mons(), M_NAME, ARG(0)); }
static JSValue i3_monitor_for(QObj* o, int argc, JSValueConst* argv) {
	QObj* screen = js_obj(ARG(0));
	if (!screen) return JS_NULL;
	JSValue n = obj_get(screen, "name"), r = by_name(mons(), M_NAME, n);
	JS_FreeValue(js, n);
	return r;
}
static void i3_init(QObj* o) {
	i3 = (I3*) o;
	slot_store(o, I_MONS, v_obj(model_new(o)));
	slot_store(o, I_WSS, v_obj(model_new(o)));
	Conn* c = i3->c = conn_new(o, "rawEvent", "[\"workspace\",\"output\"]");
	if (!c) return;
	slot_store(o, I_PATH, v_str(str_new(c->path)));
	c->on_msg = i3_message;
	c->on_open = i3_open;
	c->on_ready = i3_ready;
	conn_open(c);
}
static void i3_destroy(QObj* o) {
	conn_free(((I3*) o)->c);
	for (int i = 0; i < chgs.n; i++) obj_unref(chgs.d[i].o);
	vec_free(&chgs);
	if (i3 == (I3*) o) i3 = NULL;
}

typedef struct { QObj o; Conn* c; char* json; bool ready; } Listener;
static void listen_start(Listener* l) {
	conn_free(l->c);
	l->c = NULL;
	if (!l->ready || !strcmp(l->json, "[]")) return;
	if ((l->c = conn_new(&l->o, "ipcEvent", l->json))) conn_open(l->c);
}
static bool listen_set(QObj* o, int slot, const Val* v) {
	Listener* l = (Listener*) o;
	JSValue in = val_js(v), list = js_array();
	if (JS_IsString(in)) js_push(list, JS_DupValue(js, in));
	else for (int i = 0, n = JS_IsArray(in) ? js_len(in) : 0; i < n; i++) {
		JSValue e = js_at(in, i);
		char* s = js_cstr(e);
		js_push(list, js_str(s));
		free(s);
		JS_FreeValue(js, e);
	}
	JSValue t = JS_JSONStringify(js, list, JS_UNDEFINED, JS_UNDEFINED);
	char* json = js_cstr(t);
	JS_FreeValue(js, t);
	if (!strcmp(json, l->json)) {
		free(json);
		JS_FreeValue(js, list);
		return true;
	}
	free(l->json);
	l->json = json;
	slot_store(o, slot, v_js(list));
	listen_start(l);
	slot_notify(o, slot);
	return true;
}
static void listen_init(QObj* o) {
	((Listener*) o)->json = xstrdup("[]");
	slot_store(o, L_SUBS, v_js(js_array()));
}
static void listen_complete(QObj* o) {
	((Listener*) o)->ready = true;
	listen_start((Listener*) o);
}
static void listen_destroy(QObj* o) {
	conn_free(((Listener*) o)->c);
	free(((Listener*) o)->json);
}

static const PropDef mon_props[] = {
	{M_ID, "id", T_INT, PF_RO, -1}, {M_NAME, "name", T_STR, PF_RO}, {M_POWER, "power", T_BOOL, PF_RO},
	{M_WS, "activeWorkspace", T_OBJ, PF_RO}, {M_WS, "focusedWorkspace", T_OBJ, PF_RO}, {M_X, "x", T_INT, PF_RO},
	{M_Y, "y", T_INT, PF_RO}, {M_W, "width", T_INT, PF_RO}, {M_H, "height", T_INT, PF_RO},
	{M_SCALE, "scale", T_REAL, PF_RO, 1}, {M_FOCUSED, "focused", T_BOOL, PF_RO}, {M_IPC, "lastIpcObject", T_VAR, PF_RO},
};
static TypeDef t_monitor = {.name = "I3Monitor", .module = MOD, .size = sizeof(Node), .nslots = M_NSLOTS,
	PROPS(mon_props), .fl = TF_UNCREATABLE, .init = node_init, .destroy = node_destroy};

static const PropDef ws_props[] = {
	{W_ID, "id", T_INT, PF_RO, -1}, {W_NAME, "name", T_STR, PF_RO}, {W_NUM, "number", T_INT, PF_RO, -1},
	{W_NUM, "num", T_INT, PF_RO, -1}, {W_URGENT, "urgent", T_BOOL, PF_RO}, {W_ACTIVE, "active", T_BOOL, PF_RO},
	{W_FOCUSED, "focused", T_BOOL, PF_RO}, {W_MON, "monitor", T_OBJ, PF_RO}, {W_IPC, "lastIpcObject", T_VAR, PF_RO},
};
static const MethodDef ws_methods[] = {{"activate", ws_activate, 0}};
static TypeDef t_workspace = {.name = "I3Workspace", .module = MOD, .size = sizeof(Node), .nslots = W_NSLOTS,
	PROPS(ws_props), METHODS(ws_methods), .fl = TF_UNCREATABLE, .init = node_init, .destroy = node_destroy};

static const PropDef ev_props[] = {{E_TYPE, "type", T_STR, PF_RO | PF_SILENT}, {E_DATA, "data", T_STR, PF_RO | PF_SILENT}};
static TypeDef t_event = {.name = "I3Event", .module = MOD, .size = sizeof(QObj), .nslots = E_NSLOTS,
	PROPS(ev_props), .fl = TF_UNCREATABLE};

static const PropDef i3_props[] = {
	{I_PATH, "socketPath", T_STR, PF_RO}, {I_FWS, "focusedWorkspace", T_OBJ, PF_RO}, {I_FMON, "focusedMonitor", T_OBJ, PF_RO},
	{I_MONS, "monitors", T_OBJ, PF_RO}, {I_WSS, "workspaces", T_OBJ, PF_RO},
};
static const SigDef i3_sigs[] = {{"rawEvent", "event"}, {"connected", NULL}};
static const MethodDef i3_methods[] = {
	{"dispatch", i3_dispatch, 1}, {"refreshMonitors", i3_ref_mon, 0}, {"refreshWorkspaces", i3_ref_ws, 0},
	{"findWorkspaceByName", i3_find_ws, 1}, {"findMonitorByName", i3_find_mon, 1}, {"monitorFor", i3_monitor_for, 1},
};
static TypeDef t_i3 = {.name = "I3", .module = MOD, .size = sizeof(I3), .nslots = I_NSLOTS,
	PROPS(i3_props), SIGS(i3_sigs), METHODS(i3_methods), .fl = TF_SINGLETON, .init = i3_init, .destroy = i3_destroy};

static const PropDef listen_props[] = {{L_SUBS, "subscriptions", T_VAR, .set = listen_set}};
static const SigDef listen_sigs[] = {{"ipcEvent", "event"}};
static TypeDef t_listener = {.name = "I3IpcListener", .module = MOD, .size = sizeof(Listener), .nslots = L_NSLOTS,
	PROPS(listen_props), SIGS(listen_sigs), .init = listen_init, .complete = listen_complete, .destroy = listen_destroy};

void reg_i3(void);
void reg_i3(void) {
	TypeDef* all[] = {&t_monitor, &t_workspace, &t_event, &t_i3, &t_listener};
	for (int i = 0; i < LEN(all); i++) type_register(all[i]);
}
