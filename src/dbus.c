// dbus: sd-bus connections on the event loop, asynchronous calls, remote property mirroring, name watches.
#include "dbus.h"
#include "loop.h"

enum {
	MAX_DEPTH = 24,        // nesting accepted by bus_msg_js
	MAX_ELEMS = 1 << 16,   // elements accepted by one bus_msg_js call
	MAX_BYTES = 64 << 20,  // string/blob bytes accepted by one bus_msg_js call
	ELEM_COST = 256,       // what bus_msg_js_within counts for an element
	MAX_PROPS = 1024,      // properties looked at per message
	MAX_BURST = 512        // messages handled before other event sources get a turn
};
#define DBUS "org.freedesktop.DBus"
#define DBUS_PATH "/org/freedesktop/DBus"
#define PROPS_IFACE "org.freedesktop.DBus.Properties"

// ---- Connections ----------------------------------------------------------
typedef struct { sd_bus* b; FdSrc* src; Tmr tm; uint32_t ev; bool tried, up, kicked; } Bus;
static Bus buses[2];

static void names_gone(sd_bus* b);
static void bus_pump(Bus* u);
static void on_fd(void* ud, int fd, uint32_t ev) { bus_pump(ud); }
static void on_timer(void* ud) { bus_pump(ud); }

static void bus_down(Bus* u) {
	if (!u->up) return;
	u->up = false;
	loop_del_fd(u->src);
	u->src = NULL;
	timer_stop(&u->tm);
	warn("lost connection to the D-Bus %s bus", u == &buses[1] ? "system" : "session");
	names_gone(u->b);
}

static void bus_arm(void* ud) {
	Bus* u = ud;
	u->kicked = false;
	if (!u->up) return;
	int ev = sd_bus_get_events(u->b);
	uint64_t due;
	if (ev < 0 || sd_bus_get_timeout(u->b, &due) < 0) {
		// closing: pump again so that pending calls fail, then drop the descriptor
		timer_start(&u->tm, 0, 0, on_timer, u);
		return;
	}
	if ((uint32_t) ev != u->ev) loop_mod_fd(u->src, u->ev = (uint32_t) ev);
	if (due == UINT64_MAX) timer_stop(&u->tm);
	else timer_start(&u->tm, MAX(0.0, (double) due / 1000.0 - now_ms()), 0, on_timer, u);
}

static void bus_pump(Bus* u) {
	int r = 1;
	for (int i = 0; u->up && r > 0 && i < MAX_BURST; i++) r = sd_bus_process(u->b, NULL);
	if (r < 0 && r != -EBUSY) bus_down(u);
	else bus_arm(u);
}

// Requests made outside of bus_pump change the wanted events and timeout.
static void bus_kick(sd_bus* b) {
	for (int i = 0; i < 2; i++) {
		Bus* u = &buses[i];
		if (!b || u->b != b || !u->up || u->kicked) continue;
		u->kicked = true;
		loop_defer(bus_arm, u);
	}
}

static sd_bus* bus_get(int i) {
	Bus* u = &buses[i];
	if (!u->tried) {
		u->tried = true;
		int r = i ? sd_bus_open_system(&u->b) : sd_bus_open_user(&u->b);
		int fd = r < 0 ? r : sd_bus_get_fd(u->b);
		if (fd < 0) {
			warn("cannot connect to the D-Bus %s bus: %s", i ? "system" : "session", strerror(-fd));
			u->b = sd_bus_close_unref(u->b);
			return NULL;
		}
		u->up = true;
		u->ev = EPOLLIN;
		u->src = loop_add_fd(fd, u->ev, on_fd, u);
	}
	if (!u->up) return NULL;
	bus_kick(u->b); // callers may go on to use sd-bus directly
	return u->b;
}
sd_bus* bus_session(void) { return bus_get(0); }
sd_bus* bus_system(void) { return bus_get(1); }

// ---- Message values as JS -------------------------------------------------
typedef struct {
	int depth, elems;
	size_t bytes, each; // each: what an element counts besides its data; strings then count double. 0: only the data counts
	bool over;          // with `each`: did not fit, the rest is skipped
	bool bad;           // a read failed: the message does not advance any more
} Budget;

static bool take_bytes(Budget* q, size_t n) {
	if (n > q->bytes) {
		if (q->each) q->over = true, q->elems = 0;
		return false;
	}
	q->bytes -= n;
	return true;
}
static bool take_str(Budget* q, const char* s) { return take_bytes(q, strlen(s) * (q->each ? 2 : 1)); }
static void skip_value(sd_bus_message* m, Budget* q) {
	if (sd_bus_message_skip(m, NULL) < 0) q->bad = true;
}

static JSValue basic_js(sd_bus_message* m, char t, Budget* q) {
	union { uint8_t y; int b; int16_t n; uint16_t q; int32_t i; uint32_t u; int64_t x; uint64_t t; double d; const char* s; } v = {0};
	if (sd_bus_message_read_basic(m, t, &v) <= 0) {
		q->bad = true;
		return JS_UNDEFINED;
	}
	switch (t) {
	case 'y': return JS_NewInt32(js, v.y);
	case 'b': return JS_NewBool(js, v.b);
	case 'n': return JS_NewInt32(js, v.n);
	case 'q': return JS_NewInt32(js, v.q);
	case 'i': return JS_NewInt32(js, v.i);
	case 'u': return JS_NewUint32(js, v.u);
	case 'x': return JS_NewInt64(js, v.x);
	case 't': return JS_NewFloat64(js, (double) v.t);
	case 'd': return JS_NewFloat64(js, v.d);
	case 's':
	case 'o':
	case 'g': return take_str(q, v.s) ? js_str(v.s) : JS_UNDEFINED;
	default: return JS_UNDEFINED; // 'h': descriptors are not exposed
	}
}

static JSValue any_js(sd_bus_message* m, Budget* q);

static void dict_js(sd_bus_message* m, JSValueConst obj, Budget* q) {
	char t;
	const char* sig;
	while (!q->bad && sd_bus_message_peek_type(m, &t, &sig) > 0) {
		if (q->elems <= 0) { skip_value(m, q); continue; }
		if (sd_bus_message_enter_container(m, 'e', sig) <= 0) { q->bad = true; return; }
		JSValue k = basic_js(m, sig[0], q);
		JSValue v = q->bad ? JS_UNDEFINED : any_js(m, q);
		JSAtom a = JS_ValueToAtom(js, k);
		// define rather than set, so that a "__proto__" key stays plain data
		if (JS_IsUndefined(k) || a == JS_ATOM_NULL) JS_FreeValue(js, v);
		else JS_DefinePropertyValue(js, obj, a, v, JS_PROP_C_W_E);
		JS_FreeAtom(js, a);
		JS_FreeValue(js, k);
		if (sd_bus_message_exit_container(m) < 0) q->bad = true;
	}
}

static JSValue any_js(sd_bus_message* m, Budget* q) {
	char t;
	const char* sig;
	if (sd_bus_message_peek_type(m, &t, &sig) <= 0) {
		q->bad = true;
		return JS_UNDEFINED;
	}
	bool basic = !strchr("avr", t), fits = t == 'v' || take_bytes(q, q->each); // variants are unwrapped
	if (!fits || (!basic && (q->depth <= 0 || q->elems <= 0))) {
		skip_value(m, q);
		return JS_UNDEFINED;
	}
	q->elems--;
	if (basic) return basic_js(m, t, q);
	if (t == 'a' && !strcmp(sig, "y")) {
		const void* p;
		size_t n;
		if (sd_bus_message_read_array(m, 'y', &p, &n) < 0) {
			q->bad = true;
			return JS_UNDEFINED;
		}
		return take_bytes(q, n) ? js_bytes(p, n) : JS_UNDEFINED;
	}
	if (sd_bus_message_enter_container(m, t, sig) <= 0) {
		q->bad = true;
		return JS_UNDEFINED;
	}
	q->depth--;
	JSValue out;
	if (t == 'v') out = any_js(m, q);
	else if (t == 'a' && sig[0] == '{') dict_js(m, out = JS_NewObject(js), q);
	else {
		out = js_array();
		while (!q->bad && sd_bus_message_at_end(m, false) == 0) {
			if (q->elems > 0) js_push(out, any_js(m, q));
			else skip_value(m, q);
		}
	}
	q->depth++;
	if (!q->bad && sd_bus_message_exit_container(m) < 0) q->bad = true;
	return out;
}

JSValue bus_msg_js(sd_bus_message* m) {
	Budget q = {.depth = MAX_DEPTH, .elems = MAX_ELEMS, .bytes = MAX_BYTES};
	return any_js(m, &q);
}

// The same for values that are kept: takes about what they occupy from *left. One that does not fit is skipped whole.
JSValue bus_msg_js_within(sd_bus_message* m, size_t* left) {
	size_t room = MIN(*left, (size_t) MAX_BYTES);
	Budget q = {.depth = MAX_DEPTH, .elems = MAX_ELEMS, .bytes = room, .each = ELEM_COST};
	JSValue v = any_js(m, &q);
	if (q.over || q.bad) {
		JS_FreeValue(js, v);
		return JS_UNDEFINED;
	}
	*left -= room - q.bytes;
	return v;
}

// ---- Calls ----------------------------------------------------------------
typedef struct Call {
	struct Call *next, **link;
	sd_bus_slot* slot;
	BusReplyFn fn;
	void* ud;
	BusObj* obj;  // dropped together with it
	char* what;   // property name for internal calls
	char* err;    // set when sending failed
} Call;
static Call* calls;

static void call_failed(void* ud);
static void call_free(Call* c) {
	if ((*c->link = c->next)) c->next->link = c->link;
	loop_defer_cancel(call_failed, c);
	sd_bus_slot_unref(c->slot);
	free(c->what);
	free(c->err);
	free(c);
}

static void got_prop(BusObj* o, const char* name, sd_bus_message* m, const char* error);

static void call_done(Call* c, sd_bus_message* m, const char* error) {
	BusReplyFn fn = c->fn;
	void* ud = c->ud;
	BusObj* o = c->obj;
	char* what = c->what;
	c->what = NULL;
	call_free(c);
	if (what) got_prop(o, what, m, error);
	else if (fn) fn(ud, m, error);
	else if (error) dbg("dbus: call failed: %s", error);
	free(what);
}

static void call_failed(void* ud) {
	Call* c = ud;
	char* e = c->err;
	c->err = NULL;
	call_done(c, NULL, e);
	free(e);
}

static int on_reply(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	const sd_bus_error* e = sd_bus_message_get_error(m);
	char* msg = e ? xasprintf("%s: %s", e->name, e->message ? e->message : "") : NULL;
	call_done(ud, m, msg);
	free(msg);
	return 0;
}

// `m` may be NULL or incomplete (`r` < 0); the failure is then reported from the event loop.
static Call* call_send(sd_bus* b, sd_bus_message* m, int r, BusReplyFn fn, void* ud, BusObj* obj) {
	Call* c = xcalloc(1, sizeof *c);
	c->fn = fn;
	c->ud = ud;
	c->obj = obj;
	c->link = &calls;
	if ((c->next = calls)) c->next->link = &c->next;
	calls = c;
	if (r >= 0) r = sd_bus_call_async(b, &c->slot, m, on_reply, c, 0);
	if (r < 0) {
		c->err = xasprintf("could not send: %s", strerror(-r));
		loop_defer(call_failed, c);
	}
	sd_bus_message_unref(m);
	bus_kick(b);
	return c;
}

static void vcall(sd_bus* b, const char* dest, const char* path, const char* iface, const char* method, BusReplyFn fn, void* ud, BusObj* obj, const char* sig, va_list ap) {
	sd_bus_message* m = NULL;
	int r = b ? sd_bus_message_new_method_call(b, &m, dest, path, iface, method) : -ENOTCONN;
	if (r >= 0 && sig && *sig) r = sd_bus_message_appendv(m, sig, ap);
	call_send(b, m, r, fn, ud, obj);
}

void bus_call(sd_bus* b, const char* dest, const char* path, const char* iface, const char* method, BusReplyFn fn, void* ud, const char* sig, ...) {
	va_list ap;
	va_start(ap, sig);
	vcall(b, dest, path, iface, method, fn, ud, NULL, sig, ap);
	va_end(ap);
}

void bus_cancel(void* ud) {
	for (Call *c = calls, *n; c; c = n) {
		n = c->next;
		if (c->ud == ud && c->fn) call_free(c);
	}
}

// ---- Name owners ----------------------------------------------------------
// One entry per (bus, name), shared by all watches and mirrored objects of that service.
typedef struct Name {
	struct Name* next;
	sd_bus* b;
	char *name, *owner; // owner NULL: nobody
	bool known;
	int refs, telling;
	sd_bus_slot* match;
	Vec(BusWatch*) w;
} Name;
struct BusWatch { Name* n; void (*fn)(void* ud, const char* owner); void* ud; bool dead; };
static Name* names;

// Failing to install a match is not fatal; without a callback sd-bus would close the connection.
static int match_ready(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	const sd_bus_error* e = sd_bus_message_get_error(m);
	if (e) warn("dbus: could not subscribe: %s", e->message ? e->message : e->name);
	return 0;
}

static void name_unref(Name* n) {
	if (--n->refs) return;
	for (Name** p = &names; *p; p = &(*p)->next)
		if (*p == n) { *p = n->next; break; }
	bus_cancel(n);
	sd_bus_slot_unref(n->match);
	vec_free(&n->w);
	free(n->name);
	free(n->owner);
	free(n);
}

static void watch_tell(void* ud) {
	BusWatch* w = ud;
	w->fn(w->ud, w->n->owner ? w->n->owner : "");
}

static void name_set(Name* n, const char* owner) {
	if (n->known && !strcmp(n->owner ? n->owner : "", owner)) return;
	free(n->owner);
	n->owner = *owner ? xstrdup(owner) : NULL;
	n->known = true;
	n->refs++;
	n->telling++;
	for (int i = 0, e = n->w.n; i < e; i++) {
		BusWatch* w = n->w.d[i];
		if (w->dead) continue;
		loop_defer_cancel(watch_tell, w);
		watch_tell(w);
	}
	if (!--n->telling)
		for (int i = n->w.n; i-- > 0;)
			if (n->w.d[i]->dead) {
				free(n->w.d[i]);
				vec_del(&n->w, i);
				n->refs--;
			}
	name_unref(n);
}

static int on_owner_changed(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	const char *name, *old, *new, *from = sd_bus_message_get_sender(m);
	Name* n = ud;
	if (from && !strcmp(from, DBUS) && sd_bus_message_read(m, "sss", &name, &old, &new) > 0 && !strcmp(name, n->name)) name_set(n, new);
	return 0;
}

static void on_owner(void* ud, sd_bus_message* m, const char* error) {
	const char* owner = "";
	if (error || sd_bus_message_read(m, "s", &owner) <= 0) owner = "";
	name_set(ud, owner);
}

static Name* name_get(sd_bus* b, const char* name) {
	for (Name* n = names; n; n = n->next)
		if (n->b == b && !strcmp(n->name, name)) return n->refs++, n;
	Name* n = xcalloc(1, sizeof *n);
	n->b = b;
	n->name = xstrdup(name);
	n->refs = 1;
	n->next = names;
	names = n;
	if (b && sd_bus_service_name_is_valid(name) > 0) {
		char* s = xasprintf("type='signal',sender='" DBUS "',path='" DBUS_PATH "',interface='" DBUS "',member='NameOwnerChanged',arg0='%s'", name);
		sd_bus_add_match_async(b, &n->match, s, on_owner_changed, match_ready, n);
		free(s);
	}
	bus_call(b, DBUS, DBUS_PATH, DBUS, "GetNameOwner", on_owner, n, "s", name);
	return n;
}

static void names_gone(sd_bus* b) {
	for (Name* n = names; n;) {
		if (n->b != b || (n->known && !n->owner)) { n = n->next; continue; }
		name_set(n, "");
		n = names; // callbacks may have changed the list
	}
}

BusWatch* bus_watch_name(sd_bus* b, const char* name, void (*fn)(void* ud, const char* owner), void* ud) {
	BusWatch* w = xcalloc(1, sizeof *w);
	w->n = name_get(b, name);
	w->fn = fn;
	w->ud = ud;
	vec_push(&w->n->w, w);
	if (w->n->known) loop_defer(watch_tell, w);
	return w;
}

void bus_unwatch(BusWatch* w) {
	if (!w) return;
	loop_defer_cancel(watch_tell, w);
	Name* n = w->n;
	w->dead = true;
	if (n->telling) return; // name_set sweeps
	for (int i = 0; i < n->w.n; i++)
		if (n->w.d[i] == w) { vec_del(&n->w, i); break; }
	free(w);
	name_unref(n);
}

// ---- Mirrored interfaces --------------------------------------------------
struct BusObj {
	sd_bus* b;
	char *dest, *path, *iface;
	Name* name; // NULL when dest is a unique name
	BusPropFn prop;
	void (*ready)(void* ud, bool ok);
	void* ud;
	sd_bus_slot* match;
	int refs;
	bool dead;
};

static void obj_unref_(BusObj* o) {
	if (--o->refs) return;
	free(o->dest);
	free(o->path);
	free(o->iface);
	free(o);
}

// With the message positioned at a variant: hands its content to `prop` and moves past it.
static bool one_prop(BusObj* o, const char* name, sd_bus_message* m) {
	char t;
	const char* sig;
	if (sd_bus_message_peek_type(m, &t, &sig) <= 0 || t != 'v') return false;
	if (sd_bus_message_enter_container(m, 'v', sig) <= 0) return false;
	o->prop(o->ud, name, m);
	// the callback may have read all, some or nothing
	return sd_bus_message_rewind(m, false) >= 0 && sd_bus_message_skip(m, NULL) >= 0 && sd_bus_message_exit_container(m) >= 0;
}

static bool prop_dict(BusObj* o, sd_bus_message* m) {
	if (sd_bus_message_enter_container(m, 'a', "{sv}") <= 0) return false;
	for (int i = 0; sd_bus_message_enter_container(m, 'e', "sv") > 0; i++) {
		const char* k;
		if (sd_bus_message_read_basic(m, 's', &k) <= 0) return false;
		if (i >= MAX_PROPS) sd_bus_message_skip(m, "v");
		else if (!one_prop(o, k, m) || o->dead) return false;
		if (sd_bus_message_exit_container(m) < 0) return false;
	}
	return sd_bus_message_exit_container(m) >= 0;
}

static void got_prop(BusObj* o, const char* name, sd_bus_message* m, const char* error) {
	if (error) dbg("dbus: reading %s of %s%s failed: %s", name, o->dest, o->path, error);
	else one_prop(o, name, m); // last use of o: the callback may free it
}

static void on_get_all(void* ud, sd_bus_message* m, const char* error) {
	BusObj* o = ud;
	o->refs++;
	if (error) warn("dbus: reading the properties of %s%s (%s) failed: %s", o->dest, o->path, o->iface, error);
	else prop_dict(o, m);
	void (*ready)(void*, bool) = o->ready;
	o->ready = NULL;
	if (!o->dead && ready) ready(o->ud, !error);
	obj_unref_(o);
}

static int on_props(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	BusObj* o = ud;
	const char *from = sd_bus_message_get_sender(m), *owner = o->name ? o->name->owner : o->dest, *s;
	// Matches on a well-known sender name accept every peer locally, and several services can share a path.
	if (!from || !owner || strcmp(from, owner)) return 0;
	if (sd_bus_message_read_basic(m, 's', &s) <= 0 || strcmp(s, o->iface)) return 0;
	o->refs++;
	if (prop_dict(o, m) && !o->dead && sd_bus_message_enter_container(m, 'a', "s") > 0)
		for (int i = 0; i < MAX_PROPS && sd_bus_message_read_basic(m, 's', &s) > 0; i++) {
			sd_bus_message* q = NULL;
			int r = sd_bus_message_new_method_call(o->b, &q, o->dest, o->path, PROPS_IFACE, "Get");
			if (r >= 0) r = sd_bus_message_append(q, "ss", o->iface, s);
			call_send(o->b, q, r, NULL, NULL, o)->what = xstrdup(s);
		}
	obj_unref_(o);
	return 0;
}

void busobj_refresh(BusObj* o) {
	sd_bus_message* m = NULL;
	int r = o->b ? sd_bus_message_new_method_call(o->b, &m, o->dest, o->path, PROPS_IFACE, "GetAll") : -ENOTCONN;
	if (r >= 0) r = sd_bus_message_append(m, "s", o->iface);
	call_send(o->b, m, r, on_get_all, o, o);
}

BusObj* busobj_new(sd_bus* b, const char* dest, const char* path, const char* iface, BusPropFn prop, void (*ready)(void* ud, bool ok), void* ud) {
	BusObj* o = xcalloc(1, sizeof *o);
	*o = (BusObj) {.b = b, .dest = xstrdup(dest), .path = xstrdup(path), .iface = xstrdup(iface), .prop = prop, .ready = ready, .ud = ud, .refs = 1};
	// Names end up inside a match rule, so only valid ones may.
	if (b && sd_bus_service_name_is_valid(dest) > 0 && sd_bus_object_path_is_valid(path) > 0 && sd_bus_interface_name_is_valid(iface) > 0) {
		char* s = xasprintf("type='signal',sender='%s',path='%s',interface='" PROPS_IFACE "',member='PropertiesChanged',arg0='%s'", dest, path, iface);
		sd_bus_add_match_async(b, &o->match, s, on_props, match_ready, o);
		free(s);
	}
	// The owner is asked for before GetAll, so any change dropped for want of an owner is in GetAll's reply.
	if (dest[0] != ':') o->name = name_get(b, dest);
	busobj_refresh(o);
	return o;
}

void busobj_free(BusObj* o) {
	if (!o) return;
	o->dead = true;
	for (Call *c = calls, *n; c; c = n) {
		n = c->next;
		if (c->obj == o) call_free(c);
	}
	o->match = sd_bus_slot_unref(o->match);
	if (o->name) name_unref(o->name);
	o->name = NULL;
	obj_unref_(o);
}

static void on_set(void* ud, sd_bus_message* m, const char* error) {
	BusObj* o = ud;
	if (error) warn("dbus: writing a property of %s%s (%s) failed: %s", o->dest, o->path, o->iface, error);
}

void busobj_set(BusObj* o, const char* prop, const char* sig, ...) {
	sd_bus_message* m = NULL;
	int r = o->b ? sd_bus_message_new_method_call(o->b, &m, o->dest, o->path, PROPS_IFACE, "Set") : -ENOTCONN;
	if (r >= 0) r = sd_bus_message_append(m, "ss", o->iface, prop);
	if (r >= 0) r = sd_bus_message_open_container(m, 'v', sig);
	va_list ap;
	va_start(ap, sig);
	if (r >= 0) r = sd_bus_message_appendv(m, sig, ap);
	va_end(ap);
	if (r >= 0) r = sd_bus_message_close_container(m);
	call_send(o->b, m, r, on_set, o, o);
}

void busobj_call(BusObj* o, const char* method, BusReplyFn fn, void* ud, const char* sig, ...) {
	va_list ap;
	va_start(ap, sig);
	vcall(o->b, o->dest, o->path, o->iface, method, fn, ud, o, sig, ap);
	va_end(ap);
}
