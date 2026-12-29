// Quickshell.Hyprland: compositor IPC, focus grabs, global shortcuts and per-window surface hints.
#include "engine.h"
#include "loop.h"
#include "modules.h"
#include "wl.h"
#include <errno.h>
#include <math.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

// Set by the window module.
QObj* (*hook_screen_for_output)(const char* name);
QObj* (*hook_toplevel_for_wl)(struct WlTop* t);
struct WlTop* (*hook_wl_for_toplevel)(QObj* toplevel);
struct WlSurf* (*hook_surf_for_window)(QObj* window);
// Rectangles of a Region object applied to a window of w×h, logical pixels, malloc'd; returns the count.
int (*hook_region_rects)(QObj* region, QObj* window, RectI** out);

// Called by the window module when a foreign toplevel appears/disappears and when a window's surface changes.
void hypr_wl_toplevel(struct WlTop* t, bool closed);
void hypr_surface_changed(QObj* window);
__attribute__((weak)) void reg_i3(void);

enum { M_ID, M_NAME, M_DESC, M_X, M_Y, M_W, M_H, M_SCALE, M_IPC, M_WS, M_FOCUSED, M_NSLOTS };
enum { W_ADDR, W_ID, W_NAME, W_ACTIVE, W_FOCUSED, W_URGENT, W_FULL, W_IPC, W_MON, W_TOPS, W_NSLOTS };
enum { T_ADDR, T_HANDLE, T_WL, T_TITLE, T_ACTIVE, T_URGENT, T_IPC, T_WS, T_MON, T_NSLOTS };
enum { H_LUA, H_REQPATH, H_EVPATH, H_FMON, H_FWS, H_ATOP, H_MONS, H_WSS, H_TOPS, H_NSLOTS };
enum { E_NAME, E_DATA, E_NSLOTS };
enum { MAX_REPLY = 16 << 20, MAX_LINE = 1 << 20 };

static TypeDef t_hyprland, t_monitor, t_workspace, t_toplevel, t_event;

typedef struct { QObj o; uint64_t addr; WlTop* wl; bool attached; } Top;
typedef struct Hypr {
	QObj o;
	QObj* ev;
	int fd;
	FdSrc* src;
	Buf in;
	Tmr retry;
	double delay;
	bool req_mon, req_ws, req_top, have_mons;
} Hypr;
static Hypr* hy;
typedef struct { WlTop* t; uint64_t addr; bool asked; } Map;
static Vec(Map) maps;
static Vec(Top*) atts;

// ---- Grouped updates ------------------------------------------------------
// One event changes several related properties. They are all stored first and signalled together, so a
// handler never sees a half-updated state.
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
static void later_str(QObj* o, int slot, const char* s) { later(o, slot, v_str(str_new(s))); }
static bool alive(void) { return hy && !(hy->o.fl & (OF_DEAD | OF_DESTROYING)); }
static QObj* mons(void) { return slot_obj(&hy->o, H_MONS); }
static QObj* wss(void) { return slot_obj(&hy->o, H_WSS); }
static QObj* tops(void) { return slot_obj(&hy->o, H_TOPS); }
#define EACH(x, model) for (int _i = 0; _i < model_count(model); _i++) for (QObj* x = model_at(model, _i); x; x = NULL)

static void flush(void) {
	if (!alive()) return;
	QObj *fm = slot_obj(&hy->o, H_FMON), *act = slot_obj(&hy->o, H_ATOP);
	QObj* fw = fm ? slot_obj(fm, M_WS) : NULL;
	later(&hy->o, H_FWS, v_obj(fw));
	EACH(m, mons()) later(m, M_FOCUSED, v_bool(m == fm));
	EACH(t, tops()) {
		QObj* w = slot_obj(t, T_WS);
		later(t, T_MON, v_obj(w ? slot_obj(w, W_MON) : NULL));
		if (t->v[T_ACTIVE].b != (t == act)) {
			later(t, T_ACTIVE, v_bool(t == act));
			later(t, T_URGENT, v_bool(false));
		}
	}
	EACH(w, wss()) {
		QObj *m = slot_obj(w, W_MON), *list = slot_obj(w, W_TOPS);
		later(w, W_ACTIVE, v_bool(m && slot_obj(m, M_WS) == w));
		later(w, W_FOCUSED, v_bool(w == fw));
		bool urgent = false;
		for (int i = 0; i < model_count(list); i++) urgent |= model_at(list, i)->v[T_URGENT].b;
		if (urgent && w == fw) {
			for (int i = 0; i < model_count(list); i++) later(model_at(list, i), T_URGENT, v_bool(false));
			urgent = false;
		}
		later(w, W_URGENT, v_bool(urgent));
	}
	typeof(chgs) c = chgs;
	memset(&chgs, 0, sizeof(chgs));
	for (int i = 0; i < c.n; i++) {
		if (obj_alive(c.d[i].o)) slot_notify(c.d[i].o, c.d[i].slot);
		obj_unref(c.d[i].o);
	}
	vec_free(&c);
}

// ---- Requests -------------------------------------------------------------
typedef struct Req {
	struct Req* next;
	int fd, tries, arg;
	FdSrc* src;
	Tmr tmr;
	char* text;
	Buf in;
	void (*cb)(struct Req* r, bool ok);
} Req;
static Req* reqs;

static void req_free(Req* r) {
	for (Req** p = &reqs; *p; p = &(*p)->next) {
		if (*p != r) continue;
		*p = r->next;
		break;
	}
	timer_stop(&r->tmr);
	if (r->src) loop_del_fd(r->src);
	if (r->fd >= 0) close(r->fd);
	free(r->text);
	buf_free(&r->in);
	free(r);
}
static void req_done(Req* r, bool ok) {
	if (!ok) warn("Error making hyprland request: %s", r->text);
	if (alive()) r->cb(r, ok);
	req_free(r);
}
static void req_timeout(void* ud) { req_done(ud, false); }
static void req_read(void* ud, int fd, uint32_t ev) {
	Req* r = ud;
	char b[16384];
	for (;;) {
		ssize_t n = read(fd, b, sizeof(b));
		if (n > 0) {
			buf_add(&r->in, b, (size_t) n);
			if (r->in.n > MAX_REPLY) return req_done(r, false);
		}
		else if (n == 0) return req_done(r, true);
		else if (errno == EAGAIN) return;
		else if (errno != EINTR) return req_done(r, r->in.n > 0);
	}
}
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
static void req_connect(void* ud) {
	Req* r = ud;
	r->fd = unix_connect(str_c(hy->o.v[H_REQPATH].s));
	if (r->fd == -EAGAIN && r->tries++ < 100) { // the listen backlog is full
		timer_start(&r->tmr, 20, 0, req_connect, r);
		return;
	}
	size_t n = strlen(r->text);
	if (r->fd < 0 || send(r->fd, r->text, n, MSG_NOSIGNAL) != (ssize_t) n) return req_done(r, false);
	r->src = loop_add_fd(r->fd, EPOLLIN, req_read, r);
	timer_start(&r->tmr, 10000, 0, req_timeout, r);
}
static void request(char* text, int arg, void (*cb)(Req*, bool)) { // takes text
	Req* r = xcalloc(1, sizeof(*r));
	r->fd = -1;
	r->text = text;
	r->arg = arg;
	r->cb = cb;
	r->next = reqs;
	reqs = r;
	req_connect(r);
}
static void on_dispatched(Req* r, bool ok) {
	if (ok && strcmp(r->in.d ? r->in.d : "", "ok"))
		warn("Dispatch request \"%s\" failed with error \"%s\"", r->text + 9, r->in.d ? r->in.d : "");
}
static void dispatch(const char* what) {
	if (!str_len(hy->o.v[H_REQPATH].s)) return;
	request(xasprintf("dispatch %s", what), 0, on_dispatched);
}

// ---- Lookup and creation --------------------------------------------------
static QObj* find_str(QObj* model, int slot, const char* s) {
	EACH(x, model) if (!strcmp(str_c(x->v[slot].s), s)) return x;
	return NULL;
}
static QObj* find_monitor(const char* name, bool create, int id) {
	QObj* m = find_str(mons(), M_NAME, name);
	if (m || !create) return m;
	m = obj_new(&t_monitor, &hy->o);
	later(m, M_ID, v_int(id));
	later_str(m, M_NAME, name);
	model_insert(mons(), -1, m);
	return m;
}
static void ws_address(QObj* w, const char* addr) {
	later_str(w, W_ADDR, addr);
	char* end;
	errno = 0;
	long id = strtol(addr, &end, 10);
	later(w, W_ID, v_int(!*addr || *end || errno || id != (int) id ? -1 : (int) id));
}
static void ws_insert(QObj* w) { // sorted by id
	int i = 0, n = model_count(wss());
	while (i < n && w->v[W_ID].i > model_at(wss(), i)->v[W_ID].i) i++;
	model_insert(wss(), i, w);
}
static QObj* find_ws(const char* name, bool create, const char* addr) {
	QObj* w = addr && *addr ? find_str(wss(), W_ADDR, addr) : NULL;
	if (!w) w = find_str(wss(), W_NAME, name);
	if (w || !create) return w;
	w = obj_new(&t_workspace, &hy->o);
	ws_address(w, addr ? addr : "");
	later_str(w, W_NAME, name);
	ws_insert(w);
	return w;
}
static void top_address(Top* t, uint64_t addr) {
	char b[24];
	snprintf(b, sizeof(b), "%llx", (unsigned long long) addr);
	t->addr = addr;
	later_str(&t->o, T_ADDR, b);
}
static Top* find_top(uint64_t addr, bool create) {
	EACH(t, tops()) if (((Top*) t)->addr == addr) return (Top*) t;
	if (!create) return NULL;
	Top* t = (Top*) obj_new(&t_toplevel, &hy->o);
	top_address(t, addr);
	model_insert(tops(), -1, &t->o);
	return t;
}
static void top_place(QObj* t, QObj* ws) { // on exactly one workspace's list
	later(t, T_WS, v_obj(ws));
	EACH(w, wss()) {
		QObj* list = slot_obj(w, W_TOPS);
		int at = model_index(list, t);
		if (w != ws && at >= 0) model_remove(list, t);
		else if (w == ws && at < 0) model_insert(list, -1, t);
	}
}
static void set_active_ws(QObj* m, QObj* w) {
	if (slot_obj(m, M_WS) == w) return;
	if (w) later(w, W_MON, v_obj(m));
	later(m, M_WS, v_obj(w));
}

// ---- JSON replies ---------------------------------------------------------
static int jint(JSValueConst o, const char* k) {
	double d = js_prop_num(o, k, 0);
	return fabs(d) <= INT32_MAX ? (int) d : 0;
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
static char* ws_key(JSValueConst o) { // `address` since 0.57, the numeric id before
	char* a = jstr(o, "address");
	if (*a) return a;
	free(a);
	return xasprintf("%d", jint(o, "id"));
}
// An array, or undefined: a broken reply must not look like an empty one, which deletes everything.
static JSValue reply_array(Req* r) {
	JSValue a = js_json_parse(r->in.d ? r->in.d : "", r->in.n);
	if (JS_IsArray(a)) return a;
	warn("Invalid hyprland reply to %s", r->text);
	JS_FreeValue(js, a);
	return JS_UNDEFINED;
}
static bool parse_addr(const char* s, uint64_t* out) {
	char* end;
	errno = 0;
	*out = strtoull(s, &end, 16);
	return *s && !*end && !errno;
}
static bool has_str(char** l, int n, const char* s) {
	for (int i = 0; i < n; i++) if (!strcmp(l[i], s)) return true;
	return false;
}

static void on_monitors(Req* r, bool ok) {
	hy->req_mon = false;
	if (!ok) return;
	JSValue a = reply_array(r);
	if (JS_IsUndefined(a)) return;
	hy->have_mons = true;
	Vec(char*) names = {0};
	for (int i = 0, n = js_len(a); i < n; i++) {
		JSValue o = js_at(a, i);
		char* name = jstr(o, "name");
		QObj* m = find_str(mons(), M_NAME, name);
		bool existed = m;
		if (!*name || (!m && !r->arg)) goto next;
		if (!m) m = obj_new(&t_monitor, &hy->o);
		later(m, M_ID, v_int(jint(o, "id")));
		later_str(m, M_NAME, name);
		char* desc = jstr(o, "description");
		later_str(m, M_DESC, desc);
		free(desc);
		later(m, M_X, v_int(jint(o, "x")));
		later(m, M_Y, v_int(jint(o, "y")));
		later(m, M_W, v_int(jint(o, "width")));
		later(m, M_H, v_int(jint(o, "height")));
		later(m, M_SCALE, v_real(js_prop_num(o, "scale", 0)));
		JSValue aw = js_prop(o, "activeWorkspace");
		char *wname = jstr(aw, "name"), *waddr = ws_key(aw);
		QObj* cur = slot_obj(m, M_WS);
		if (*wname && (!cur || strcmp(str_c(cur->v[W_NAME].s), wname))) set_active_ws(m, find_ws(wname, true, waddr));
		free(wname);
		free(waddr);
		JS_FreeValue(js, aw);
		later(m, M_IPC, v_js(JS_DupValue(js, o)));
		if (jbool(o, "focused")) later(&hy->o, H_FMON, v_obj(m));
		if (!existed) model_insert(mons(), -1, m);
		vec_push(&names, xstrdup(name));
	next:
		free(name);
		JS_FreeValue(js, o);
	}
	for (int i = model_count(mons()) - 1; i >= 0; i--) {
		QObj* m = model_at(mons(), i);
		if (has_str(names.d, names.n, str_c(m->v[M_NAME].s))) continue;
		model_remove(mons(), m);
		obj_delete_later(m); // later events may still refer to it
	}
	for (int i = 0; i < names.n; i++) free(names.d[i]);
	vec_free(&names);
	JS_FreeValue(js, a);
	flush();
}
static void on_workspaces(Req* r, bool ok) {
	hy->req_ws = false;
	if (!ok) return;
	JSValue a = reply_array(r);
	if (JS_IsUndefined(a)) return;
	Vec(char*) keys = {0};
	for (int i = 0, n = js_len(a); i < n; i++) {
		JSValue o = js_at(a, i);
		char *key = ws_key(o), *name = jstr(o, "name"), *mon = jstr(o, "monitor");
		QObj* w = find_str(wss(), W_ADDR, key);
		if (!w) EACH(x, wss()) // created by name before its id was known
			if (!w && !str_len(x->v[W_ADDR].s) && !strcmp(str_c(x->v[W_NAME].s), name)) w = x;
		bool existed = w;
		if (!*name || (!w && !r->arg)) goto next;
		if (!w) w = obj_new(&t_workspace, &hy->o);
		if (!str_len(w->v[W_ADDR].s)) {
			ws_address(w, key);
			later_str(w, W_NAME, name);
		}
		QObj* m = slot_obj(w, W_MON);
		if (*mon && (!m || strcmp(str_c(m->v[M_NAME].s), mon)))
			later(w, W_MON, v_obj(find_monitor(mon, true, jint(o, "monitorID"))));
		later(w, W_FULL, v_bool(jbool(o, "hasfullscreen")));
		later(w, W_IPC, v_js(JS_DupValue(js, o)));
		if (!existed) ws_insert(w);
		vec_push(&keys, xstrdup(key));
	next:
		free(key);
		free(name);
		free(mon);
		JS_FreeValue(js, o);
	}
	if (r->arg) for (int i = model_count(wss()) - 1; i >= 0; i--) {
		QObj* w = model_at(wss(), i);
		if (has_str(keys.d, keys.n, str_c(w->v[W_ADDR].s))) continue;
		model_remove(wss(), w);
		obj_destroy(w);
	}
	for (int i = 0; i < keys.n; i++) free(keys.d[i]);
	vec_free(&keys);
	JS_FreeValue(js, a);
	flush();
}
static void on_clients(Req* r, bool ok) {
	hy->req_top = false;
	if (!ok) return;
	JSValue a = reply_array(r);
	if (JS_IsUndefined(a)) return;
	for (int i = 0, n = js_len(a); i < n; i++) {
		JSValue o = js_at(a, i), wo = js_prop(o, "workspace");
		char *addr = jstr(o, "address"), *title = jstr(o, "title"), *ws = jstr(wo, "name");
		uint64_t num;
		if (parse_addr(addr, &num)) {
			Top* t = find_top(num, true);
			later_str(&t->o, T_TITLE, title);
			later(&t->o, T_IPC, v_js(JS_DupValue(js, o)));
			if (*ws) top_place(&t->o, find_ws(ws, true, NULL));
		} else warn("Invalid address in j/clients entry: %s", addr);
		free(addr);
		free(title);
		free(ws);
		JS_FreeValue(js, wo);
		JS_FreeValue(js, o);
	}
	JS_FreeValue(js, a);
	flush();
}
static void refresh_monitors(bool create) {
	if (hy->req_mon || !str_len(hy->o.v[H_REQPATH].s)) return;
	hy->req_mon = true;
	request(xstrdup("j/monitors"), create, on_monitors);
}
static void refresh_workspaces(bool create) {
	if (hy->req_ws || !str_len(hy->o.v[H_REQPATH].s)) return;
	hy->req_ws = true;
	request(xstrdup("j/workspaces"), create, on_workspaces);
}
static void refresh_toplevels(void) {
	if (hy->req_top || !str_len(hy->o.v[H_REQPATH].s)) return;
	hy->req_top = true;
	request(xstrdup("j/clients"), 0, on_clients);
}
static void refresh_all(void) {
	refresh_monitors(true);
	refresh_workspaces(true);
	refresh_toplevels();
}

// ---- Events ---------------------------------------------------------------
// The last argument may contain commas, so the count is needed.
static void split_args(char* s, char** out, int n) {
	for (int i = 0; i < n; i++) {
		out[i] = s;
		char* c = i < n - 1 ? strchr(s, ',') : NULL;
		if (c) *c = 0;
		s = c ? c + 1 : s + strlen(s);
	}
}
static void on_event(const char* e, const char* data) {
	char *copy = xstrdup(data), *a[4];
	uint64_t addr;
	QObj *w, *m;
	if (!strcmp(e, "configreloaded")) refresh_all();
	else if (!strcmp(e, "monitoraddedv2")) {
		split_args(copy, a, 3);
		m = find_monitor(a[1], true, atoi(a[0])); // events may have named it before its creation
		later(m, M_ID, v_int(atoi(a[0])));
		later_str(m, M_DESC, a[2]);
		refresh_monitors(false);
	} else if (!strcmp(e, "monitorremoved")) {
		m = find_str(mons(), M_NAME, data);
		if (m) {
			model_remove(mons(), m);
			obj_delete_later(m);
		} else warn("Got removal for monitor %s which was not previously tracked.", data);
	} else if (!strcmp(e, "createworkspacev2")) {
		split_args(copy, a, 2);
		w = find_ws(a[1], false, NULL);
		if (w) {
			ws_address(w, a[0]);
			later_str(w, W_NAME, a[1]);
		} else {
			find_ws(a[1], true, a[0]);
			refresh_workspaces(false);
		}
	} else if (!strcmp(e, "destroyworkspacev2")) {
		split_args(copy, a, 2);
		w = find_str(wss(), W_ADDR, a[0]);
		if (w) {
			model_remove(wss(), w);
			obj_destroy(w);
			// A removed monitor's workspace moves around and may leave a monitor without one.
			bool lost = false;
			EACH(x, mons()) lost |= !slot_obj(x, M_WS);
			if (lost) refresh_monitors(false);
		} else warn("Got removal for workspace id %s name %s which was not previously tracked.", a[0], a[1]);
	} else if (!strcmp(e, "focusedmon")) {
		split_args(copy, a, 2);
		m = find_monitor(a[0], true, -1);
		later(&hy->o, H_FMON, v_obj(m));
		set_active_ws(m, strcmp(a[1], "?") ? find_ws(a[1], false, NULL) : NULL);
	} else if (!strcmp(e, "workspacev2")) {
		split_args(copy, a, 2);
		if ((m = slot_obj(&hy->o, H_FMON))) set_active_ws(m, find_ws(a[1], true, a[0]));
	} else if (!strcmp(e, "moveworkspacev2")) {
		split_args(copy, a, 3);
		w = find_ws(a[1], true, a[0]);
		later(w, W_MON, v_obj(find_monitor(a[2], true, -1)));
	} else if (!strcmp(e, "renameworkspace")) {
		split_args(copy, a, 2);
		if ((w = find_str(wss(), W_ADDR, a[0]))) later_str(w, W_NAME, a[1]);
	} else if (!strcmp(e, "changeworkspaceid")) {
		split_args(copy, a, 2);
		if ((w = find_str(wss(), W_ADDR, a[0]))) {
			// Named after its id unless renamed. The list is sorted by id.
			if (!strcmp(str_c(w->v[W_NAME].s), a[0])) later_str(w, W_NAME, a[1]);
			model_remove(wss(), w);
			ws_address(w, a[1]);
			ws_insert(w);
		}
	} else if (!strcmp(e, "fullscreen")) {
		if ((w = slot_obj(&hy->o, H_FWS))) later(w, W_FULL, v_bool(!strcmp(data, "1")));
		refresh_workspaces(false); // the change may be on another workspace
	} else if (!strcmp(e, "openwindow")) {
		split_args(copy, a, 4);
		if (parse_addr(a[0], &addr)) {
			if ((w = find_ws(a[1], false, NULL))) {
				Top* t = find_top(addr, true);
				later_str(&t->o, T_TITLE, a[3]);
				top_place(&t->o, w);
			} else warn("Got openwindow for workspace %s which was not previously tracked.", a[1]);
		}
	} else if (!strcmp(e, "closewindow")) {
		Top* t = parse_addr(data, &addr) ? find_top(addr, false) : NULL;
		if (t) {
			model_remove(tops(), &t->o);
			obj_destroy(&t->o);
		} else warn("Got closewindow for address %s which was not previously tracked.", data);
	} else if (!strcmp(e, "movewindowv2")) {
		split_args(copy, a, 3);
		Top* t = parse_addr(a[0], &addr) ? find_top(addr, false) : NULL;
		w = find_ws(a[2], false, NULL);
		if (t && w) top_place(&t->o, w);
		else warn("Got movewindowv2 for %s on workspace %s which was not previously tracked.", a[0], a[2]);
	} else if (!strcmp(e, "windowtitlev2")) {
		split_args(copy, a, 2);
		if (parse_addr(a[0], &addr)) later_str(&find_top(addr, true)->o, T_TITLE, a[1]);
	} else if (!strcmp(e, "activewindowv2")) {
		if (parse_addr(data, &addr)) later(&hy->o, H_ATOP, v_obj(&find_top(addr, true)->o));
	} else if (!strcmp(e, "urgent")) {
		if (parse_addr(data, &addr)) later(&find_top(addr, true)->o, T_URGENT, v_bool(true));
	}
	free(copy);
	flush();
}
static void ev_connect(void* ud);
static void ev_lost(void) {
	loop_del_fd(hy->src);
	close(hy->fd);
	hy->src = NULL;
	hy->fd = -1;
	hy->in.n = 0;
	warn("Hyprland event socket disconnected.");
	timer_start(&hy->retry, hy->delay = 1000, 0, ev_connect, NULL);
}
static void ev_read(void* ud, int fd, uint32_t ev) {
	char b[16384];
	bool lost = false;
	while (!lost && hy->in.n <= MAX_LINE) {
		ssize_t n = read(fd, b, sizeof(b));
		if (n > 0) buf_add(&hy->in, b, (size_t) n);
		else if (n < 0 && errno == EAGAIN) break;
		else lost = n == 0 || errno != EINTR; // complete lines still count
	}
	size_t at = 0;
	for (char* nl; at < hy->in.n && (nl = memchr(hy->in.d + at, '\n', hy->in.n - at));) {
		char *line = hy->in.d + at, *sep;
		*nl = 0;
		at = (size_t) (nl - hy->in.d) + 1;
		if (!(sep = strstr(line, ">>"))) continue;
		*sep = 0;
		slot_store(hy->ev, E_NAME, v_str(str_new(line)));
		slot_store(hy->ev, E_DATA, v_str(str_new(sep + 2)));
		on_event(line, sep + 2);
		JSValue j = obj_js(hy->ev);
		emit_name(&hy->o, "rawEvent", 1, (JSValueConst*) &j);
		JS_FreeValue(js, j);
		if (!alive()) return;
	}
	if (hy->in.n - at > MAX_LINE) {
		warn("Hyprland event is too long.");
		lost = true;
	}
	if (lost) return ev_lost();
	if (at) memmove(hy->in.d, hy->in.d + at, hy->in.n - at);
	hy->in.n -= at;
}
static void ev_connect(void* ud) {
	const char* path = str_c(hy->o.v[H_EVPATH].s);
	bool again = hy->delay > 0;
	hy->fd = unix_connect(path);
	if (hy->fd < 0) {
		if (!again) warn("Unable to connect to hyprland event socket: %s", strerror(-hy->fd));
		hy->delay = again ? MIN(hy->delay * 2, 30000) : 1000;
		// No socket file means this instance is gone for good: a restarted one has a new signature.
		if (file_exists(path)) timer_start(&hy->retry, hy->delay, 0, ev_connect, NULL);
		return;
	}
	hy->src = loop_add_fd(hy->fd, EPOLLIN, ev_read, NULL);
	if (again) refresh_all();
}
static void on_status(Req* r, bool ok) {
	if (ok) {
		JSValue o = js_json_parse(r->in.d ? r->in.d : "", r->in.n);
		char* p = JS_IsObject(o) ? js_prop_str(o, "configProvider") : NULL;
		later(&hy->o, H_LUA, v_bool(p && !strcmp(p, "lua")));
		free(p);
		JS_FreeValue(js, o);
	}
	ev_connect(NULL);
	refresh_all();
	flush();
}

// ---- Wayland toplevels ----------------------------------------------------
static void on_address(void* ud, uint64_t addr) {
	WlTop* wl = ud;
	Map* m = NULL;
	for (int i = 0; i < maps.n; i++) if (maps.d[i].t == wl) m = &maps.d[i];
	if (!m || !addr || !alive()) return;
	m->addr = addr;
	Top* t = find_top(addr, true);
	if (t->wl != wl) {
		t->wl = wl;
		vec_push(&chgs, ((Chg) {obj_ref(&t->o), T_WL}));
	}
	for (int i = 0; i < atts.n; i++) {
		if (atts.d[i]->wl != wl || atts.d[i]->addr) continue;
		top_address(atts.d[i], addr);
		later(&atts.d[i]->o, T_HANDLE, v_obj(&t->o));
	}
	flush();
}
static void ask_addresses(void) {
	if (!hy) return;
	for (int i = 0; i < maps.n; i++) {
		if (maps.d[i].asked) continue;
		maps.d[i].asked = true;
		wl_top_hypr_address(maps.d[i].t, on_address, maps.d[i].t);
	}
}
void hypr_wl_toplevel(WlTop* t, bool closed) {
	int at = -1;
	for (int i = 0; i < maps.n; i++) if (maps.d[i].t == t) at = i;
	if (!closed) {
		if (at < 0) vec_push(&maps, ((Map) {.t = t}));
		ask_addresses();
		return;
	}
	if (at >= 0) vec_del(&maps, at);
	for (int i = 0; i < atts.n; i++) if (atts.d[i]->wl == t) atts.d[i]->wl = NULL;
	if (!alive()) return;
	EACH(x, tops()) {
		if (((Top*) x)->wl != t) continue;
		((Top*) x)->wl = NULL;
		slot_notify(x, T_WL);
	}
}
static void top_wl_refresh(QObj* o, int slot) {
	Top* t = (Top*) o;
	slot_store(o, slot, v_obj(hook_toplevel_for_wl ? hook_toplevel_for_wl(t->wl) : NULL)); // the first read starts the listener
}

// ---- Types ----------------------------------------------------------------
static void ipc_init(QObj* o) {
	int s = o->type == &t_monitor ? M_IPC : o->type == &t_workspace ? W_IPC : T_IPC;
	slot_store(o, s, v_js(JS_NewObject(js)));
	if (s == W_IPC && o->type == &t_workspace) slot_store(o, W_TOPS, v_obj(model_new(o)));
}
static void clear_refs(QObj* model, int slot, QObj* dead) {
	EACH(x, model) if (slot_obj(x, slot) == dead) later(x, slot, v_obj(NULL));
}
static void mon_destroy(QObj* o) {
	if (!alive()) return;
	if (hy->o.v[H_FMON].o == o) later(&hy->o, H_FMON, v_obj(NULL));
	clear_refs(wss(), W_MON, o);
	flush();
}
static void ws_destroy(QObj* o) {
	if (!alive()) return;
	clear_refs(mons(), M_WS, o);
	clear_refs(tops(), T_WS, o);
	flush();
}
static void top_destroy(QObj* o) {
	Top* t = (Top*) o;
	for (int i = 0; i < atts.n; i++) {
		if (atts.d[i] == t) vec_del(&atts, i--);
		else if (alive() && atts.d[i]->o.v[T_HANDLE].o == o) later(&atts.d[i]->o, T_HANDLE, v_obj(NULL));
	}
	if (!alive() || t->attached) return;
	if (hy->o.v[H_ATOP].o == o) later(&hy->o, H_ATOP, v_obj(NULL));
	EACH(w, wss()) if (model_index(slot_obj(w, W_TOPS), o) >= 0) model_remove(slot_obj(w, W_TOPS), o);
	flush();
}
static void att_init(QObj* o) {
	Top* t = (Top*) o;
	t->attached = true;
	top_address(t, 0);
	singleton(&t_hyprland);
	t->wl = hook_wl_for_toplevel ? hook_wl_for_toplevel(o->parent) : NULL;
	vec_push(&atts, t);
	if (!t->wl) return;
	for (int i = 0; i < maps.n; i++) {
		if (maps.d[i].t != t->wl) continue;
		if (maps.d[i].addr) on_address(t->wl, maps.d[i].addr);
		return;
	}
	hypr_wl_toplevel(t->wl, false);
}
static JSValue ws_activate(QObj* o, int argc, JSValueConst* argv) {
	Buf b = {0};
	const char* n = str_c(o->v[W_NAME].s);
	if (hy->o.v[H_LUA].b) {
		buf_puts(&b, "hl.dsp.focus({ workspace = \"");
		for (; *n; n++) {
			if (*n == '"' || *n == '\\') buf_putc(&b, '\\');
			buf_putc(&b, *n);
		}
		buf_puts(&b, "\" })");
	} else buf_printf(&b, "workspace %s", n);
	dispatch(b.d);
	buf_free(&b);
	return JS_UNDEFINED;
}
static JSValue ev_parse(QObj* o, int argc, JSValueConst* argv) {
	int n = CLAMP(js_int(ARG(0)), 0, 256);
	char *copy = xstrdup(str_c(o->v[E_DATA].s)), *a[256];
	split_args(copy, a, n);
	JSValue r = js_array();
	for (int i = 0; i < n; i++) js_push(r, js_str(a[i]));
	free(copy);
	return r;
}
static JSValue h_dispatch(QObj* o, int argc, JSValueConst* argv) {
	char* s = js_cstr(ARG(0));
	dispatch(s);
	free(s);
	return JS_UNDEFINED;
}
static JSValue h_monitor_for(QObj* o, int argc, JSValueConst* argv) {
	QObj* screen = js_obj(ARG(0));
	if (!screen) return JS_NULL;
	JSValue n = obj_get(screen, "name");
	char* name = js_cstr(n);
	JS_FreeValue(js, n);
	// Before the first reply every monitor is unknown: create it so the binding has something to hold.
	QObj* m = find_monitor(name, !hy->have_mons, -1);
	free(name);
	flush();
	return obj_js(m);
}
static JSValue h_ref_mon(QObj* o, int argc, JSValueConst* argv) { refresh_monitors(false); return JS_UNDEFINED; }
static JSValue h_ref_ws(QObj* o, int argc, JSValueConst* argv) { refresh_workspaces(false); return JS_UNDEFINED; }
static JSValue h_ref_top(QObj* o, int argc, JSValueConst* argv) { refresh_toplevels(); return JS_UNDEFINED; }

static void h_init(QObj* o) {
	hy = (Hypr*) o;
	hy->fd = -1;
	hy->ev = obj_new(&t_event, o);
	slot_store(o, H_MONS, v_obj(model_new(o)));
	slot_store(o, H_WSS, v_obj(model_new(o)));
	slot_store(o, H_TOPS, v_obj(model_new(o)));
	const char *his = getenv("HYPRLAND_INSTANCE_SIGNATURE"), *rd = getenv("XDG_RUNTIME_DIR");
	if (!his || !*his) {
		warn("$HYPRLAND_INSTANCE_SIGNATURE is unset. Cannot connect to hyprland.");
		return;
	}
	char* dir = xasprintf("%s/hypr/%s", rd ? rd : "", his);
	if (!is_dir(dir)) {
		free(dir);
		dir = xasprintf("/tmp/hypr/%s", his);
	}
	if (is_dir(dir)) {
		char *a = path_join(dir, ".socket.sock"), *b = path_join(dir, ".socket2.sock");
		slot_store(o, H_REQPATH, v_str(str_new(a)));
		slot_store(o, H_EVPATH, v_str(str_new(b)));
		free(a);
		free(b);
		request(xstrdup("j/status"), 0, on_status);
		ask_addresses();
	} else warn("Unable to find hyprland socket. Cannot connect to hyprland.");
	free(dir);
}
static void h_destroy(QObj* o) {
	while (reqs) req_free(reqs);
	timer_stop(&hy->retry);
	if (hy->src) loop_del_fd(hy->src);
	if (hy->fd >= 0) close(hy->fd);
	buf_free(&hy->in);
	for (int i = 0; i < chgs.n; i++) obj_unref(chgs.d[i].o);
	vec_free(&chgs);
	for (int i = 0; i < maps.n; i++) maps.d[i].asked = false;
	hy = NULL;
}

// ---- Window helpers -------------------------------------------------------
static void put(QObj* o, int slot, Val v) { // bypasses the QML setter
	if (val_eq(&o->v[slot], &v)) {
		if (v.t != T_OBJ) val_free(&v); // objects are borrowed
		return;
	}
	obj_ref(o); // a handler may destroy it
	slot_store(o, slot, v);
	slot_notify(o, slot);
	obj_unref(o);
}
static WlSurf* surf_of(QObj* w) { return obj_alive(w) && hook_surf_for_window ? hook_surf_for_window(w) : NULL; }
static void misc_free(void* m) { wl_misc_free(m); }

// A child of a foreign object that reports its destruction.
typedef struct { QObj o; void (*fn)(void* ud, QObj* parent); void* ud; } Sentinel;
static void sentinel_destroy(QObj* o) {
	Sentinel* s = (Sentinel*) o;
	if (s->fn) s->fn(s->ud, o->parent);
}
static TypeDef t_sentinel = {.name = "Sentinel", .size = sizeof(Sentinel), .destroy = sentinel_destroy};
static Sentinel* sentinel_new(QObj* on, void (*fn)(void*, QObj*), void* ud) {
	Sentinel* s = (Sentinel*) obj_new(&t_sentinel, on);
	s->fn = fn;
	s->ud = ud;
	return s;
}
static void sentinel_drop(Sentinel* s) {
	s->fn = NULL;
	obj_destroy(&s->o);
}
static void surface_signal(void* ud, QObj* o, int argc, JSValueConst* argv) { hypr_surface_changed(o); }
static void track_surface(QObj* w, bool on) {
	int k = slot_find(w, "backingWindowVisible");
	if (k < 0) return;
	obj_disconnect(w, k, surface_signal, NULL); // shared by every user of this window
	if (on) obj_connect(w, k, surface_signal, NULL);
}

// ---- HyprlandFocusGrab ----------------------------------------------------
enum { G_ACTIVE, G_WINDOWS, G_NSLOTS };
typedef struct Grab {
	QObj o;
	bool target, ready;
	WlMisc* misc;
	Vec(Sentinel*) wins; // the window is the sentinel's parent
	Vec(WlSurf*) surfs;
	struct Grab* next;
} Grab;
static Grab* grabs;

static void grab_drop(Grab* g) {
	// Deferred: this may run inside the grab's own `cleared` callback.
	if (g->misc) loop_defer(misc_free, g->misc);
	g->misc = NULL;
	g->surfs.n = 0;
}
static void grab_cleared(void* ud) {
	Grab* g = ud;
	QObj* o = obj_ref(&g->o);
	grab_drop(g);
	g->target = false;
	emit_name(o, "cleared", 0, NULL);
	if (obj_alive(o)) put(o, G_ACTIVE, v_bool(g->misc != NULL));
	obj_unref(o);
}
static void grab_update(void* ud) {
	Grab* g = ud;
	Vec(WlSurf*) s = {0};
	if (g->target && g->ready) for (int i = 0; i < g->wins.n; i++) {
		WlSurf* x = surf_of(g->wins.d[i]->o.parent);
		if (x) vec_push(&s, x);
	}
	if (s.n != g->surfs.n || (s.n && memcmp(s.d, g->surfs.d, (size_t) s.n * sizeof(*s.d)))) {
		if (g->misc) wl_misc_free(g->misc);
		g->misc = NULL;
		uint32_t name;
		if (s.n && !wl_global("hyprland_focus_grab_manager_v1", &name))
			warn("The active compositor does not support the hyprland_focus_grab_v1 protocol. HyprlandFocusGrab will not work.");
		else if (s.n) g->misc = wl_hypr_grab(s.d, s.n, grab_cleared, g);
		vec_free(&g->surfs);
		g->surfs.d = s.d;
		g->surfs.n = s.n;
		g->surfs.cap = s.cap;
	} else vec_free(&s);
	put(&g->o, G_ACTIVE, v_bool(g->misc != NULL));
}
static bool grab_set_active(QObj* o, int slot, const Val* v) {
	Grab* g = (Grab*) o;
	if (v->b == g->target) return true;
	g->target = v->b;
	grab_update(g);
	return true;
}
static void grab_publish(Grab* g) {
	JSValue a = js_array();
	for (int i = 0; i < g->wins.n; i++) js_push(a, obj_js(g->wins.d[i]->o.parent));
	QObj* o = obj_ref(&g->o);
	slot_store(o, G_WINDOWS, v_js(a));
	slot_notify(o, G_WINDOWS);
	obj_unref(o);
}
static void grab_window_gone(void* ud, QObj* w) {
	Grab* g = ud;
	for (int i = 0; i < g->wins.n; i++) if (g->wins.d[i]->o.parent == w) vec_del(&g->wins, i--);
	loop_defer_cancel(grab_update, g); // before the handlers: they may destroy the grab, now or later
	loop_defer(grab_update, g);
	grab_publish(g);
}
static bool grab_set_windows(QObj* o, int slot, const Val* v) {
	Grab* g = (Grab*) o;
	JSValue a = val_js(v);
	Vec(QObj*) next = {0};
	QObj* one = js_obj(a);
	if (one) vec_push(&next, one);
	else if (JS_IsObject(a)) for (int i = 0, n = js_len(a); i < n; i++) {
		JSValue e = js_at(a, i);
		QObj* w = js_obj(e);
		JS_FreeValue(js, e);
		if (w) vec_push(&next, w);
	}
	bool same = next.n == g->wins.n;
	for (int i = 0; same && i < next.n; i++) same = next.d[i] == g->wins.d[i]->o.parent;
	if (!same) {
		for (int i = 0; i < g->wins.n; i++) sentinel_drop(g->wins.d[i]);
		g->wins.n = 0;
		for (int i = 0; i < next.n; i++) {
			vec_push(&g->wins, sentinel_new(next.d[i], grab_window_gone, g));
			track_surface(next.d[i], true);
		}
		obj_ref(o);
		grab_update(g);
		if (obj_alive(o)) grab_publish(g);
		obj_unref(o);
	}
	vec_free(&next);
	return true;
}
static void grab_init(QObj* o) {
	slot_store(o, G_WINDOWS, v_js(js_array()));
	((Grab*) o)->next = grabs;
	grabs = (Grab*) o;
}
static void grab_complete(QObj* o) {
	((Grab*) o)->ready = true;
	grab_update(o);
}
static void grab_destroy(QObj* o) {
	Grab* g = (Grab*) o;
	for (Grab** p = &grabs; *p; p = &(*p)->next) if (*p == g) { *p = g->next; break; }
	loop_defer_cancel(grab_update, g);
	for (int i = 0; i < g->wins.n; i++) sentinel_drop(g->wins.d[i]);
	vec_free(&g->wins);
	if (g->misc) wl_misc_free(g->misc);
	vec_free(&g->surfs);
}

// ---- GlobalShortcut -------------------------------------------------------
enum { S_PRESSED, S_APPID, S_NAME, S_DESC, S_TRIGGER, S_NSLOTS };
typedef struct Shared { // the protocol allows one registration per appid + name
	WlMisc* misc;
	char *appid, *name;
	Vec(QObj*) users;
	struct Shared* next;
} Shared;
typedef struct { QObj o; Shared* sh; } Shortcut;
static Shared* shared;

static void shortcut_event(void* ud, bool pressed) {
	Shared* s = ud;
	Vec(QObj*) l = {0};
	for (int i = 0; i < s->users.n; i++) vec_push(&l, obj_ref(s->users.d[i]));
	for (int i = 0; i < l.n; i++) {
		if (obj_alive(l.d[i])) {
			slot_store(l.d[i], S_PRESSED, v_bool(pressed));
			emit_name(l.d[i], pressed ? "pressed" : "released", 0, NULL);
		}
		if (obj_alive(l.d[i])) slot_notify(l.d[i], S_PRESSED);
		obj_unref(l.d[i]);
	}
	vec_free(&l);
}
static bool shortcut_set(QObj* o, int slot, const Val* v) {
	if (((Shortcut*) o)->sh) {
		warn("GlobalShortcut cannot be modified after creation.");
		return false;
	}
	put(o, slot, val_dup(*v));
	return true;
}
static void shortcut_complete(QObj* o) {
	const char *appid = str_c(o->v[S_APPID].s), *name = str_c(o->v[S_NAME].s);
	uint32_t global;
	if (!*name) {
		warn("Unable to create GlobalShortcut with empty name.");
		return;
	}
	Shared* s = shared;
	while (s && (strcmp(s->appid, appid) || strcmp(s->name, name))) s = s->next;
	if (!s) {
		if (!wl_global("hyprland_global_shortcuts_manager_v1", &global)) {
			warn("The active compositor does not support hyprland_global_shortcuts_v1. GlobalShortcut will not work.");
			return;
		}
		s = xcalloc(1, sizeof(*s));
		s->appid = xstrdup(appid);
		s->name = xstrdup(name);
		s->misc = wl_hypr_shortcut(appid, name, str_c(o->v[S_DESC].s), str_c(o->v[S_TRIGGER].s), shortcut_event, s);
		s->next = shared;
		shared = s;
	}
	vec_push(&s->users, o);
	((Shortcut*) o)->sh = s;
}
static void shortcut_destroy(QObj* o) {
	Shared* s = ((Shortcut*) o)->sh;
	if (!s) return;
	for (int i = 0; i < s->users.n; i++) if (s->users.d[i] == o) vec_del(&s->users, i--);
	if (s->users.n) return;
	for (Shared** p = &shared; *p; p = &(*p)->next) if (*p == s) { *p = s->next; break; }
	if (s->misc) wl_misc_free(s->misc);
	vec_free(&s->users);
	free(s->appid);
	free(s->name);
	free(s);
}

// ---- HyprlandWindow -------------------------------------------------------
enum { X_OPACITY, X_MASK, X_NSLOTS };
typedef struct Win { QObj o; WlSurf* applied; Sentinel* mask; struct Win* next; } Win;
static Win* wins;

static void win_apply(void* ud) {
	Win* w = ud;
	WlSurf* s = surf_of(w->o.parent);
	QObj* mask = slot_obj(&w->o, X_MASK);
	double op = w->o.v[X_OPACITY].d;
	bool needed = op != 1 || mask;
	if (!s || (!needed && w->applied != s)) {
		w->applied = NULL;
		return;
	}
	w->applied = needed ? s : NULL;
	RectI* r = NULL;
	int n = mask && hook_region_rects ? hook_region_rects(mask, w->o.parent, &r) : -1;
	if (n > 0) { // the protocol wants buffer coordinates
		double k = wl_surf_scale(s);
		for (int i = 0; i < n; i++)
			r[i] = (RectI) {(int) (r[i].x * k), (int) (r[i].y * k), (int) (r[i].w * k), (int) (r[i].h * k)};
		wl_hypr_surface(s, op, r, n);
	} else if (n == 0) wl_hypr_surface(s, op, &(RectI) {-1, -1, 1, 1}, 1); // an empty mask hides everything
	else wl_hypr_surface(s, op, NULL, -1);
	free(r);
}
static void win_later(Win* w) {
	loop_defer_cancel(win_apply, w);
	loop_defer(win_apply, w);
}
static bool win_set_opacity(QObj* o, int slot, const Val* v) {
	if (!(v->d >= 0 && v->d <= 1)) {
		warn("Cannot set HyprlandWindow.opacity to a value larger than 1.0 or smaller than 0.0");
		return false;
	}
	win_later((Win*) o);
	put(o, slot, *v);
	return true;
}
static void mask_changed(void* ud, QObj* o, int argc, JSValueConst* argv) { win_later(ud); }
static void mask_gone(void* ud, QObj* mask) {
	Win* w = ud;
	w->mask = NULL;
	win_later(w);
	put(&w->o, X_MASK, v_obj(NULL));
}
static void mask_unhook(Win* w) {
	if (!w->mask) return;
	QObj* m = w->mask->o.parent;
	int k = sig_find(m, "changed");
	if (k >= 0) obj_disconnect(m, k, mask_changed, w);
	sentinel_drop(w->mask);
	w->mask = NULL;
}
static bool win_set_mask(QObj* o, int slot, const Val* v) {
	Win* w = (Win*) o;
	QObj* m = obj_alive(v->o) ? v->o : NULL;
	if (m == slot_obj(o, slot)) return true;
	mask_unhook(w);
	if (m) {
		w->mask = sentinel_new(m, mask_gone, w);
		int k = sig_find(m, "changed");
		if (k >= 0) obj_connect(m, k, mask_changed, w);
	}
	win_later(w);
	put(o, slot, v_obj(m));
	return true;
}
static void win_init(QObj* o) {
	((Win*) o)->next = wins;
	wins = (Win*) o;
	if (o->parent) track_surface(o->parent, true);
}
static void win_destroy(QObj* o) {
	Win* w = (Win*) o;
	for (Win** p = &wins; *p; p = &(*p)->next) if (*p == w) { *p = w->next; break; }
	loop_defer_cancel(win_apply, w);
	mask_unhook(w);
}
void hypr_surface_changed(QObj* window) {
	for (Win* w = wins; w; w = w->next) if (w->o.parent == window) win_later(w);
	for (Grab* g = grabs; g; g = g->next)
		for (int i = 0; i < g->wins.n; i++) if (g->wins.d[i]->o.parent == window) {
			loop_defer_cancel(grab_update, g);
			loop_defer(grab_update, g);
		}
}

// ---- Tables ---------------------------------------------------------------
#define MOD "Quickshell.Hyprland"
static const PropDef mon_props[] = {
	{M_ID, "id", T_INT, PF_RO}, {M_NAME, "name", T_STR, PF_RO}, {M_DESC, "description", T_STR, PF_RO},
	{M_X, "x", T_INT, PF_RO}, {M_Y, "y", T_INT, PF_RO}, {M_W, "width", T_INT, PF_RO}, {M_H, "height", T_INT, PF_RO},
	{M_SCALE, "scale", T_REAL, PF_RO}, {M_IPC, "lastIpcObject", T_VAR, PF_RO},
	{M_WS, "activeWorkspace", T_OBJ, PF_RO}, {M_FOCUSED, "focused", T_BOOL, PF_RO},
};
static TypeDef t_monitor = {.name = "HyprlandMonitor", .module = MOD, .size = sizeof(QObj), .nslots = M_NSLOTS,
	PROPS(mon_props), .fl = TF_UNCREATABLE, .init = ipc_init, .destroy = mon_destroy};

static const PropDef ws_props[] = {
	{W_ADDR, "address", T_STR, PF_RO}, {W_ID, "id", T_INT, PF_RO, -1}, {W_NAME, "name", T_STR, PF_RO},
	{W_ACTIVE, "active", T_BOOL, PF_RO}, {W_FOCUSED, "focused", T_BOOL, PF_RO}, {W_URGENT, "urgent", T_BOOL, PF_RO},
	{W_FULL, "hasFullscreen", T_BOOL, PF_RO}, {W_IPC, "lastIpcObject", T_VAR, PF_RO},
	{W_MON, "monitor", T_OBJ, PF_RO}, {W_TOPS, "toplevels", T_OBJ, PF_RO},
};
static const MethodDef ws_methods[] = {{"activate", ws_activate, 0}};
static TypeDef t_workspace = {.name = "HyprlandWorkspace", .module = MOD, .size = sizeof(QObj), .nslots = W_NSLOTS,
	PROPS(ws_props), METHODS(ws_methods), .fl = TF_UNCREATABLE, .init = ipc_init, .destroy = ws_destroy};

static const PropDef top_props[] = {
	{T_ADDR, "address", T_STR, PF_RO}, {T_HANDLE, "handle", T_OBJ, PF_RO},
	{T_WL, "wayland", T_OBJ, PF_RO, .refresh = top_wl_refresh}, {T_TITLE, "title", T_STR, PF_RO},
	{T_ACTIVE, "activated", T_BOOL, PF_RO}, {T_URGENT, "urgent", T_BOOL, PF_RO},
	{T_IPC, "lastIpcObject", T_VAR, PF_RO}, {T_WS, "workspace", T_OBJ, PF_RO}, {T_MON, "monitor", T_OBJ, PF_RO},
};
static TypeDef t_toplevel_att = {.name = "HyprlandToplevelAttached", .super = &t_toplevel, .size = sizeof(Top),
	.nslots = T_NSLOTS, .fl = TF_UNCREATABLE, .init = att_init};
static TypeDef t_toplevel = {.name = "HyprlandToplevel", .module = MOD, .size = sizeof(Top), .nslots = T_NSLOTS,
	PROPS(top_props), .fl = TF_UNCREATABLE, .init = ipc_init, .destroy = top_destroy, .attached = &t_toplevel_att};

static const PropDef ev_props[] = {
	{E_NAME, "name", T_STR, PF_RO | PF_SILENT}, {E_DATA, "data", T_STR, PF_RO | PF_SILENT},
};
static const MethodDef ev_methods[] = {{"parse", ev_parse, 1}};
static TypeDef t_event = {.name = "HyprlandEvent", .module = MOD, .size = sizeof(QObj), .nslots = E_NSLOTS,
	PROPS(ev_props), METHODS(ev_methods), .fl = TF_UNCREATABLE};

static const PropDef h_props[] = {
	{H_LUA, "usingLua", T_BOOL, PF_RO}, {H_REQPATH, "requestSocketPath", T_STR, PF_RO},
	{H_EVPATH, "eventSocketPath", T_STR, PF_RO}, {H_FMON, "focusedMonitor", T_OBJ, PF_RO},
	{H_FWS, "focusedWorkspace", T_OBJ, PF_RO}, {H_ATOP, "activeToplevel", T_OBJ, PF_RO},
	{H_MONS, "monitors", T_OBJ, PF_RO}, {H_WSS, "workspaces", T_OBJ, PF_RO}, {H_TOPS, "toplevels", T_OBJ, PF_RO},
};
static const SigDef h_sigs[] = {{"rawEvent", "event"}};
static const MethodDef h_methods[] = {
	{"dispatch", h_dispatch, 1}, {"monitorFor", h_monitor_for, 1}, {"refreshMonitors", h_ref_mon, 0},
	{"refreshWorkspaces", h_ref_ws, 0}, {"refreshToplevels", h_ref_top, 0},
};
static TypeDef t_hyprland = {.name = "Hyprland", .module = MOD, .size = sizeof(Hypr), .nslots = H_NSLOTS,
	PROPS(h_props), SIGS(h_sigs), METHODS(h_methods), .fl = TF_SINGLETON, .init = h_init, .destroy = h_destroy};

static const PropDef grab_props[] = {
	{G_ACTIVE, "active", T_BOOL, .set = grab_set_active}, {G_WINDOWS, "windows", T_VAR, .set = grab_set_windows},
};
static const SigDef grab_sigs[] = {{"cleared", NULL}};
static TypeDef t_grab = {.name = "HyprlandFocusGrab", .module = MOD, .size = sizeof(Grab), .nslots = G_NSLOTS,
	PROPS(grab_props), SIGS(grab_sigs), .init = grab_init, .complete = grab_complete, .destroy = grab_destroy};

static const PropDef shortcut_props[] = {
	{S_PRESSED, "pressed", T_BOOL, PF_RO}, {S_APPID, "appid", T_STR, .sdef = "quickshell", .set = shortcut_set},
	{S_NAME, "name", T_STR, .set = shortcut_set}, {S_DESC, "description", T_STR, .set = shortcut_set},
	{S_TRIGGER, "triggerDescription", T_STR, .set = shortcut_set},
};
static const SigDef shortcut_sigs[] = {{"pressed", NULL}, {"released", NULL}};
static TypeDef t_shortcut = {.name = "GlobalShortcut", .module = MOD, .size = sizeof(Shortcut), .nslots = S_NSLOTS,
	PROPS(shortcut_props), SIGS(shortcut_sigs), .complete = shortcut_complete, .destroy = shortcut_destroy};

static const PropDef win_props[] = {
	{X_OPACITY, "opacity", T_REAL, .def = 1, .set = win_set_opacity}, {X_MASK, "visibleMask", T_OBJ, .set = win_set_mask},
};
static TypeDef t_win_att = {.name = "HyprlandWindowAttached", .size = sizeof(Win), .nslots = X_NSLOTS,
	PROPS(win_props), .fl = TF_UNCREATABLE, .init = win_init, .destroy = win_destroy};
static TypeDef t_win = {.name = "HyprlandWindow", .module = MOD, .size = sizeof(QObj), .nslots = X_NSLOTS,
	PROPS(win_props), .fl = TF_UNCREATABLE | TF_ATTACHED_ONLY, .attached = &t_win_att};

void reg_hyprland(void) {
	TypeDef* all[] = {&t_sentinel, &t_monitor, &t_workspace, &t_toplevel, &t_event, &t_hyprland, &t_grab, &t_shortcut, &t_win};
	for (int i = 0; i < LEN(all); i++) type_register(all[i]);
	if (reg_i3) reg_i3();
}
