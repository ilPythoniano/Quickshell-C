// qs_notifications: org.freedesktop.Notifications server (Quickshell.Services.Notifications).
#include "dbus.h"
#include "image.h"
#include "loop.h"
#include "modules.h"
#include "shared.h"
#include <strings.h>

#ifndef QS_VERSION
#define QS_VERSION "0.3.2"
#endif
#define NAME "org.freedesktop.Notifications"
#define PATH "/org/freedesktop/Notifications"
#define MODULE "Quickshell.Services.Notifications"
enum {
	MAX_TEXT = 64 << 10,        // bytes per string
	MAX_LIVE = 8192,            // tracked notifications
	MAX_ACTIONS = 64,
	MAX_HINTS = 256,
	MAX_KEY = 1024,             // bytes per hint name or action identifier
	MAX_SRC = 16384,            // image pixels per side as received
	MAX_SIDE = 1024,            // and as kept
	MAX_HELD = 256 << 20,       // bytes of all notifications together: texts, actions, hints, decoded images
	MIN_ROOM = 4 << 10,         // what a notification may take even when that is spent
	URGENCY_ROOM = 512,         // and its urgency besides
	ELEM_COST = 256             // counted for an action or hint, besides its data
};
extern JSValue bus_msg_js_within(sd_bus_message* m, size_t* left); // dbus.c

enum { R_NONE, R_EXPIRED, R_DISMISSED, R_REQUESTED };
static const EnumDef urgency_enums[] = {{"Low", 0}, {"Normal", 1}, {"Critical", 2}};
static const EnumDef reason_enums[] = {{"Expired", R_EXPIRED}, {"Dismissed", R_DISMISSED}, {"CloseRequested", R_REQUESTED}};

static const char* enum_name(const EnumDef* e, int n, int v, const char* bad) {
	for (int i = 0; i < n; i++)
		if (e[i].v == v) return e[i].name;
	return bad;
}
static JSValue m_urgency_str(QObj* o, int argc, JSValueConst* argv) {
	return js_str(enum_name(urgency_enums, LEN(urgency_enums), argc ? js_int(argv[0]) : -1, "Invalid notification urgency"));
}
static JSValue m_reason_str(QObj* o, int argc, JSValueConst* argv) {
	return js_str(enum_name(reason_enums, LEN(reason_enums), argc ? js_int(argv[0]) : -1, "Invalid notification close reason"));
}
static const MethodDef urgency_methods[] = {{"toString", m_urgency_str, 1}};
static const MethodDef reason_methods[] = {{"toString", m_reason_str, 1}};
static TypeDef t_urgency = {
	.name = "NotificationUrgency", .module = MODULE, .fl = TF_SINGLETON | TF_UNCREATABLE, .size = sizeof(QObj),
	ENUMS(urgency_enums), METHODS(urgency_methods)
};
static TypeDef t_reason = {
	.name = "NotificationCloseReason", .module = MODULE, .fl = TF_SINGLETON | TF_UNCREATABLE, .size = sizeof(QObj),
	ENUMS(reason_enums), METHODS(reason_methods)
};

// ---- Server state ---------------------------------------------------------
enum { C_PERSIST, C_BODY, C_MARKUP, C_LINKS, C_IMAGES, C_ACTIONS, C_ICONS, C_IMAGE, C_REPLY, C_N };
typedef struct {
	QObj o; // owns the notifications; a hidden singleton, so that it outlives the QML objects
	QObj* model;
	uint32_t next_id;
	bool sup[C_N];
	Vec(char*) extra;
	sd_bus_slot *vtable, *req;
	BusWatch* watch;
} Server;
static Server* srv;
static Vec(QObj*) fronts; // running NotificationServer objects
static size_t held; // see MAX_HELD

typedef struct {
	QObj o;
	uint32_t id;
	int reason;    // R_NONE while tracked
	bool listed;   // in the model
	bool closing, retained;
	char* url;     // registered image
	size_t bytes;  // its part of `held`
} Notif;

enum {
	N_ID, N_TRACKED, N_LASTGEN, N_TIMEOUT, N_APP, N_ICON, N_SUMMARY, N_BODY, N_URGENCY, N_ACTIONS, N_ACTICONS, N_RESIDENT, N_TRANSIENT,
	N_DESKTOP, N_IMAGE, N_HASREPLY, N_PLACEHOLDER, N_HINTS, N_NSLOTS
};
enum { A_ID, A_TEXT, A_NSLOTS };

static uint32_t held_id; // being offered: its client must get the reply before the signal
static int held_reason;
static void send_closed(uint32_t id, int reason) {
	if (id == held_id && id) {
		held_reason = reason;
		return;
	}
	sd_bus* b = bus_session();
	if (b) sd_bus_emit_signal(b, PATH, NAME, "NotificationClosed", "uu", id, (uint32_t) reason);
}
static void send_text(const char* member, uint32_t id, const char* text) {
	sd_bus* b = bus_session();
	int r = b ? sd_bus_emit_signal(b, PATH, NAME, member, "us", id, text) : 0;
	if (r < 0) warn("notifications: sending %s failed: %s", member, strerror(-r));
}

// ---- Text -----------------------------------------------------------------
static char* bounded(const char* t, size_t max) { // cut between characters
	size_t n = strnlen(t, MIN(max, (size_t) MAX_TEXT));
	while (n && t[n] && ((unsigned char) t[n] & 0xC0) == 0x80) n--;
	return xstrndup(t, n);
}
// Strings from JS may hold lone surrogates and noncharacters, which sd-bus refuses to send.
static char* js_text(JSValueConst v) {
	char* s = js_cstr(v);
	Buf b = {0};
	buf_puts(&b, "");
	for (const char *p = s, *e = s + strlen(s); p < e;) {
		uint32_t c = utf8_next(&p, e);
		if ((c >= 0xD800 && c < 0xE000) || (c >= 0xFDD0 && c < 0xFDF0) || (c & 0xFFFE) == 0xFFFE || c > 0x10FFFF) c = 0xFFFD;
		char t[8];
		buf_add(&b, t, (size_t) utf8_put(t, c));
	}
	free(s);
	return b.d ? b.d : xstrdup("");
}

// ---- Incoming notifications -----------------------------------------------
typedef struct { char *id, *text; } Act;
typedef struct {
	char *app, *icon, *summary, *body;
	uint32_t replaces;
	int32_t timeout;
	Vec(Act) acts;
	bool odd;      // actions do not come in pairs
	JSValue hints; // without the image data
	Tex* img;
	size_t room;   // what it may still take
	size_t cost;   // of hints and img
} Msg;
static size_t tex_cost(const Tex* t) { return (size_t) t->w * (size_t) t->h * 4; }
static char* take_text(const char* t, size_t* left) {
	char* s = bounded(t, *left);
	*left -= strlen(s);
	return s;
}

static void msg_free(Msg* q) {
	free(q->app);
	free(q->icon);
	free(q->summary);
	free(q->body);
	for (int i = 0; i < q->acts.n; i++) free(q->acts.d[i].id), free(q->acts.d[i].text);
	vec_free(&q->acts);
	JS_FreeValue(js, q->hints);
	if (q->img) tex_unref(q->img);
}

static int read_actions(sd_bus_message* m, Msg* q, size_t* left) {
	const char *id, *text;
	int r = sd_bus_message_enter_container(m, 'a', "s");
	if (r < 0) return r;
	bool many = false;
	while ((r = sd_bus_message_read_basic(m, 's', &id)) > 0) {
		if ((r = sd_bus_message_read_basic(m, 's', &text)) < 0) return r;
		if (!r) {
			q->odd = true;
			break;
		}
		size_t cost = ELEM_COST + strlen(id) + strnlen(text, MAX_TEXT);
		if (q->acts.n >= MAX_ACTIONS || strlen(id) > MAX_KEY || cost > *left) {
			many = true;
			continue;
		}
		*left -= cost;
		Act a = {xstrdup(id), bounded(text, MAX_TEXT)};
		vec_push(&q->acts, a);
	}
	if (many) warn("notifications: %.64s sent too many or too long actions, some were dropped", q->app);
	return r < 0 ? r : sd_bus_message_exit_container(m);
}

// (width, height, rowstride, has alpha, bits per sample, channels, data). NULL when malformed, *err < 0 when unreadable.
static Tex* read_image(sd_bus_message* m, const char* app, int* error) {
	char t;
	const char* sig;
	const void* p;
	size_t n;
	int w, h, stride, alpha, bits, ch, r;
	if ((r = sd_bus_message_peek_type(m, &t, &sig)) < 0) goto fail;
	if (t != 'v' || strcmp(sig, "(iiibiiay)")) {
		warn("notifications: %.64s sent image data of the wrong type", app);
		if ((r = sd_bus_message_skip(m, NULL)) < 0) goto fail;
		return NULL;
	}
	if ((r = sd_bus_message_enter_container(m, 'v', sig)) < 0 || (r = sd_bus_message_enter_container(m, 'r', "iiibiiay")) < 0) goto fail;
	if ((r = sd_bus_message_read(m, "iiibii", &w, &h, &stride, &alpha, &bits, &ch)) < 0 || (r = sd_bus_message_read_array(m, 'y', &p, &n)) < 0) goto fail;
	if ((r = sd_bus_message_exit_container(m)) < 0 || (r = sd_bus_message_exit_container(m)) < 0) goto fail;
	bool ok = bits == 8 && ch == (alpha ? 4 : 3) && w > 0 && h > 0 && w <= MAX_SRC && h <= MAX_SRC && stride >= w * ch;
	if (ok) { // rows may be padded, the last one need not be
		uint64_t full = (uint64_t) stride * (uint64_t) h;
		ok = n == full || n == full - (uint64_t) (stride - w * ch);
	}
	if (!ok) {
		warn("notifications: %.64s sent a malformed image (%dx%d, rowstride %d, %d bits, %d channels, %zu bytes)", app, w, h, stride, bits, ch, n);
		return NULL;
	}
	uint8_t *rgba = xmalloc((size_t) w * (size_t) h * 4), *d = rgba;
	for (int y = 0; y < h; y++) {
		const uint8_t* s = (const uint8_t*) p + (size_t) y * (size_t) stride;
		for (int x = 0; x < w; x++, s += ch, d += 4) {
			memcpy(d, s, 3);
			d[3] = alpha ? s[3] : 255;
		}
	}
	Tex* out = tex_from_rgba(rgba, w, h, w * 4, true);
	free(rgba);
	int big = MAX(w, h);
	if (out && big > MAX_SIDE) {
		Tex* small = tex_scaled(out, MAX(1, (int) ((int64_t) w * MAX_SIDE / big)), MAX(1, (int) ((int64_t) h * MAX_SIDE / big)));
		tex_unref(out);
		out = small;
	}
	return out;
fail:
	*error = r;
	return NULL;
}

static JSValue read_hint(sd_bus_message* m, size_t* left) { // undefined when it does not fit
	char t;
	const char *sig, *s;
	if (sd_bus_message_peek_type(m, &t, &sig) <= 0) return JS_UNDEFINED;
	if (strcmp(sig, "s")) return bus_msg_js_within(m, left);
	if (sd_bus_message_enter_container(m, 'v', "s") <= 0 || sd_bus_message_read_basic(m, 's', &s) <= 0) return JS_UNDEFINED;
	char* c = bounded(s, MAX_TEXT);
	size_t cost = ELEM_COST + 2 * strlen(c);
	JSValue v = JS_UNDEFINED;
	if (cost <= *left) v = js_str(c), *left -= cost;
	free(c);
	sd_bus_message_exit_container(m);
	return v;
}

static int read_hints(sd_bus_message* m, Msg* q) {
	static const char* const image_keys[] = {"image-data", "image_data", "icon_data"}; // best first
	int best = LEN(image_keys), n = 0, r = sd_bus_message_enter_container(m, 'a', "{sv}");
	if (r < 0) return r;
	bool lost = false;
	while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
		const char* k;
		if ((r = sd_bus_message_read_basic(m, 's', &k)) < 0) return r;
		int im = 0;
		while (im < LEN(image_keys) && strcmp(k, image_keys[im])) im++;
		if (im < best) {
			best = im;
			if (q->img) tex_unref(q->img);
			r = 0;
			q->img = read_image(m, q->app, &r);
		} else if (im < LEN(image_keys) || ++n > MAX_HINTS || strlen(k) > MAX_KEY) r = sd_bus_message_skip(m, "v");
		else {
			size_t own = URGENCY_ROOM, *left = strcmp(k, "urgency") ? &q->room : &own, key = MIN(2 * strlen(k), *left), rest = *left - key;
			JSValue v = read_hint(m, &rest);
			if (JS_IsUndefined(v)) lost = true;
			else {
				q->cost += *left - rest;
				*left = rest;
				// define rather than set: "__proto__" must stay plain data
				JS_DefinePropertyValueStr(js, q->hints, k, v, JS_PROP_C_W_E);
			}
		}
		if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0) return r;
	}
	if (lost) warn("notifications: %.64s sent hints that are too large or of an unknown type, they were dropped", q->app);
	if (q->img && tex_cost(q->img) > q->room) {
		warn("notifications: too much is in use, dropping an image from %.64s", q->app);
		tex_unref(q->img);
		q->img = NULL;
	}
	if (q->img) q->cost += tex_cost(q->img);
	return r < 0 ? r : sd_bus_message_exit_container(m);
}

static Notif* note_find(uint32_t id);
static int msg_read(sd_bus_message* m, Msg* q) {
	const char *app, *icon, *summary, *body;
	int r = sd_bus_message_read(m, "susss", &app, &q->replaces, &icon, &summary, &body);
	if (r < 0) return r;
	const Notif* old = q->replaces ? note_find(q->replaces) : NULL;
	size_t others = held - (old ? old->bytes : 0);
	q->room = MAX(others < MAX_HELD ? MAX_HELD - others : 0, (size_t) MIN_ROOM);
	size_t left = q->room / 2, texts = left; // the rest is for the hints
	q->summary = take_text(summary, &left);
	q->app = take_text(app, &left);
	q->icon = take_text(icon, &left);
	q->body = take_text(body, &left);
	if ((r = read_actions(m, q, &left)) < 0) return r;
	q->room -= texts - left;
	if ((r = read_hints(m, q)) < 0) return r;
	return sd_bus_message_read_basic(m, 'i', &q->timeout);
}

// Hints of an unexpected type convert like QVariant does.
static bool hint_bool(JSValueConst hints, const char* k) {
	JSValue v = js_prop(hints, k);
	bool r = false;
	if (JS_IsBool(v) || JS_IsNumber(v)) r = JS_ToBool(js, v) > 0;
	else if (JS_IsString(v)) {
		char* s = js_cstr(v);
		r = *s && strcmp(s, "0") && strcasecmp(s, "false");
		free(s);
	}
	JS_FreeValue(js, v);
	return r;
}
static char* hint_str(JSValueConst hints, const char* k) { // NULL when absent
	JSValue v = js_prop(hints, k);
	char* s = JS_IsUndefined(v) ? NULL : JS_IsString(v) || JS_IsNumber(v) || JS_IsBool(v) ? js_cstr(v) : xstrdup("");
	JS_FreeValue(js, v);
	return s;
}
static int hint_urgency(JSValueConst hints) {
	JSValue v = js_prop(hints, "urgency");
	int u = 1;
	if (JS_IsNumber(v)) {
		double d = js_num(v);
		if (d >= 0 && d <= 255) u = (int) d;
	} else if (JS_IsString(v)) {
		char* s = js_cstr(v);
		for (int i = 0; i < LEN(urgency_enums); i++)
			if (!strcmp(s, urgency_enums[i].name)) u = urgency_enums[i].v;
		free(s);
	}
	JS_FreeValue(js, v);
	return u;
}

// ---- Actions --------------------------------------------------------------
static void note_close(Notif* n, int reason);

static JSValue m_invoke(QObj* o, int argc, JSValueConst* argv) {
	Notif* n = (Notif*) o->parent;
	if (!n) return JS_UNDEFINED;
	if (n->retained) {
		err("Cannot invoke an action of a destroyed notification");
		return JS_UNDEFINED;
	}
	send_text("ActionInvoked", n->id, str_c(o->v[A_ID].s));
	if (!n->o.v[N_RESIDENT].b) note_close(n, R_DISMISSED); // may free the action
	return JS_UNDEFINED;
}
static const PropDef action_props[] = {{A_ID, "identifier", T_STR, PF_RO}, {A_TEXT, "text", T_STR, PF_RO}};
static const MethodDef action_methods[] = {{"invoke", m_invoke, 0}};
static TypeDef t_action = {
	.name = "NotificationAction", .module = MODULE, .fl = TF_UNCREATABLE, .size = sizeof(QObj), .nslots = A_NSLOTS,
	PROPS(action_props), METHODS(action_methods)
};

// ---- Notification ---------------------------------------------------------
static Notif* note_find(uint32_t id) {
	for (int i = 0; i < model_count(srv->model); i++) {
		Notif* n = (Notif*) model_at(srv->model, i);
		if (n->id == id) return n;
	}
	return NULL;
}
static void note_unlist(Notif* n) {
	n->listed = false;
	model_remove(srv->model, &n->o);
}
static void note_list(Notif* n) {
	n->listed = true;
	model_insert(srv->model, -1, &n->o);
	if (!n->listed) model_remove(srv->model, &n->o); // closed by a handler of the insertion
}
static void set_reason(Notif* n, int reason) {
	n->reason = reason;
	if (n->o.v[N_TRACKED].b == !reason) return;
	slot_store(&n->o, N_TRACKED, v_bool(!reason));
	slot_notify(&n->o, N_TRACKED);
}

// `n` may be gone afterwards.
static void note_close(Notif* n, int reason) {
	if (n->retained) {
		err("Cannot close a destroyed notification");
		return;
	}
	if (n->closing) return;
	obj_ref(&n->o);
	n->closing = reason && n->listed;
	set_reason(n, reason);
	if (n->closing && obj_alive(&n->o)) {
		JSValue r = JS_NewInt32(js, reason);
		emit_name(&n->o, "closed", 1, (JSValueConst*) &r);
		if (n->listed) {
			note_unlist(n);
			send_closed(n->id, reason);
		}
		n->retained = true;
		if (obj_alive(&n->o)) retain_destroy(&n->o);
	}
	obj_unref(&n->o);
}

// Stores everything before signalling anything, so that no handler sees a half-updated notification.
typedef struct { QObj* o; uint32_t dirty; } Upd;
static void put(Upd* u, int slot, Val v) {
	if (v.t != T_LIST && val_eq(&u->o->v[slot], &v)) {
		if (v.t != T_OBJ) val_free(&v); // objects are borrowed
		return;
	}
	slot_store(u->o, slot, v);
	u->dirty |= 1u << slot;
}

static void put_actions(Upd* u, Msg* q) {
	QObj* o = u->o;
	const ObjList* old = o->v[N_ACTIONS].l;
	int had = old ? old->n : 0;
	bool changed = false, reply = false;
	ObjList* l = xcalloc(1, sizeof *l);
	Vec(QObj*) gone = {0};
	Vec(QObj*) renamed = {0};
	for (int i = 0; i < q->acts.n; i++) {
		const Act* a = &q->acts.d[i];
		if (srv->sup[C_REPLY] && !strcmp(a->id, "inline-reply")) {
			if (reply) warn("notifications: %.64s sent duplicate inline-reply actions", q->app);
			else put(u, N_PLACEHOLDER, v_str(str_new(a->text)));
			reply = true;
			continue;
		}
		QObj* k = l->n < had ? old->d[l->n] : NULL;
		if (k && obj_alive(k) && !strcmp(str_c(k->v[A_ID].s), a->id)) {
			if (strcmp(str_c(k->v[A_TEXT].s), a->text)) {
				slot_store(k, A_TEXT, v_str(str_new(a->text)));
				vec_push(&renamed, obj_ref(k));
			}
		} else {
			if (k) vec_push(&gone, k);
			k = obj_new(&t_action, o);
			slot_store(k, A_ID, v_str(str_new(a->id)));
			slot_store(k, A_TEXT, v_str(str_new(a->text)));
			changed = true;
		}
		vec_push(l, obj_ref(k));
	}
	for (int i = l->n; i < had; i++, changed = true) vec_push(&gone, old->d[i]);
	put(u, N_HASREPLY, v_bool(reply));
	// delegates still refer to the old actions until they have seen the change
	for (int i = 0; i < gone.n; i++) obj_delete_later(gone.d[i]);
	vec_free(&gone);
	Val v = {.l = l, .t = T_LIST};
	if (changed) put(u, N_ACTIONS, v);
	else val_free(&v);
	for (int i = 0; i < renamed.n; i++) {
		if (obj_alive(renamed.d[i])) slot_notify(renamed.d[i], A_TEXT);
		obj_unref(renamed.d[i]);
	}
	vec_free(&renamed);
}

// Counted from the slots: a message may leave the old actions or placeholder in place.
static size_t text_cost(const Notif* n) {
	static const int texts[] = {N_APP, N_ICON, N_SUMMARY, N_BODY, N_DESKTOP, N_IMAGE, N_PLACEHOLDER};
	const Val* v = n->o.v;
	const ObjList* l = v[N_ACTIONS].l;
	size_t sum = 0;
	for (int i = 0; i < LEN(texts); i++) sum += strlen(str_c(v[texts[i]].s));
	for (int i = 0; l && i < l->n; i++) {
		sum += ELEM_COST;
		if (obj_alive(l->d[i])) sum += strlen(str_c(l->d[i]->v[A_ID].s)) + strlen(str_c(l->d[i]->v[A_TEXT].s));
	}
	return sum;
}

// `n` may be gone afterwards.
static void note_update(Notif* n, Msg* q) {
	Upd u = {obj_ref(&n->o)};
	char *desktop = hint_str(q->hints, "desktop-entry"), *icon = NULL, *path = NULL, *old_url = n->url;
	size_t old_bytes = n->bytes;
	put(&u, N_TIMEOUT, v_real(q->timeout));
	put(&u, N_APP, v_str(str_new(q->app)));
	put(&u, N_SUMMARY, v_str(str_new(q->summary)));
	put(&u, N_BODY, v_str(str_new(q->body)));
	put(&u, N_ACTICONS, v_bool(hint_bool(q->hints, "action-icons")));
	put(&u, N_RESIDENT, v_bool(hint_bool(q->hints, "resident")));
	put(&u, N_TRANSIENT, v_bool(hint_bool(q->hints, "transient")));
	put(&u, N_DESKTOP, v_str(str_new(desktop ? desktop : "")));
	put(&u, N_URGENCY, v_int(hint_urgency(q->hints)));
	if (!*q->icon && desktop && *desktop) icon = desktop_icon(desktop);
	put(&u, N_ICON, v_str(str_new(icon ? icon : q->icon)));

	held += n->bytes = q->cost; // the old part is given back at the end
	n->url = q->img ? img_register("qsimage", q->img) : NULL;
	if (!n->url) {
		path = hint_str(q->hints, "image-path");
		if (!path) path = hint_str(q->hints, "image_path");
		if (path && !starts_with(path, "file:")) {
			char* p = xasprintf("image://icon/%s", path);
			free(path);
			path = p;
		}
	}
	put(&u, N_IMAGE, v_str(str_new(n->url ? n->url : path ? path : "")));
	put(&u, N_HINTS, v_js(JS_DupValue(js, q->hints)));
	if (q->odd) warn("notifications: %.64s sent an action list of odd length", q->app);
	else put_actions(&u, q);
	if (obj_alive(&n->o)) {
		size_t c = text_cost(n);
		held += c, n->bytes += c;
	}

	for (int i = 0; i < N_NSLOTS && obj_alive(&n->o); i++)
		if (u.dirty & 1u << i) slot_notify(&n->o, i);
	obj_unref(&n->o);
	if (old_url) img_unregister(old_url);
	held -= old_bytes;
	free(old_url);
	free(desktop);
	free(icon);
	free(path);
}

static void note_init(QObj* o) { ((Notif*) o)->reason = R_DISMISSED; }
static void note_destroy(QObj* o) {
	Notif* n = (Notif*) o;
	if (n->listed && srv && !(srv->o.fl & OF_DESTROYING)) { // destroyed directly, e.g. by destroy() in QML
		note_unlist(n);
		send_closed(n->id, R_DISMISSED);
	}
	n->listed = false;
	if (n->url) img_unregister(n->url);
	free(n->url);
	n->url = NULL;
	held -= n->bytes;
	n->bytes = 0;
}

static JSValue get_id(QObj* o, int slot) { return JS_NewUint32(js, ((Notif*) o)->id); }
static bool set_tracked(QObj* o, int slot, const Val* v) {
	note_close((Notif*) o, v->b ? R_NONE : R_DISMISSED);
	return true;
}
static JSValue m_expire(QObj* o, int argc, JSValueConst* argv) {
	note_close((Notif*) o, R_EXPIRED);
	return JS_UNDEFINED;
}
static JSValue m_dismiss(QObj* o, int argc, JSValueConst* argv) {
	note_close((Notif*) o, R_DISMISSED);
	return JS_UNDEFINED;
}
static JSValue m_reply(QObj* o, int argc, JSValueConst* argv) {
	Notif* n = (Notif*) o;
	if (!srv->sup[C_REPLY]) err("Inline reply support disabled on server");
	else if (!o->v[N_HASREPLY].b) err("Cannot send reply to notification without inline-reply action");
	else if (n->retained) err("Cannot send reply to a destroyed notification");
	else {
		char* t = js_text(ARG(0));
		send_text("NotificationReplied", n->id, t);
		free(t);
		if (!o->v[N_RESIDENT].b) note_close(n, R_DISMISSED);
	}
	return JS_UNDEFINED;
}

static const PropDef note_props[] = {
	{N_ID, "id", T_INT, PF_RO, .js_get = get_id}, // unsigned
	{N_TRACKED, "tracked", T_BOOL, .set = set_tracked},
	{N_LASTGEN, "lastGeneration", T_BOOL, PF_RO},
	{N_TIMEOUT, "expireTimeout", T_REAL, PF_RO},
	{N_APP, "appName", T_STR, PF_RO},
	{N_ICON, "appIcon", T_STR, PF_RO},
	{N_SUMMARY, "summary", T_STR, PF_RO},
	{N_BODY, "body", T_STR, PF_RO},
	{N_URGENCY, "urgency", T_INT, PF_RO, .def = 1},
	{N_ACTIONS, "actions", T_LIST, PF_RO},
	{N_ACTICONS, "hasActionIcons", T_BOOL, PF_RO},
	{N_RESIDENT, "resident", T_BOOL, PF_RO},
	{N_TRANSIENT, "transient", T_BOOL, PF_RO},
	{N_DESKTOP, "desktopEntry", T_STR, PF_RO},
	{N_IMAGE, "image", T_STR, PF_RO},
	{N_HASREPLY, "hasInlineReply", T_BOOL, PF_RO},
	{N_PLACEHOLDER, "inlineReplyPlaceholder", T_STR, PF_RO},
	{N_HINTS, "hints", T_VAR, PF_RO},
};
static const SigDef note_sigs[] = {{"closed", "reason"}};
static const MethodDef note_methods[] = {{"expire", m_expire, 0}, {"dismiss", m_dismiss, 0}, {"sendInlineReply", m_reply, 1}};
static TypeDef t_note = {
	.name = "Notification", .module = MODULE, .fl = TF_UNCREATABLE, .size = sizeof(Notif), .nslots = N_NSLOTS,
	PROPS(note_props), SIGS(note_sigs), METHODS(note_methods), .init = note_init, .destroy = note_destroy
};

// ---- Server ---------------------------------------------------------------
// Shows an unlisted notification to the running servers and lists it if one of them tracks it. Otherwise
// destroys it and returns the reason; the caller tells the client.
static int note_offer(Notif* n) {
	Vec(QObj*) to = {0};
	obj_ref(&n->o);
	for (int i = 0; i < fronts.n; i++) vec_push(&to, obj_ref(fronts.d[i]));
	for (int i = 0; i < to.n; i++) {
		JSValue a = obj_js(&n->o);
		if (obj_alive(to.d[i])) emit_name(to.d[i], "notification", 1, (JSValueConst*) &a);
		JS_FreeValue(js, a);
		obj_unref(to.d[i]);
	}
	vec_free(&to);
	int reason = n->reason;
	if (!obj_alive(&n->o)) reason = reason ? reason : R_DISMISSED; // destroy() in a handler
	else if (reason) obj_destroy(&n->o);
	else note_list(n);
	obj_unref(&n->o);
	return reason;
}

static int on_notify(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	Msg q = {.hints = JS_NewObject(js)};
	int r = msg_read(m, &q), reason = R_NONE;
	if (r < 0) {
		msg_free(&q);
		return r;
	}
	Notif* n = q.replaces ? note_find(q.replaces) : NULL;
	uint32_t id = n ? n->id : 0;
	if (n) note_update(n, &q);
	else if (model_count(srv->model) >= MAX_LIVE) {
		msg_free(&q);
		return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_LIMITS_EXCEEDED, "too many open notifications");
	} else {
		do id = srv->next_id++;
		while (!id || note_find(id));
		n = (Notif*) obj_new(&t_note, &srv->o);
		n->id = id;
		held_id = id;
		held_reason = R_NONE;
		note_update(n, &q);
		reason = note_offer(n);
		if (!reason) reason = held_reason; // listed, but closed again by a handler of that
		held_id = 0;
	}
	msg_free(&q);
	r = sd_bus_reply_method_return(m, "u", id);
	if (reason) send_closed(id, reason); // after the reply: only now does the client know the id
	return r;
}

static int on_close(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	uint32_t id;
	int r = sd_bus_message_read(m, "u", &id);
	if (r < 0) return r;
	Notif* n = note_find(id);
	if (n) note_close(n, R_REQUESTED);
	return sd_bus_reply_method_return(m, NULL);
}

static int on_capabilities(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	static const struct { const char* name; int needs; } caps[C_N] = {
		{"persistence", -1}, {"body", -1}, {"body-markup", C_BODY}, {"body-hyperlinks", C_BODY}, {"body-images", C_BODY},
		{"actions", -1}, {"action-icons", C_ACTIONS}, {"icon-static", -1}, {"inline-reply", -1}
	};
	sd_bus_message* a = NULL;
	int r = sd_bus_message_new_method_return(m, &a);
	if (r >= 0) r = sd_bus_message_open_container(a, 'a', "s");
	for (int i = 0; r >= 0 && i < C_N; i++)
		if (srv->sup[i] && (caps[i].needs < 0 || srv->sup[caps[i].needs])) r = sd_bus_message_append(a, "s", caps[i].name);
	for (int i = 0; r >= 0 && i < srv->extra.n; i++) r = sd_bus_message_append(a, "s", srv->extra.d[i]);
	if (r >= 0) r = sd_bus_message_close_container(a);
	if (r >= 0) r = sd_bus_send(NULL, a, NULL);
	sd_bus_message_unref(a);
	return r < 0 ? r : 1;
}
static int on_information(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	return sd_bus_reply_method_return(m, "ssss", "quickshell", "quickshell", QS_VERSION, "1.2");
}

static const sd_bus_vtable vtable[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_METHOD("Notify", "susssasa{sv}i", "u", on_notify, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("CloseNotification", "u", "", on_close, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("GetCapabilities", "", "as", on_capabilities, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("GetServerInformation", "", "ssss", on_information, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_SIGNAL("NotificationClosed", "uu", 0),
	SD_BUS_SIGNAL("ActionInvoked", "us", 0),
	SD_BUS_SIGNAL("NotificationReplied", "us", 0),
	SD_BUS_VTABLE_END
};

static int on_name(sd_bus_message* m, void* ud, sd_bus_error* ret) {
	uint32_t r = 0;
	const sd_bus_error* e = sd_bus_message_get_error(m);
	if (e) warn("notifications: could not register " NAME ": %s", e->message ? e->message : e->name);
	else if (sd_bus_message_read(m, "u", &r) > 0 && (r == 1 || r == 4)) dbg("notifications: server registered");
	return 0; // lost races are reported by on_owner
}
// Runs once at start and whenever the owner changes: a free name is taken.
static void on_owner(void* ud, const char* owner) {
	sd_bus* b = bus_session();
	const char* self;
	if (!b) return;
	if (!*owner) {
		sd_bus_slot_unref(srv->req);
		srv->req = NULL;
		int r = sd_bus_request_name_async(b, &srv->req, NAME, 0, on_name, NULL);
		if (r < 0) warn("notifications: could not request " NAME ": %s", strerror(-r));
	} else if (sd_bus_get_unique_name(b, &self) >= 0 && strcmp(self, owner))
		warn("notifications: another server is registered at " NAME "; this one takes over when it goes away");
}

static void server_init(QObj* o) {
	srv = (Server*) o;
	srv->next_id = 1;
	srv->sup[C_BODY] = true;
	srv->model = model_new(o); // the first child, so it is destroyed after the notifications
	sd_bus* b = bus_session();
	if (!b) {
		warn("notifications: no session bus, the notification server will not work");
		return;
	}
	int r = sd_bus_add_object_vtable(b, &srv->vtable, PATH, NAME, vtable, NULL);
	if (r < 0) {
		warn("notifications: could not register the server object: %s", strerror(-r));
		return;
	}
	srv->watch = bus_watch_name(b, NAME, on_owner, NULL);
}
static void extra_clear(Server* s) {
	for (int i = 0; i < s->extra.n; i++) free(s->extra.d[i]);
	vec_free(&s->extra);
}
static void server_destroy(QObj* o) {
	bus_unwatch(srv->watch);
	sd_bus_slot_unref(srv->req);
	sd_bus_slot_unref(srv->vtable);
	extra_clear(srv);
	srv = NULL;
}
static TypeDef t_server = {.name = "NotificationServerImpl", .fl = TF_SINGLETON | TF_UNCREATABLE, .size = sizeof(Server), .init = server_init, .destroy = server_destroy};

// ---- NotificationServer ---------------------------------------------------
enum { S_KEEP, S_SUPPORT, S_TRACKED = S_SUPPORT + C_N, S_EXTRA, S_NSLOTS };
typedef struct {
	QObj o;
	bool live;
	char start; // its address identifies the deferred start
} Front;

static void sync_support(QObj* o) {
	for (int i = 0; i < C_N; i++) srv->sup[i] = o->v[S_SUPPORT + i].b;
	extra_clear(srv);
	JSValueConst l = val_js(&o->v[S_EXTRA]);
	for (int i = 0, n = JS_IsArray(l) ? MIN(js_len(l), MAX_HINTS) : 0; i < n; i++) {
		JSValue v = js_at(l, i);
		vec_push(&srv->extra, js_text(v));
		JS_FreeValue(js, v);
	}
}
static void support_changed(QObj* o, int slot) {
	if (((Front*) o)->live) sync_support(o);
}
static bool set_keep(QObj* o, int slot, const Val* v) {
	if (v->b == o->v[slot].b) return true;
	if (((Front*) o)->live) {
		err("Cannot set NotificationServer.keepOnReload after the server has been started.");
		return true;
	}
	slot_store(o, slot, *v);
	slot_notify(o, slot);
	return true;
}

// Takes over from the previous generation: its notifications are offered again, or dropped.
static void front_start(void* ud) {
	Front* f = container_of(ud, Front, start);
	QObj* o = obj_ref(&f->o);
	singleton(&t_server);
	sync_support(o);
	vec_push(&fronts, o);
	bool keep = o->v[S_KEEP].b;
	Vec(Notif*) old = {0};
	while (model_count(srv->model)) {
		Notif* n = (Notif*) model_at(srv->model, 0);
		vec_push(&old, (Notif*) obj_ref(&n->o));
		note_unlist(n);
	}
	f->live = true;
	if (obj_alive(o)) set_obj(o, S_TRACKED, srv->model);
	for (int i = 0; i < old.n; i++) {
		Notif* n = old.d[i];
		int reason = R_EXPIRED;
		if (keep && obj_alive(&n->o)) {
			set_bool(&n->o, N_LASTGEN, true);
			set_reason(n, R_DISMISSED);
			reason = note_offer(n);
		} else obj_destroy(&n->o);
		if (reason) send_closed(n->id, reason);
		obj_unref(&n->o);
	}
	vec_free(&old);
	obj_unref(o);
}
static void front_init(QObj* o) {
	slot_store(o, S_EXTRA, v_js(js_array()));
	slot_store(o, S_TRACKED, v_obj(model_new(o))); // empty until started
}
static void front_complete(QObj* o) { loop_defer(front_start, &((Front*) o)->start); }
static void front_destroy(QObj* o) {
	loop_defer_cancel(front_start, &((Front*) o)->start);
	for (int i = 0; i < fronts.n; i++)
		if (fronts.d[i] == o) { vec_del(&fronts, i); break; }
	if (!fronts.n) vec_free(&fronts);
}

#define SUPPORT(c, name, ...) {S_SUPPORT + c, name, T_BOOL, .changed = support_changed, __VA_ARGS__}
static const PropDef front_props[] = {
	{S_KEEP, "keepOnReload", T_BOOL, .def = 1, .set = set_keep},
	SUPPORT(C_PERSIST, "persistenceSupported"),
	SUPPORT(C_BODY, "bodySupported", .def = 1),
	SUPPORT(C_MARKUP, "bodyMarkupSupported"),
	SUPPORT(C_LINKS, "bodyHyperlinksSupported"),
	SUPPORT(C_IMAGES, "bodyImagesSupported"),
	SUPPORT(C_ACTIONS, "actionsSupported"),
	SUPPORT(C_ICONS, "actionIconsSupported"),
	SUPPORT(C_IMAGE, "imageSupported"),
	SUPPORT(C_REPLY, "inlineReplySupported"),
	{S_TRACKED, "trackedNotifications", T_OBJ, PF_RO},
	{S_EXTRA, "extraHints", T_VAR, .changed = support_changed},
};
static const SigDef front_sigs[] = {{"notification", "notification"}};
static TypeDef t_front = {
	.name = "NotificationServer", .module = MODULE, .size = sizeof(Front), .nslots = S_NSLOTS,
	PROPS(front_props), SIGS(front_sigs), .init = front_init, .complete = front_complete, .destroy = front_destroy
};

void reg_notifications(void) {
	type_register(&t_urgency);
	type_register(&t_reason);
	type_register(&t_action);
	type_register(&t_note);
	type_register(&t_front);
}
