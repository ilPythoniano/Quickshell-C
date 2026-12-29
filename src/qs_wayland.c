// qs_wayland: toplevels, screen capture, idle and shortcut inhibitors, workspaces.
#include "loop.h"
#include "modules.h"
#include "scene.h"
#include "shared.h"
#include "wl.h"
#include <math.h>

#define MODULE "Quickshell.Wayland"
#define WM_MODULE "Quickshell.WindowManager"
#define warn_once(...) \
	do { \
		static bool said; \
		if (!said) said = true, warn(__VA_ARGS__); \
	} while (0)

// Set here for qs_hyprland.c, which may not be linked.
extern __attribute__((weak)) QObj* (*hook_toplevel_for_wl)(WlTop* t);
extern __attribute__((weak)) WlTop* (*hook_wl_for_toplevel)(QObj* toplevel);
extern __attribute__((weak)) void hypr_wl_toplevel(WlTop* t, bool closed);

// ---- Helpers --------------------------------------------------------------
typedef Vec(WlOut*) Outs;
static void put(QObj* o, int slot, Val v) { // set_val would go through the setters meant for QML
	if (!obj_alive(o) || val_eq(&o->v[slot], &v)) {
		if (v.t != T_OBJ) val_free(&v); // objects are borrowed
		return;
	}
	slot_store(o, slot, v);
	slot_notify(o, slot);
}
static bool has_global(const char* name) {
	uint32_t n;
	return wl_global(name, &n) > 0;
}
static bool outs_have(const Outs* a, const WlOut* o) {
	for (int i = 0; i < a->n; i++) if (a->d[i] == o) return true;
	return false;
}
static bool outs_copy(Outs* to, WlOut* const* d, int n) { // false: nothing changed
	if (to->n == n && (!n || !memcmp(to->d, d, (size_t) n * sizeof *d))) return false;
	to->n = 0;
	for (int i = 0; i < n; i++) vec_push(to, d[i]);
	return true;
}
static JSValue outs_js(const Outs* a) {
	JSValue v = js_array();
	for (int i = 0; i < a->n; i++) {
		QObj* s = screen_of_output(a->d[i]);
		if (s) js_push(v, obj_js(s));
	}
	return v;
}

// A child of a foreign object: reports its destruction and, for windows, the surface coming and going.
typedef struct {
	QObj o;
	Watch w;
	void (*fn)(void* ud, bool gone);
	void* ud;
} Link;
static void link_fire(Watch* w, QObj* o, int slot) {
	Link* l = container_of(w, Link, w);
	if (l->fn) l->fn(l->ud, false);
}
static void link_destroy(QObj* o) {
	Link* l = (Link*) o;
	watch_clear(&l->w);
	if (l->fn) l->fn(l->ud, true);
}
static TypeDef t_link = {.name = "WaylandLink", .size = sizeof(Link), .destroy = link_destroy};
static int backing_slot(const QObj* o) { return obj_alive(o) ? slot_find(o, "backingWindowVisible") : -1; } // -1: not a window
static Link* link_new(QObj* on, void (*fn)(void* ud, bool gone), void* ud) {
	Link* l = (Link*) obj_new(&t_link, on);
	l->fn = fn;
	l->ud = ud;
	l->w.fn = link_fire;
	watch_add(&l->w, on, backing_slot(on));
	return l;
}
static void link_drop(Link** p) {
	Link* l = *p;
	*p = NULL;
	if (!l) return;
	l->fn = NULL;
	watch_clear(&l->w);
	obj_delete_later(&l->o); // its watch may be running
}
static WlSurf* link_surf(const Link* l) {
	int s = l ? backing_slot(l->o.parent) : -1;
	return s >= 0 && l->o.parent->v[s].b ? win_surf(l->o.parent) : NULL;
}

// ---- Toplevel, ToplevelManager --------------------------------------------
enum { TP_APPID, TP_TITLE, TP_PARENT, TP_ACTIVE, TP_SCREENS, TP_MAX, TP_MIN, TP_FULL, TP_NSLOTS };
enum { TM_TOPS, TM_ACTIVE, TM_NSLOTS };
typedef struct {
	QObj o;
	WlTop* wl; // NULL once closed
	Outs outs;
	Link* rect_win;
	RectI rect;
} Top;
static QObj* top_mgr;
static TypeDef t_top, t_topmgr;

static WlTop* wl_of_top(QObj* o) { return obj_alive(o) && obj_isa(o, &t_top) ? ((Top*) o)->wl : NULL; }
static QObj* top_of_wl(WlTop* w) { return w ? w->ud : NULL; }
static QObj* tops(void) { return slot_obj(top_mgr, TM_TOPS); }

static JSValue top_screens(QObj* o, int slot) { return outs_js(&((Top*) o)->outs); }
static bool top_request(QObj* o, int slot, const Val* v) { // the property follows when the compositor agrees
	if (v->b != o->v[slot].b) wl_top_set(((Top*) o)->wl, slot == TP_MAX ? 'm' : slot == TP_MIN ? 'n' : 'f', v->b, NULL);
	return true;
}
static JSValue top_activate(QObj* o, int argc, JSValueConst* argv) {
	wl_top_activate(((Top*) o)->wl);
	return JS_UNDEFINED;
}
static JSValue top_close(QObj* o, int argc, JSValueConst* argv) {
	wl_top_close(((Top*) o)->wl);
	return JS_UNDEFINED;
}
static JSValue top_fullscreen_on(QObj* o, int argc, JSValueConst* argv) {
	QObj* s = js_obj(ARG(0));
	wl_top_set(((Top*) o)->wl, 'f', true, s ? screen_output(s) : NULL);
	return JS_UNDEFINED;
}
static void top_rect_window(void* ud, bool gone) {
	Top* t = ud;
	WlSurf* s = gone ? NULL : link_surf(t->rect_win);
	if (gone) t->rect_win = NULL, t->rect = (RectI) {0};
	else if (s) wl_top_rect(t->wl, s, t->rect);
}
static void top_set_rect(Top* t, QObj* win, RectI r) {
	if (backing_slot(win) < 0) win = NULL;
	if (win != (t->rect_win ? t->rect_win->o.parent : NULL)) {
		link_drop(&t->rect_win);
		if (win) t->rect_win = link_new(win, top_rect_window, t);
	}
	t->rect = r;
	wl_top_rect(t->wl, link_surf(t->rect_win), r);
}
static int rect_part(JSValueConst r, const char* k) {
	double d = js_prop_num(r, k, 0);
	return isfinite(d) ? (int) round(CLAMP(d, -1e6, 1e6)) : 0;
}
static JSValue top_set_rectangle(QObj* o, int argc, JSValueConst* argv) {
	JSValueConst r = ARG(1);
	RectI q = {0};
	if (JS_IsObject(r)) q = (RectI) {rect_part(r, "x"), rect_part(r, "y"), rect_part(r, "width"), rect_part(r, "height")};
	top_set_rect((Top*) o, js_obj(ARG(0)), q);
	return JS_UNDEFINED;
}
static JSValue top_unset_rectangle(QObj* o, int argc, JSValueConst* argv) {
	top_set_rect((Top*) o, NULL, (RectI) {0});
	return JS_UNDEFINED;
}
static void top_destroy(QObj* o) {
	Top* t = (Top*) o;
	link_drop(&t->rect_win);
	if (t->wl) t->wl->ud = NULL;
	t->wl = NULL;
	vec_free(&t->outs);
}
static void top_sync(Top* t) {
	const WlTop* w = t->wl;
	QObj* o = obj_ref(&t->o);
	put(o, TP_APPID, v_str(str_new(w->app_id ? w->app_id : "")));
	put(o, TP_TITLE, v_str(str_new(w->title ? w->title : "")));
	put(o, TP_PARENT, v_obj(top_of_wl(w->parent)));
	if (o->v[TP_ACTIVE].b != w->activated) {
		slot_store(o, TP_ACTIVE, v_bool(w->activated));
		if (w->activated) put(top_mgr, TM_ACTIVE, v_obj(o));
		else if (slot_obj(top_mgr, TM_ACTIVE) == o) put(top_mgr, TM_ACTIVE, v_obj(NULL));
		slot_notify(o, TP_ACTIVE);
	}
	if (obj_alive(o) && outs_copy(&t->outs, w->outs.d, w->outs.n)) slot_notify(o, TP_SCREENS);
	put(o, TP_MAX, v_bool(w->maximized));
	put(o, TP_MIN, v_bool(w->minimized));
	put(o, TP_FULL, v_bool(w->fullscreen));
	obj_unref(o);
}
static void on_top(WlTop* w, TopEvent e) {
	if (!top_mgr) return;
	Top* t = w->ud;
	if (e == TOP_ADDED && !t) {
		w->ud = t = (Top*) obj_new(&t_top, top_mgr);
		t->wl = w;
		top_sync(t);
		model_insert(tops(), -1, &t->o);
		for (int i = 0; i < model_count(tops()); i++) { // children may be announced before their parent
			Top* c = (Top*) model_at(tops(), i);
			if (c->wl && c->wl->parent == w) put(&c->o, TP_PARENT, v_obj(&t->o));
		}
		if (&hypr_wl_toplevel) hypr_wl_toplevel(w, false);
	} else if (e == TOP_CHANGED && t) top_sync(t);
	else if (e == TOP_CLOSED && t) {
		QObj* o = obj_ref(&t->o);
		w->ud = NULL;
		t->wl = NULL;
		if (slot_obj(top_mgr, TM_ACTIVE) == o) put(top_mgr, TM_ACTIVE, v_obj(NULL));
		model_remove(tops(), o);
		if (&hypr_wl_toplevel) hypr_wl_toplevel(w, true);
		if (obj_alive(o)) emit_name(o, "closed", 0, NULL);
		if (obj_alive(o)) obj_destroy(o);
		obj_unref(o);
	}
}
static void topmgr_init(QObj* o) {
	top_mgr = o;
	slot_store(o, TM_TOPS, v_obj(model_new(o)));
	if (!has_global("zwlr_foreign_toplevel_manager_v1"))
		warn_once("ToplevelManager: the compositor does not support wlr-foreign-toplevel-management-unstable-v1, no toplevels will be listed");
	wl_top_start(on_top);
}
static void topmgr_destroy(QObj* o) { top_mgr = NULL; }
static QObj* hypr_toplevel(WlTop* w) {
	if (!top_mgr) singleton(&t_topmgr);
	return top_of_wl(w); // NULL: only start listening
}

static const PropDef top_props[] = {
	{TP_APPID, "appId", T_STR, PF_RO}, {TP_TITLE, "title", T_STR, PF_RO}, {TP_PARENT, "parent", T_OBJ, PF_RO}, {TP_ACTIVE, "activated", T_BOOL, PF_RO},
	{TP_SCREENS, "screens", T_VAR, PF_RO, .js_get = top_screens}, {TP_MAX, "maximized", T_BOOL, .set = top_request},
	{TP_MIN, "minimized", T_BOOL, .set = top_request}, {TP_FULL, "fullscreen", T_BOOL, .set = top_request}
};
static const SigDef top_sigs[] = {{"closed", NULL}};
static const MethodDef top_methods[] = {{"activate", top_activate, 0}, {"close", top_close, 0}, {"fullscreenOn", top_fullscreen_on, 1},
	{"setRectangle", top_set_rectangle, 2}, {"unsetRectangle", top_unset_rectangle, 0}};
static TypeDef t_top = {.name = "Toplevel", .module = MODULE, .size = sizeof(Top), .nslots = TP_NSLOTS, PROPS(top_props), SIGS(top_sigs),
	METHODS(top_methods), .fl = TF_UNCREATABLE, .destroy = top_destroy};
static const PropDef topmgr_props[] = {{TM_TOPS, "toplevels", T_OBJ, PF_RO}, {TM_ACTIVE, "activeToplevel", T_OBJ, PF_RO}};
static TypeDef t_topmgr = {.name = "ToplevelManager", .module = MODULE, .size = sizeof(QObj), .nslots = TM_NSLOTS, PROPS(topmgr_props),
	.fl = TF_SINGLETON, .init = topmgr_init, .destroy = topmgr_destroy};

// ---- ScreencopyView -------------------------------------------------------
enum { SV_SOURCE = ITEM_NSLOTS, SV_CURSOR, SV_LIVE, SV_HAS, SV_SW, SV_SH, SV_CW, SV_CH, SV_NSLOTS };
typedef struct {
	Item it;
	WlCap* cap;
	Tex* tex;
	Link* link; // to the source
	bool ready;
} View;

static void view_size(QObj* o, int slot) {
	double w = o->v[SV_SW].i, h = o->v[SV_SH].i, cw = o->v[SV_CW].d, ch = o->v[SV_CH].d;
	if (w <= 0 || h <= 0) w = h = 0;
	else if (cw > 0 && (ch <= 0 || h * cw <= ch * w)) h = h * cw / w, w = cw;
	else if (ch > 0) w = w * ch / h, h = ch;
	item_set_implicit((Item*) o, w, h);
}
static void view_stop(View* v) {
	QObj* o = &v->it.o;
	bool had = v->tex != NULL;
	wl_capture_free(v->cap);
	tex_unref(v->tex);
	v->cap = NULL;
	v->tex = NULL;
	put(o, SV_HAS, v_bool(false));
	put(o, SV_SW, v_int(-1));
	put(o, SV_SH, v_int(-1));
	if (!obj_alive(o) || !had) return;
	view_size(o, 0);
	item_update(&v->it);
}
static void view_frame(void* ud, Tex* t) {
	View* v = ud;
	QObj* o = obj_ref(&v->it.o);
	if (!t) {
		view_stop(v);
		if (obj_alive(o)) emit_name(o, "stopped", 0, NULL);
	} else {
		tex_ref(t);
		tex_unref(v->tex);
		v->tex = t;
		put(o, SV_SW, v_int(t->w));
		if (v->tex == t) put(o, SV_SH, v_int(t->h)); // a handler may have changed the source
		if (v->tex == t) put(o, SV_HAS, v_bool(true));
		if (obj_alive(o) && v->tex == t) view_size(o, 0), item_update(&v->it);
	}
	obj_unref(o);
}
static WlCap* view_open(View* v) {
	QObj *o = &v->it.o, *src = slot_obj(o, SV_SOURCE);
	WlOut* out = src ? screen_output(src) : NULL;
	WlTop* top = wl_of_top(src);
	if (!src) return NULL;
	if (!out && !top) {
		warn("ScreencopyView: capture source set to a non captureable object");
		return NULL;
	}
	WlCap* c = wl_capture(out, top, o->v[SV_CURSOR].b, o->v[SV_LIVE].b, view_frame, v);
	if (!c && (out ? out->gone : !top->h)) return NULL; // it is just going away
	if (!c && out) warn_once("ScreencopyView: the compositor supports neither ext-image-copy-capture-v1 nor wlr-screencopy-unstable-v1, screens cannot be captured");
	else if (!c) warn_once("ScreencopyView: the compositor supports neither hyprland-toplevel-export-v1 nor ext-image-copy-capture-v1 for windows, toplevels cannot be captured");
	return c;
}
static void view_start(View* v) {
	view_stop(v);
	if (obj_alive(&v->it.o) && !v->cap) v->cap = view_open(v);
}
static void view_source_event(void* ud, bool gone) {
	View* v = ud;
	if (!gone) return;
	v->link = NULL;
	slot_store(&v->it.o, SV_SOURCE, v_obj(NULL));
	view_stop(v);
}
static bool view_set_source(QObj* o, int slot, const Val* val) {
	View* v = (View*) o;
	if (slot_obj(o, slot) == val->o) return true;
	link_drop(&v->link);
	slot_store(o, slot, v_obj(val->o));
	if (val->o) v->link = link_new(val->o, view_source_event, v);
	if (v->ready) view_start(v);
	if (obj_alive(o)) slot_notify(o, slot);
	return true;
}
static void view_cursor(QObj* o, int slot) {
	View* v = (View*) o;
	if (v->cap) view_start(v);
	emit_name(o, "paintCursorsChanged", 0, NULL); // the signal is not named after the property
}
static void view_live(QObj* o, int slot) {
	View* v = (View*) o;
	if (!v->cap || !o->v[SV_LIVE].b) return;
	wl_capture_free(v->cap); // a live capture waits for damage: reopened, keeping the picture
	v->cap = view_open(v);
}
static JSValue view_capture(QObj* o, int argc, JSValueConst* argv) {
	View* v = (View*) o;
	if (v->cap) wl_capture_next(v->cap);
	else warn("ScreencopyView: cannot capture a frame, as no recording context is ready");
	return JS_UNDEFINED;
}
static void view_paint(Item* it, Paint* p) {
	View* v = (View*) it;
	if (!v->tex) return;
	dl_image(p->l, v->tex, (RectF) {0, 0, (float) v->tex->w, (float) v->tex->h}, (RectF) {0, 0, (float) item_w(it), (float) item_h(it)}, p->alpha, FILTER_LINEAR);
	if (it->o.v[SV_LIVE].b) wl_capture_next(v->cap); // nothing is captured while nobody looks
}
static const ItemVt view_vt = {.paint = view_paint};
static void view_init(QObj* o) { ((Item*) o)->vt = &view_vt; }
static void view_complete(QObj* o) {
	View* v = (View*) o;
	v->ready = true;
	if (slot_obj(o, SV_SOURCE)) view_start(v);
}
static void view_destroy(QObj* o) {
	View* v = (View*) o;
	link_drop(&v->link);
	wl_capture_free(v->cap);
	tex_unref(v->tex);
	v->cap = NULL;
	v->tex = NULL;
}
static const PropDef view_props[] = {
	{SV_SOURCE, "captureSource", T_OBJ, .set = view_set_source}, {SV_CURSOR, "paintCursor", T_BOOL, .changed = view_cursor}, {SV_LIVE, "live", T_BOOL, .changed = view_live},
	{SV_HAS, "hasContent", T_BOOL, PF_RO}, {SV_SW, "sourceSize.width", T_INT, PF_RO, .def = -1}, {SV_SH, "sourceSize.height", T_INT, PF_RO, .def = -1},
	{SV_CW, "constraintSize.width", T_REAL, .changed = view_size}, {SV_CH, "constraintSize.height", T_REAL, .changed = view_size}
};
static const SigDef view_sigs[] = {{"stopped", NULL}, {"paintCursorsChanged", NULL}};
static const MethodDef view_methods[] = {{"captureFrame", view_capture, 0}};
static TypeDef t_view = {.name = "ScreencopyView", .module = MODULE, .super = &t_item, .size = sizeof(View), .nslots = SV_NSLOTS, PROPS(view_props),
	SIGS(view_sigs), METHODS(view_methods), .init = view_init, .complete = view_complete, .destroy = view_destroy};

// ---- IdleMonitor ----------------------------------------------------------
enum { IM_ENABLED, IM_TIMEOUT, IM_RESPECT, IM_IDLE, IM_NSLOTS };
typedef struct {
	QObj o;
	WlMisc* misc;
	bool ready;
} Monitor;
static void monitor_event(void* ud, bool idle) { put(ud, IM_IDLE, v_bool(idle)); }
static void monitor_update(QObj* o, int slot) {
	Monitor* m = (Monitor*) o;
	if (!m->ready) return;
	wl_misc_free(m->misc);
	m->misc = NULL;
	if (o->v[IM_ENABLED].b) {
		double ms = o->v[IM_TIMEOUT].d * 1000;
		m->misc = wl_idle_notify(ms > 0 ? (uint32_t) MIN(ms, INT32_MAX) : 0, o->v[IM_RESPECT].b, monitor_event, m);
		if (!m->misc) warn_once("IdleMonitor: the compositor does not support ext-idle-notify-v1");
	}
	put(o, IM_IDLE, v_bool(false));
}
static void monitor_complete(QObj* o) {
	((Monitor*) o)->ready = true;
	monitor_update(o, 0);
}
static void monitor_destroy(QObj* o) {
	wl_misc_free(((Monitor*) o)->misc);
	((Monitor*) o)->misc = NULL;
}
static JSValue monitor_enabled(QObj* o, int slot) { return JS_NewBool(js, ((Monitor*) o)->misc != NULL); } // false when unsupported
static const PropDef monitor_props[] = {
	{IM_ENABLED, "enabled", T_BOOL, .def = 1, .changed = monitor_update, .js_get = monitor_enabled}, {IM_TIMEOUT, "timeout", T_REAL, .changed = monitor_update},
	{IM_RESPECT, "respectInhibitors", T_BOOL, .def = 1, .changed = monitor_update}, {IM_IDLE, "isIdle", T_BOOL, PF_RO}
};
static TypeDef t_monitor = {.name = "IdleMonitor", .module = MODULE, .size = sizeof(Monitor), .nslots = IM_NSLOTS, PROPS(monitor_props),
	.complete = monitor_complete, .destroy = monitor_destroy};

// ---- IdleInhibitor, ShortcutInhibitor -------------------------------------
enum { IN_ENABLED, IN_WINDOW, IN_NSLOTS, IN_ACTIVE = IN_NSLOTS, KI_NSLOTS };
typedef struct {
	QObj o;
	Link* link; // to the window, while enabled
	WlMisc* misc;
	WlSurf* on;
} Inhibitor;
static TypeDef t_keys_inhibitor;

static void inhibitor_active(void* ud, bool active) {
	Inhibitor* h = ud;
	QObj* o = obj_ref(&h->o);
	put(o, IN_ACTIVE, v_bool(active));
	if (!active && obj_alive(o) && h->misc && link_surf(h->link) && wl_seat_get()) { // taken away by the compositor, not by a hidden window or a lost seat
		set_slot_js(o, IN_ENABLED, JS_FALSE, true);
		if (obj_alive(o)) emit_name(o, "cancelled", 0, NULL);
	}
	obj_unref(o);
}
static void inhibitor_window(void* ud, bool gone);
static void inhibitor_update(QObj* o, int slot) {
	Inhibitor* h = (Inhibitor*) o;
	bool keys = obj_isa(o, &t_keys_inhibitor);
	QObj* win = o->v[IN_ENABLED].b ? slot_obj(o, IN_WINDOW) : NULL;
	if (win != (h->link ? h->link->o.parent : NULL)) {
		link_drop(&h->link);
		if (win) h->link = link_new(win, inhibitor_window, h);
	}
	WlSurf* s = link_surf(h->link);
	if (s == h->on) return;
	wl_misc_free(h->misc);
	h->misc = NULL;
	h->on = s;
	if (s) h->misc = keys ? wl_shortcuts_inhibit(s, inhibitor_active, h) : wl_idle_inhibit(s);
	if (s && !h->misc && keys) warn_once("ShortcutInhibitor: the compositor does not support keyboard-shortcuts-inhibit-unstable-v1");
	else if (s && !h->misc) warn_once("IdleInhibitor: the compositor does not support idle-inhibit-unstable-v1");
	if (keys) put(o, IN_ACTIVE, v_bool(false));
}
static void inhibitor_window(void* ud, bool gone) {
	Inhibitor* h = ud;
	QObj* o = obj_ref(&h->o);
	if (gone) h->link = NULL, put(o, IN_WINDOW, v_obj(NULL));
	if (obj_alive(o)) inhibitor_update(o, 0);
	obj_unref(o);
}
static bool inhibitor_set_window(QObj* o, int slot, const Val* v) {
	put(o, slot, v_obj(backing_slot(v->o) >= 0 ? v->o : NULL));
	if (obj_alive(o)) inhibitor_update(o, slot);
	return true;
}
static void inhibitor_destroy(QObj* o) {
	Inhibitor* h = (Inhibitor*) o;
	link_drop(&h->link);
	wl_misc_free(h->misc);
	h->misc = NULL;
}
static const PropDef inhibitor_props[] = {{IN_ENABLED, "enabled", T_BOOL, .changed = inhibitor_update}, {IN_WINDOW, "window", T_OBJ, .set = inhibitor_set_window},
	{IN_ACTIVE, "active", T_BOOL, PF_RO}}; // the last one only for shortcuts
static const SigDef keys_sigs[] = {{"cancelled", NULL}};
static TypeDef t_idle_inhibitor = {.name = "IdleInhibitor", .module = MODULE, .size = sizeof(Inhibitor), .nslots = IN_NSLOTS, .props = inhibitor_props, .nprops = 2,
	.destroy = inhibitor_destroy};
static TypeDef t_keys_inhibitor = {.name = "ShortcutInhibitor", .module = MODULE, .size = sizeof(Inhibitor), .nslots = KI_NSLOTS, PROPS(inhibitor_props),
	SIGS(keys_sigs), .destroy = inhibitor_destroy};

// ---- WindowManager --------------------------------------------------------
enum { WS_ID, WS_NAME, WS_COORDS, WS_ACTIVE, WS_PROJ, WS_SHOW, WS_URGENT, WS_CAN_ACT, WS_CAN_DEACT, WS_CAN_REMOVE, WS_CAN_PROJ, WS_NSLOTS };
enum { PJ_SCREENS, PJ_SETS, PJ_NSLOTS };
enum { WM_SETS, WM_PROJS, WM_NSLOTS };
enum { CAP_ACTIVATE = 1, CAP_DEACTIVATE = 2, CAP_REMOVE = 4, CAP_ASSIGN = 8 };
typedef Vec(QObj*) Objs;
typedef struct {
	QObj o;
	WlWs* wl;
	Vec(uint32_t) coords;
} Set;
typedef struct {
	QObj o;
	WlWsGroup* wl; // or
	WlOut* out;    // ScreenProjection
	Link* link;    // to its screen
	Outs outs;
	Objs sets;
} Proj;
static QObj* wm;
static Objs sets, projs, screen_projs;
static bool sets_dirty, projs_dirty;
static TypeDef t_set, t_proj, t_screen_proj;

static void objs_remove(Objs* a, const QObj* o) {
	for (int i = 0; i < a->n; i++) if (a->d[i] == o) vec_del(a, i--);
}
static JSValue objs_js(const Objs* a) {
	JSValue v = js_array();
	for (int i = 0; i < a->n; i++) js_push(v, obj_js(a->d[i]));
	return v;
}
static JSValue wm_list(QObj* o, int slot) { return objs_js(slot == WM_SETS ? &sets : &projs); }
static JSValue proj_screens(QObj* o, int slot) { return outs_js(&((Proj*) o)->outs); }
static JSValue proj_sets(QObj* o, int slot) { return objs_js(&((Proj*) o)->sets); }
static JSValue set_coords(QObj* o, int slot) {
	Set* s = (Set*) o;
	JSValue v = js_array();
	for (int i = 0; i < s->coords.n; i++) js_push(v, JS_NewInt32(js, (int32_t) s->coords.d[i]));
	return v;
}
static void set_sync(Set* s) {
	const WlWs* w = s->wl;
	QObj* o = obj_ref(&s->o);
	put(o, WS_ID, v_str(str_new(w->id ? w->id : "")));
	put(o, WS_NAME, v_str(str_new(w->name ? w->name : "")));
	if (s->coords.n != w->coords.n || (w->coords.n && memcmp(s->coords.d, w->coords.d, (size_t) w->coords.n * sizeof *w->coords.d))) {
		s->coords.n = 0;
		for (int i = 0; i < w->coords.n; i++) vec_push(&s->coords, w->coords.d[i]);
		slot_notify(o, WS_COORDS);
	}
	put(o, WS_ACTIVE, v_bool(w->active));
	put(o, WS_SHOW, v_bool(!w->hidden));
	put(o, WS_URGENT, v_bool(w->urgent));
	put(o, WS_CAN_ACT, v_bool(w->caps & CAP_ACTIVATE));
	put(o, WS_CAN_DEACT, v_bool(w->caps & CAP_DEACTIVATE));
	put(o, WS_CAN_REMOVE, v_bool(w->caps & CAP_REMOVE));
	put(o, WS_CAN_PROJ, v_bool(w->caps & CAP_ASSIGN));
	put(o, WS_PROJ, v_obj(w->group ? w->group->ud : NULL));
	obj_unref(o);
}
static void proj_fill(Proj* p) { // the windowsets shown on it
	Objs now = {0};
	for (int i = 0; i < sets.n; i++) {
		QObj* on = slot_obj(sets.d[i], WS_PROJ);
		if (on && (on == &p->o || (p->out && outs_have(&((Proj*) on)->outs, p->out)))) vec_push(&now, sets.d[i]);
	}
	bool same = now.n == p->sets.n && (!now.n || !memcmp(now.d, p->sets.d, (size_t) now.n * sizeof *now.d));
	Objs old = p->sets;
	p->sets = now;
	vec_free(&old);
	if (!same) slot_notify(&p->o, PJ_SETS);
}
static void on_ws(WlWs* w, WlWsGroup* g, WsEvent e) {
	if (!wm) return;
	switch (e) {
	case WS_ADDED: case WS_CHANGED:
		if (!w->ud) {
			Set* s = w->ud = obj_new(&t_set, wm);
			s->wl = w;
			vec_push(&sets, &s->o);
			sets_dirty = true;
		}
		set_sync(w->ud);
		break;
	case WSG_ADDED: case WSG_CHANGED:
		if (!g->ud) {
			Proj* p = g->ud = obj_new(&t_proj, wm);
			p->wl = g;
			vec_push(&projs, &p->o);
			projs_dirty = true;
		}
		if (outs_copy(&((Proj*) g->ud)->outs, g->outs.d, g->outs.n)) slot_notify(g->ud, PJ_SCREENS);
		break;
	case WS_REMOVED: case WSG_REMOVED: {
		QObj* o = e == WS_REMOVED ? w->ud : g->ud;
		if (!o) break;
		if (e == WS_REMOVED) ((Set*) o)->wl = NULL, w->ud = NULL, sets_dirty = true;
		else ((Proj*) o)->wl = NULL, g->ud = NULL, projs_dirty = true;
		objs_remove(e == WS_REMOVED ? &sets : &projs, o);
		obj_delete_later(o);
		break;
	}
	case WS_DONE:
		for (int i = 0; i < projs.n; i++) proj_fill((Proj*) projs.d[i]);
		for (int i = 0; i < screen_projs.n; i++) proj_fill((Proj*) screen_projs.d[i]);
		if (sets_dirty) sets_dirty = false, slot_notify(wm, WM_SETS);
		if (projs_dirty) projs_dirty = false, slot_notify(wm, WM_PROJS);
	}
}
static JSValue set_request(QObj* o, int cap_slot, char what, const char* verb) {
	if (!o->v[cap_slot].b) warn("Windowset \"%s\" cannot be %s", str_c(o->v[WS_NAME].s), verb);
	else wl_ws_request(((Set*) o)->wl, what, NULL);
	return JS_UNDEFINED;
}
static JSValue set_activate(QObj* o, int argc, JSValueConst* argv) { return set_request(o, WS_CAN_ACT, 'a', "activated"); }
static JSValue set_deactivate(QObj* o, int argc, JSValueConst* argv) { return set_request(o, WS_CAN_DEACT, 'd', "deactivated"); }
static JSValue set_remove(QObj* o, int argc, JSValueConst* argv) { return set_request(o, WS_CAN_REMOVE, 'r', "removed"); }
static JSValue set_set_projection(QObj* o, int argc, JSValueConst* argv) {
	QObj* q = js_obj(ARG(0));
	if (!o->v[WS_CAN_PROJ].b) return set_request(o, WS_CAN_PROJ, 'g', "assigned to a projection");
	Proj* p = q && obj_isa(q, &t_proj) ? (Proj*) q : NULL;
	for (int i = 0; p && p->out && i < projs.n; i++)
		if (outs_have(&((Proj*) projs.d[i])->outs, p->out)) p = (Proj*) projs.d[i];
	if (p && p->wl) wl_ws_request(((Set*) o)->wl, 'g', p->wl);
	else warn("Windowset \"%s\": no Wayland projection can be derived from the argument of setProjection", str_c(o->v[WS_NAME].s));
	return JS_UNDEFINED;
}
static void proj_screen_event(void* ud, bool gone) {
	Proj* p = ud;
	if (!gone) return;
	p->link = NULL;
	objs_remove(&screen_projs, &p->o);
	obj_delete_later(&p->o);
}
static JSValue wm_screen_projection(QObj* o, int argc, JSValueConst* argv) {
	QObj* s = js_obj(ARG(0));
	WlOut* out = s ? screen_output(s) : NULL;
	if (!out) return JS_NULL;
	for (int i = 0; i < screen_projs.n; i++)
		if (((Proj*) screen_projs.d[i])->out == out) return obj_js(screen_projs.d[i]);
	Proj* p = (Proj*) obj_new(&t_screen_proj, o);
	p->out = out;
	vec_push(&p->outs, out);
	p->link = link_new(s, proj_screen_event, p);
	vec_push(&screen_projs, &p->o);
	proj_fill(p);
	return obj_js(&p->o);
}
static void set_destroy(QObj* o) {
	Set* s = (Set*) o;
	if (s->wl) s->wl->ud = NULL;
	vec_free(&s->coords);
}
static void proj_destroy(QObj* o) {
	Proj* p = (Proj*) o;
	link_drop(&p->link);
	if (p->wl) p->wl->ud = NULL;
	vec_free(&p->outs);
	vec_free(&p->sets);
}
static void wm_init(QObj* o) {
	wm = o;
	if (!has_global("ext_workspace_manager_v1")) warn_once("WindowManager: the compositor does not support ext-workspace-v1, no windowsets will be listed");
	wl_ws_start(on_ws);
}
static void wm_destroy(QObj* o) {
	wm = NULL;
	vec_free(&sets);
	vec_free(&projs);
	vec_free(&screen_projs);
}
static const PropDef set_props[] = {
	{WS_ID, "id", T_STR, PF_RO}, {WS_NAME, "name", T_STR, PF_RO}, {WS_COORDS, "coordinates", T_VAR, PF_RO, .js_get = set_coords}, {WS_ACTIVE, "active", T_BOOL, PF_RO},
	{WS_PROJ, "projection", T_OBJ, PF_RO}, {WS_SHOW, "shouldDisplay", T_BOOL, PF_RO}, {WS_URGENT, "urgent", T_BOOL, PF_RO}, {WS_CAN_ACT, "canActivate", T_BOOL, PF_RO},
	{WS_CAN_DEACT, "canDeactivate", T_BOOL, PF_RO}, {WS_CAN_REMOVE, "canRemove", T_BOOL, PF_RO}, {WS_CAN_PROJ, "canSetProjection", T_BOOL, PF_RO}
};
static const MethodDef set_methods[] = {{"activate", set_activate, 0}, {"deactivate", set_deactivate, 0}, {"remove", set_remove, 0}, {"setProjection", set_set_projection, 1}};
static TypeDef t_set = {.name = "Windowset", .module = WM_MODULE, .size = sizeof(Set), .nslots = WS_NSLOTS, PROPS(set_props), METHODS(set_methods),
	.fl = TF_UNCREATABLE, .destroy = set_destroy};
static const PropDef proj_props[] = {{PJ_SCREENS, "screens", T_VAR, PF_RO, .js_get = proj_screens}, {PJ_SETS, "windowsets", T_VAR, PF_RO, .js_get = proj_sets}};
static TypeDef t_proj = {.name = "WindowsetProjection", .module = WM_MODULE, .size = sizeof(Proj), .nslots = PJ_NSLOTS, PROPS(proj_props),
	.fl = TF_UNCREATABLE, .destroy = proj_destroy};
static TypeDef t_screen_proj = {.name = "ScreenProjection", .module = WM_MODULE, .super = &t_proj, .size = sizeof(Proj), .nslots = PJ_NSLOTS, .fl = TF_UNCREATABLE};
static const PropDef wm_props[] = {{WM_SETS, "windowsets", T_VAR, PF_RO, .js_get = wm_list}, {WM_PROJS, "windowsetProjections", T_VAR, PF_RO, .js_get = wm_list}};
static const MethodDef wm_methods[] = {{"screenProjection", wm_screen_projection, 1}};
static TypeDef t_wm = {.name = "WindowManager", .module = WM_MODULE, .size = sizeof(QObj), .nslots = WM_NSLOTS, PROPS(wm_props), METHODS(wm_methods),
	.fl = TF_SINGLETON, .init = wm_init, .destroy = wm_destroy};

void reg_wl_ext(void) {
	TypeDef* t[] = {&t_link, &t_top, &t_topmgr, &t_view, &t_monitor, &t_idle_inhibitor, &t_keys_inhibitor, &t_set, &t_proj, &t_screen_proj, &t_wm};
	for (int i = 0; i < LEN(t); i++) type_register(t[i]);
	if (&hook_toplevel_for_wl) hook_toplevel_for_wl = hypr_toplevel;
	if (&hook_wl_for_toplevel) hook_wl_for_toplevel = wl_of_top;
}
