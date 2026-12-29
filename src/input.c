// input: pointer and key delivery, focus, MouseArea, pointer handlers, Keys, Shortcut.
#include <float.h>
#include "scene.h"
#include "loop.h"
#include "modules.h"
#include "wl.h"
#include <ctype.h>
#include <math.h>

#define DRAG_DIST 10
#define DOUBLE_MS 400
typedef struct WinInput {
	Win* win;
	Item* root;
	Item* grab;
	Vec(QObj*) passive;  // handlers following the current press
	Vec(Item*) hov;      // items told that they are hovered, topmost first
	Vec(QObj*) hovh;     // likewise hover handlers
	Item* focus;         // active focus item
	Item* told;          // what Window.activeFocusItem was last said to be; only compared
	bool active, inside;
	double x, y, press_x, press_y, last_press;
	int buttons, last_button, clicks, cursor;
	struct WinInput* next;
} WinInput;
static WinInput *inputs, *gone; // gone: their window went away while an event was being delivered
static int delivering;
static void deliver_end(void) {
	if (--delivering) return;
	for (WinInput* w; (w = gone);) {
		gone = w->next;
		vec_free(&w->passive);
		vec_free(&w->hov);
		vec_free(&w->hovh);
		free(w);
	}
}
static Vec(QObj*) shortcuts; // every live Shortcut

static WinInput* input_of(Item* it) {
	const Item* root = item_root(it);
	for (WinInput* i = inputs; i; i = i->next)
		if (i->root == root) return i;
	return NULL;
}
static bool to_item(Item* it, double wx, double wy, double* x, double* y) {
	Mat inv;
	if (!mat_invert(item_mat(it), &inv)) return false;
	*x = inv.a * wx + inv.c * wy + inv.tx;
	*y = inv.b * wx + inv.d * wy + inv.ty;
	return true;
}

// ---- Hit testing --------------------------------------------------------------------
typedef struct { Item* it; double x, y; } Hit;
typedef Vec(Hit) Hits;
static void collect_hits(Item* it, double px, double py, Hits* out) { // topmost first; px, py in the parent
	if (!item_visible(it) || !it->o.v[IT_ENABLED].b) return;
	Mat inv;
	if (!mat_invert(item_local_mat(it), &inv)) return;
	double x = inv.a * px + inv.c * py + inv.tx, y = inv.b * px + inv.d * py + inv.ty;
	bool in = item_contains(it, x, y);
	if (it->o.v[IT_CLIP].b && !in) return;
	Item** ord = it->ch;
	if (it->zsort) item_paint_order(it, &ord);
	int i = it->nch - 1;
	for (; i >= 0 && !(it->zsort && ord[i]->o.v[IT_Z].d < 0); i--) collect_hits(ord[i], x, y, out);
	if (in) {
		Hit h = {it, x, y};
		obj_ref(&it->o);
		vec_push(out, h);
	}
	for (; i >= 0; i--) collect_hits(ord[i], x, y, out);
	if (ord != it->ch) free(ord);
}
static Hits hits_at(WinInput* w, double x, double y) {
	Hits h = {0};
	if (w->root) collect_hits(w->root, x, y, &h);
	return h;
}
static void hits_free(Hits* h) {
	for (int i = 0; i < h->n; i++) obj_unref(&h->d[i].it->o);
	vec_free(h);
}

// ---- Event objects handed to QML ------------------------------------------------------
static JSValue xy(double x, double y) {
	JSValue o = JS_NewObject(js);
	js_set(o, "x", JS_NewNumber(js, x));
	js_set(o, "y", JS_NewNumber(js, y));
	return o;
}
static JSValue mouse_js(const PtrEvent* e, bool held, bool accepted) {
	JSValue o = xy(e->x, e->y);
	js_set(o, "button", JS_NewInt32(js, e->kind == 1 ? 0 : e->button));
	js_set(o, "buttons", JS_NewInt32(js, e->buttons));
	js_set(o, "modifiers", JS_NewInt32(js, e->mods));
	js_set(o, "wasHeld", JS_NewBool(js, held));
	js_set(o, "isClick", JS_NewBool(js, e->kind == 2 && !held));
	js_set(o, "source", JS_NewInt32(js, 0));
	js_set(o, "accepted", JS_NewBool(js, accepted));
	return o;
}
static bool js_flag(JSValueConst o, const char* k) {
	JSValue v = js_prop(o, k);
	bool b = JS_ToBool(js, v) > 0;
	JS_FreeValue(js, v);
	return b;
}
static bool emit_mouse(QObj* o, int sig, const PtrEvent* e, bool held, bool accepted) {
	if (!sig_connected(o, sig)) return accepted;
	JSValue m = mouse_js(e, held, accepted);
	emit(o, sig, 1, (JSValueConst*) &m);
	accepted = js_flag(m, "accepted");
	JS_FreeValue(js, m);
	return accepted;
}
static bool emit_wheel(QObj* o, int sig, const PtrEvent* e) {
	JSValue m = xy(e->x, e->y);
	js_set(m, "angleDelta", xy(e->ax, e->ay));
	js_set(m, "pixelDelta", xy(e->px, e->py));
	js_set(m, "buttons", JS_NewInt32(js, e->buttons));
	js_set(m, "modifiers", JS_NewInt32(js, e->mods));
	js_set(m, "inverted", JS_NewBool(js, e->inverted));
	js_set(m, "phase", JS_NewInt32(js, 0));
	js_set(m, "accepted", JS_TRUE);
	emit(o, sig, 1, (JSValueConst*) &m);
	bool a = js_flag(m, "accepted");
	JS_FreeValue(js, m);
	return a;
}

// ---- MouseArea ---------------------------------------------------------------------------
enum { MA_BUTTONS = ITEM_NSLOTS, MA_HOVER, MA_CONTAINS, MA_PRESSED, MA_CPRESS, MA_PBUTTONS, MA_MX, MA_MY, MA_CURSOR, MA_HOLD, MA_PREVENT, MA_PROPAGATE, MA_SCROLLG,
	MA_DTARGET, MA_DAXIS, MA_DMINX, MA_DMAXX, MA_DMINY, MA_DMAXY, MA_DACTIVE, MA_DTHRESH, MA_DSMOOTH, MA_DFILTER, MA_NSLOTS };
typedef struct { Item it; Tmr hold; bool held, dbl, has_cursor; double sx, sy, tx, ty; PtrEvent last; } MouseArea;
static int s_canceled, s_clicked, s_dbl, s_entered, s_exited, s_poschg, s_hold, s_pressed, s_released, s_wheel;
static void ma_mouse(Item* it, const PtrEvent* e) {
	set_real(&it->o, MA_MX, e->x);
	if (obj_alive(&it->o)) set_real(&it->o, MA_MY, e->y);
}
static void ma_hold(void* ud) {
	MouseArea* m = ud;
	if (m->it.o.v[MA_DACTIVE].b || !sig_connected(&m->it.o, s_hold)) return;
	m->held = true;
	emit_mouse(&m->it.o, s_hold, &m->last, true, true);
}
static void ma_contains(MouseArea* m, bool in) {
	QObj* o = &m->it.o;
	if (o->v[MA_CONTAINS].b == in) return;
	o->v[MA_CONTAINS].b = in;
	emit0(o, in ? s_entered : s_exited);
	if (obj_alive(o)) slot_notify(o, MA_CONTAINS);
	if (obj_alive(o)) emit_name(o, "hoveredChanged", 0, NULL);
}
static void ma_state(MouseArea* m, bool in) { // pressed, containsPress
	QObj* o = &m->it.o;
	set_bool(o, MA_PRESSED, o->v[MA_PBUTTONS].i != 0);
	if (obj_alive(o)) set_bool(o, MA_CPRESS, o->v[MA_PBUTTONS].i != 0 && in);
}
static bool ma_press(Item* it, PtrEvent* e) {
	MouseArea* m = (MouseArea*) it;
	QObj* o = &it->o;
	if (!(e->button & o->v[MA_BUTTONS].i)) return false;
	m->last = *e;
	m->held = false;
	m->sx = e->wx, m->sy = e->wy;
	QObj* t = slot_obj(o, MA_DTARGET);
	if (t && as_item(t)) m->tx = t->v[IT_X].d, m->ty = t->v[IT_Y].d;
	ma_mouse(it, e);
	ma_contains(m, true);
	set_int(o, MA_PBUTTONS, o->v[MA_PBUTTONS].i | e->button);
	ma_state(m, true);
	bool ok = true;
	m->dbl = e->clicks == 2 && sig_connected(o, s_dbl);
	ok = emit_mouse(o, s_pressed, e, false, true);
	if (ok && m->dbl) emit_mouse(o, s_dbl, e, false, true);
	if (!obj_alive(o)) return true;
	if (!ok) {
		set_int(o, MA_PBUTTONS, 0);
		ma_state(m, false);
		if (!o->v[MA_HOVER].b) ma_contains(m, false);
		return false;
	}
	timer_start(&m->hold, o->v[MA_HOLD].i, 0, ma_hold, m);
	return true;
}
static void ma_move(Item* it, PtrEvent* e) {
	MouseArea* m = (MouseArea*) it;
	QObj* o = &it->o;
	m->last = *e;
	ma_mouse(it, e);
	QObj* t = slot_obj(o, MA_DTARGET);
	if (t && as_item(t)) {
		double dx = e->wx - m->sx, dy = e->wy - m->sy, th = o->v[MA_DTHRESH].d;
		int ax = o->v[MA_DAXIS].i;
		if (!o->v[MA_DACTIVE].b && ((ax & 1 && fabs(dx) > th) || (ax & 2 && fabs(dy) > th))) {
			if (o->v[MA_DSMOOTH].b) m->sx += ax & 1 ? CLAMP(dx, -th, th) : 0, m->sy += ax & 2 ? CLAMP(dy, -th, th) : 0;
			set_bool(o, MA_DACTIVE, true);
			timer_stop(&m->hold);
		}
		if (o->v[MA_DACTIVE].b) {
			Item *ti = (Item*) t, *tp = ti->par;
			double ax0 = m->sx, ay0 = m->sy, bx = e->wx, by = e->wy;
			if (tp) to_item(tp, m->sx, m->sy, &ax0, &ay0), to_item(tp, e->wx, e->wy, &bx, &by); // in the target's own axes
			double nx = m->tx + bx - ax0, ny = m->ty + by - ay0;
			if (ax & 1) set_real(t, IT_X, CLAMP(nx, o->v[MA_DMINX].d, o->v[MA_DMAXX].d));
			if (ax & 2 && obj_alive(t)) set_real(t, IT_Y, CLAMP(ny, o->v[MA_DMINY].d, o->v[MA_DMAXY].d));
		}
	}
	if (!obj_alive(o)) return;
	bool in = item_contains(it, e->x, e->y);
	ma_contains(m, in);
	ma_state(m, in);
	emit_mouse(o, s_poschg, e, m->held, true);
}
static void ma_release(Item* it, PtrEvent* e) {
	MouseArea* m = (MouseArea*) it;
	QObj* o = &it->o;
	m->last = *e;
	ma_mouse(it, e);
	bool in = item_contains(it, e->x, e->y), drag = o->v[MA_DACTIVE].b, held = m->held, dbl = m->dbl;
	if (!e->buttons) timer_stop(&m->hold);
	set_int(o, MA_PBUTTONS, o->v[MA_PBUTTONS].i & ~e->button);
	emit_mouse(o, s_released, e, held, true);
	ma_state(m, in);
	if (drag && obj_alive(o)) set_bool(o, MA_DACTIVE, false);
	if (in && !held && !dbl && !drag && obj_alive(o)) emit_mouse(o, s_clicked, e, false, true);
	if (obj_alive(o) && (!in || !o->v[MA_HOVER].b)) ma_contains(m, false);
}
static void ma_cancel(Item* it) {
	MouseArea* m = (MouseArea*) it;
	QObj* o = &it->o;
	timer_stop(&m->hold);
	if (!o->v[MA_PBUTTONS].i) return;
	set_int(o, MA_PBUTTONS, 0);
	ma_state(m, false);
	if (obj_alive(o)) set_bool(o, MA_DACTIVE, false);
	emit0(o, s_canceled);
	if (obj_alive(o) && !it->hovered) ma_contains(m, false);
}
static void ma_hover(Item* it, PtrEvent* e, int phase) {
	MouseArea* m = (MouseArea*) it;
	if (phase >= 0) {
		bool moved = it->o.v[MA_MX].d != e->x || it->o.v[MA_MY].d != e->y;
		ma_mouse(it, e);
		if (phase == 1) ma_contains(m, true);
		if (moved && obj_alive(&it->o)) emit_mouse(&it->o, s_poschg, e, false, true);
	} else if (!it->o.v[MA_PBUTTONS].i) ma_contains(m, false);
}
static bool ma_wheel(Item* it, PtrEvent* e) { return sig_connected(&it->o, s_wheel) && emit_wheel(&it->o, s_wheel, e); }
static int ma_cursor(Item* it) { return ((MouseArea*) it)->has_cursor ? it->o.v[MA_CURSOR].i : -1; }
static bool ma_set_cursor(QObj* o, int slot, const Val* v) {
	((MouseArea*) o)->has_cursor = v != NULL;
	int c = v ? v->i : 0;
	if (o->v[slot].i != c) {
		o->v[slot].i = c;
		slot_notify(o, slot);
	}
	WinInput* w = input_of((Item*) o);
	if (w) win_hover_refresh(w);
	return true;
}
static void hover_flag(QObj* o, int slot) {
	((Item*) o)->wants_hover = o->v[MA_HOVER].b;
	WinInput* w = input_of((Item*) o);
	if (w) win_hover_refresh(w);
}
static const ItemVt ma_vt = {.press = ma_press, .move = ma_move, .release = ma_release, .cancel = ma_cancel, .hover = ma_hover, .wheel = ma_wheel, .cursor = ma_cursor};
static void ma_init(QObj* o) { ((Item*) o)->vt = &ma_vt; }
static void ma_destroy(QObj* o) { timer_stop(&((MouseArea*) o)->hold); }
static const PropDef ma_props[] = {{MA_BUTTONS, "acceptedButtons", T_INT, .def = 1}, {MA_HOVER, "hoverEnabled", T_BOOL, .changed = hover_flag}, {MA_CONTAINS, "containsMouse", T_BOOL, PF_RO}, {MA_PRESSED, "pressed", T_BOOL, PF_RO}, {MA_CPRESS, "containsPress", T_BOOL, PF_RO},
    {MA_PBUTTONS, "pressedButtons", T_INT, PF_RO}, {MA_MX, "mouseX", T_REAL, PF_RO}, {MA_MY, "mouseY", T_REAL, PF_RO}, {MA_CURSOR, "cursorShape", T_INT, PF_RESET, .set = ma_set_cursor}, {MA_HOLD, "pressAndHoldInterval", T_INT, .def = 800},
    {MA_PREVENT, "preventStealing", T_BOOL}, {MA_PROPAGATE, "propagateComposedEvents", T_BOOL}, {MA_SCROLLG, "scrollGestureEnabled", T_BOOL, .def = 1},
    {MA_DTARGET, "drag.target", T_OBJ, PF_RESET}, {MA_DAXIS, "drag.axis", T_INT, .def = 3}, {MA_DMINX, "drag.minimumX", T_REAL, .def = -INFINITY}, {MA_DMAXX, "drag.maximumX", T_REAL, .def = INFINITY}, {MA_DMINY, "drag.minimumY", T_REAL, .def = -INFINITY}, {MA_DMAXY, "drag.maximumY", T_REAL, .def = INFINITY},
    {MA_DACTIVE, "drag.active", T_BOOL, PF_RO}, {MA_DTHRESH, "drag.threshold", T_REAL, .def = DRAG_DIST}, {MA_DSMOOTH, "drag.smoothed", T_BOOL, .def = 1}, {MA_DFILTER, "drag.filterChildren", T_BOOL}};
static const SigDef ma_sigs[] = {{"hoveredChanged", NULL}, {"canceled", NULL}, {"clicked", "mouse"}, {"doubleClicked", "mouse"}, {"entered", NULL}, {"exited", NULL}, {"positionChanged", "mouse"}, {"pressAndHold", "mouse"}, {"pressed", "mouse"}, {"released", "mouse"}, {"wheel", "wheel"}};
TypeDef t_mousearea = {.name = "MouseArea", .module = "QtQuick", .super = &t_item, .size = sizeof(MouseArea), .nslots = MA_NSLOTS, PROPS(ma_props), SIGS(ma_sigs), .init = ma_init, .destroy = ma_destroy};
static const EnumDef drag_enums[] = {{"XAxis", 1}, {"YAxis", 2}, {"XAndYAxis", 3}, {"XandYAxis", 3}, {"None", 0}, {"Automatic", 1}, {"Internal", 2}};

// ---- Pointer handlers ------------------------------------------------------------------------
enum { PH_ENABLED, PH_PARENT, PH_TARGET, PH_BUTTONS, PH_DEVICES, PH_PTYPES, PH_MODS, PH_ACTIVE, PH_PERM, PH_MARGIN, PH_CURSOR, PH_THRESH, PH_PRIO, PH_PX, PH_PY, PH_SX, PH_SY, PH_PPX, PH_PPY, PH_PPRESSED, PH_ID, PH_VX, PH_VY, PH_SPX, PH_SPY, PH_SGX, PH_SGY, PH_PMODS, PH_PRESSURE, PH_PROT, PH_EW, PH_EH, PH_PDEV, PH_PUID, PH_NSLOTS };
typedef struct Handler_ Hnd;
typedef struct HndVt {
	bool (*press)(QObj* h, PtrEvent* e); // true: swallow the event
	void (*move)(QObj* h, PtrEvent* e);
	void (*release)(QObj* h, PtrEvent* e);
	void (*cancel)(QObj* h);
	bool (*wheel)(QObj* h, PtrEvent* e);
} HndVt;
struct Handler_ { QObj o; const HndVt* vt; Item* item; bool has_cursor; double sx, sy, wx, wy, tx, ty; int button; Tmr hold; double last_tap;  double pt_ms; };
static TypeDef t_hoverh, t_handler;
static QObj* hnd_target(QObj* o) {
	QObj* t = slot_obj(o, PH_TARGET);
	return t ? t : ((Hnd*) o)->item ? &((Hnd*) o)->item->o : NULL;
}
static void hnd_point(QObj* h, const PtrEvent* e) {
	double v[4] = {e->x, e->y, e->wx, e->wy};
	bool moved = false;
	for (int i = 0; i < 4; i++) moved |= h->v[PH_PX + i].d != v[i];
	double dt = (e->time - ((Hnd*) h)->pt_ms) / 1000, vx = 0, vy = 0;
	if (e->kind == 1 && dt > 0 && dt < 1) vx = (e->wx - h->v[PH_SX].d) / dt, vy = (e->wy - h->v[PH_SY].d) / dt;
	((Hnd*) h)->pt_ms = e->time;
	group_begin();
	for (int i = 0; i < 4 && obj_alive(h); i++) set_real(h, PH_PX + i, v[i]);
	if (obj_alive(h)) set_real(h, PH_VX, vx);
	if (obj_alive(h)) set_real(h, PH_VY, vy);
	if (obj_alive(h)) set_int(h, PH_PMODS, e->mods);
	if (obj_alive(h)) set_int(h, PH_PPRESSED, e->buttons);
	group_end();
	if (moved && obj_alive(h)) emit_name(h, "pointChanged", 0, NULL);
}
static void hnd_pressed(QObj* h, const PtrEvent* e) {
	double v[4] = {e->x, e->y, e->wx, e->wy};
	static const int to[4] = {PH_PPX, PH_PPY, PH_SPX, PH_SPY};
	for (int i = 0; i < 4 && obj_alive(h); i++) set_real(h, to[i], v[i]);
}
static void hnd_attach(QObj* o, Item* it) {
	Hnd* h = (Hnd*) o;
	if (h->item == it) return;
	if (h->item && obj_alive(&h->item->o))
		for (int i = 0; i < h->item->hnd.n; i++)
			if (h->item->hnd.d[i] == o) {
				vec_del(&h->item->hnd, i);
				break;
			}
	if (h->item) obj_unref(&h->item->o);
	h->item = it;
	if (!it) return;
	obj_ref(&it->o);
	vec_push(&it->hnd, o);
	set_obj(o, PH_PARENT, &it->o);
	WinInput* w = input_of(it);
	if (w) win_hover_refresh(w);
}
static bool ph_target(QObj* o, int slot, const Val* v) { // `target: null` means "move nothing", unlike leaving it unset
	((Hnd*) o)->button = v->o ? 0 : -1;
	slot_store(o, slot, *v);
	slot_notify(o, slot);
	return true;
}
static void hnd_parent(QObj* o, int slot) {
	QObj* p = slot_obj(o, PH_PARENT);
	if (p && as_item(p)) hnd_attach(o, (Item*) p);
}
void handler_adopt(QObj* o, Item* it) { // put into an item's data: `parent` is known before any binding runs
	if (obj_isa(o, &t_handler) && !((Hnd*) o)->item) hnd_attach(o, it);
}
static void hnd_complete(QObj* o) {
	if (((Hnd*) o)->item) return;
	for (QObj* p = o->parent; p; p = p->parent)
		if (as_item(p)) {
			hnd_attach(o, (Item*) p);
			return;
		}
}
static void hnd_forget(QObj* o) {
	for (WinInput* w = inputs; w; w = w->next) {
		for (int i = 0; i < w->passive.n; i++)
			if (w->passive.d[i] == o) w->passive.d[i] = NULL;
		for (int i = 0; i < w->hovh.n; i++)
			if (w->hovh.d[i] == o) w->hovh.d[i] = NULL;
	}
}
static void hnd_destroy(QObj* o) {
	timer_stop(&((Hnd*) o)->hold);
	hnd_forget(o);
	hnd_attach(o, NULL);
}
static void hnd_enabled(QObj* o, int slot) {
	Hnd* h = (Hnd*) o;
	if (!o->v[PH_ENABLED].b && h->vt && h->vt->cancel) h->vt->cancel(o);
	WinInput* w = h->item ? input_of(h->item) : NULL;
	if (w) win_hover_refresh(w);
}
static bool hnd_set_cursor(QObj* o, int slot, const Val* v) {
	Hnd* h = (Hnd*) o;
	h->has_cursor = v != NULL;
	o->v[slot].i = v ? v->i : 0;
	slot_notify(o, slot);
	WinInput* w = h->item ? input_of(h->item) : NULL;
	if (w) win_hover_refresh(w);
	return true;
}
static JSValue point_dev(QObj* o, int slot) { // a stand-in: the input layer knows one mouse-like device
	JSValue d = JS_NewObject(js);
	js_set(d, "name", js_str("core pointer"));
	js_set(d, "type", JS_NewInt32(js, 1));
	js_set(d, "pointerType", JS_NewInt32(js, 1));
	return d;
}
static JSValue point_uid(QObj* o, int slot) {
	JSValue d = JS_NewObject(js);
	js_set(d, "numericId", JS_NewInt32(js, -1));
	return d;
}
#define PT(i, n) {i, n, T_REAL, PF_RO}
// `point` and DragHandler's `centroid`: slots in the order PH_PX..PH_PUID from B on
#define POINT_PROPS(B, n, id) \
	PT(B, n ".position.x"), PT(B + 1, n ".position.y"), PT(B + 2, n ".scenePosition.x"), PT(B + 3, n ".scenePosition.y"), PT(B + 4, n ".pressPosition.x"), PT(B + 5, n ".pressPosition.y"), {B + 6, n ".pressedButtons", T_INT, PF_RO}, \
	    {B + 7, n ".id", T_INT, PF_RO, .def = id}, PT(B + 8, n ".velocity.x"), PT(B + 9, n ".velocity.y"), PT(B + 10, n ".scenePressPosition.x"), PT(B + 11, n ".scenePressPosition.y"), PT(B + 12, n ".sceneGrabPosition.x"), \
	    PT(B + 13, n ".sceneGrabPosition.y"), {B + 14, n ".modifiers", T_INT, PF_RO}, PT(B + 15, n ".pressure"), PT(B + 16, n ".rotation"), {B + 17, n ".ellipseDiameters.width", T_REAL, PF_RO, .def = -1}, \
	    {B + 18, n ".ellipseDiameters.height", T_REAL, PF_RO, .def = -1}, {B + 19, n ".device", T_VAR, PF_RO, .js_get = point_dev}, {B + 20, n ".uniqueId", T_VAR, PF_RO, .js_get = point_uid}
static const PropDef ph_props[] = {{PH_ENABLED, "enabled", T_BOOL, .def = 1, .changed = hnd_enabled}, {PH_PARENT, "parent", T_OBJ, .changed = hnd_parent}, {PH_TARGET, "target", T_OBJ, .set = ph_target}, {PH_BUTTONS, "acceptedButtons", T_INT, .def = 1}, {PH_DEVICES, "acceptedDevices", T_INT, .def = 0x7fffffff}, {PH_PTYPES, "acceptedPointerTypes", T_INT, .def = 0x7fffffff},
    {PH_MODS, "acceptedModifiers", T_INT, .def = -1}, {PH_ACTIVE, "active", T_BOOL, PF_RO}, {PH_PERM, "grabPermissions", T_INT, .def = 246}, {PH_MARGIN, "margin", T_REAL}, {PH_CURSOR, "cursorShape", T_INT, PF_RESET, .set = hnd_set_cursor}, {PH_THRESH, "dragThreshold", T_INT, .def = DRAG_DIST}, {PH_PRIO, "priority", T_INT},
    POINT_PROPS(PH_PX, "point", 0)};
static const SigDef ph_sigs[] = {{"canceled", "point"}, {"grabChanged", "transition,point"}, {"pointChanged", NULL}};
static const EnumDef ph_enums[] = {{"TakeOverForbidden", 0}, {"CanTakeOverFromHandlersOfSameType", 1}, {"CanTakeOverFromHandlersOfDifferentType", 2}, {"CanTakeOverFromItems", 4}, {"CanTakeOverFromAnything", 15}, {"ApprovesTakeOverByHandlersOfSameType", 16}, {"ApprovesTakeOverByHandlersOfDifferentType", 32}, {"ApprovesTakeOverByItems", 64}, {"ApprovesCancellation", 128}, {"ApprovesTakeOverByAnything", 240},
    {"DragThreshold", 0}, {"WithinBounds", 1}, {"ReleaseWithinBounds", 2}, {"DragWithinBounds", 3}, {"NotExclusive", 0}, {"SingleTap", 1}, {"DoubleTap", 2}};
static TypeDef t_handler = {.name = "PointerHandler", .module = "QtQuick", .size = sizeof(Hnd), .nslots = PH_NSLOTS, PROPS(ph_props), SIGS(ph_sigs), ENUMS(ph_enums), .fl = TF_UNCREATABLE, .complete = hnd_complete, .destroy = hnd_destroy};
static bool mods_ok(QObj* h, int mods) { return h->v[PH_MODS].i == -1 || (h->v[PH_MODS].i & 0x7e000000) == (mods & 0x7e000000 & ~0x20000000); }

// TapHandler
enum { TH_PRESSED = PH_NSLOTS, TH_COUNT, TH_POLICY, TH_LONG, TH_EXCL, TH_TIME, TH_NSLOTS };
static int s_tapped, s_single, s_double, s_long;
static JSValue point_js(QObj* h) {
	JSValue p = JS_NewObject(js);
	js_set(p, "position", xy(h->v[PH_PX].d, h->v[PH_PY].d));
	js_set(p, "scenePosition", xy(h->v[PH_SX].d, h->v[PH_SY].d));
	js_set(p, "pressPosition", xy(h->v[PH_PPX].d, h->v[PH_PPY].d));
	js_set(p, "modifiers", JS_NewInt32(js, wl_modifiers()));
	return p;
}
static void tap_long(void* ud) {
	QObj* h = ud;
	if (!h->v[TH_PRESSED].b) return;
	((Hnd*) h)->button = 0; // a long press is not a tap
	emit0(h, s_long);
}
static bool tap_press(QObj* h, PtrEvent* e) {
	Hnd* t = (Hnd*) h;
	if (!(h->v[PH_BUTTONS].i & e->button) || !mods_ok(h, e->mods)) return false;
	t->wx = e->wx, t->wy = e->wy;
	t->button = e->button;
	hnd_point(h, e);
	hnd_pressed(h, e);
	if (!obj_alive(h)) return true;
	set_bool(h, TH_PRESSED, true);
	if (!obj_alive(h)) return true;
	set_bool(h, PH_ACTIVE, true);
	double ms = h->v[TH_LONG].d < 0 ? 800 : h->v[TH_LONG].d * 1000;
	if (ms > 0) timer_start(&t->hold, ms, 0, tap_long, h);
	return h->v[TH_POLICY].i != 0; // DragThreshold only watches
}
static void tap_end(QObj* h) {
	timer_stop(&((Hnd*) h)->hold);
	set_bool(h, TH_PRESSED, false);
	if (obj_alive(h)) set_bool(h, PH_ACTIVE, false);
}
static void tap_cancel(QObj* h) {
	if (!h->v[TH_PRESSED].b) return;
	tap_end(h);
	hnd_forget(h);
	JSValue p = point_js(h);
	emit_name(h, "canceled", 1, (JSValueConst*) &p);
	JS_FreeValue(js, p);
}
static void tap_move(QObj* h, PtrEvent* e) {
	Hnd* t = (Hnd*) h;
	hnd_point(h, e);
	int pol = h->v[TH_POLICY].i;
	bool in = t->item && item_contains(t->item, e->x, e->y);
	if ((pol == 0 && (fabs(e->wx - t->wx) > h->v[PH_THRESH].i || fabs(e->wy - t->wy) > h->v[PH_THRESH].i)) || (pol == 1 && !in)) tap_cancel(h);
}
static void tap_done(QObj* h, int b);
static void tap_release(QObj* h, PtrEvent* e) {
	Hnd* t = (Hnd*) h;
	if (!h->v[TH_PRESSED].b) return;
	hnd_point(h, e);
	int b = t->button;
	obj_ref(h);
	timer_stop(&t->hold);
	slot_store(h, TH_PRESSED, v_bool(false)); // told after the tap
	if (b && t->item && item_contains(t->item, e->x, e->y)) tap_done(h, b);
	if (obj_alive(h)) slot_notify(h, TH_PRESSED);
	if (obj_alive(h) && !h->v[TH_PRESSED].b) set_bool(h, PH_ACTIVE, false);
	obj_unref(h);
}
static void tap_done(QObj* h, int b) {
	Hnd* t = (Hnd*) h;
	double now = now_ms();
	int n = now - t->last_tap < DOUBLE_MS ? h->v[TH_COUNT].i + 1 : 1;
	t->last_tap = now;
	set_int(h, TH_COUNT, n);
	JSValue a[2] = {point_js(h), JS_NewInt32(js, b)};
	emit(h, s_tapped, 2, (JSValueConst*) a);
	if (n == 1) emit(h, s_single, 2, (JSValueConst*) a);
	else if (n == 2) emit(h, s_double, 2, (JSValueConst*) a);
	JS_FreeValue(js, a[0]);
}
static const HndVt tap_vt = {.press = tap_press, .move = tap_move, .release = tap_release, .cancel = tap_cancel};
static void tap_init(QObj* o) { ((Hnd*) o)->vt = &tap_vt; }
static const PropDef th_props[] = {{TH_PRESSED, "pressed", T_BOOL, PF_RO}, {TH_COUNT, "tapCount", T_INT, PF_RO}, {TH_POLICY, "gesturePolicy", T_INT}, {TH_LONG, "longPressThreshold", T_REAL, .def = -1}, {TH_EXCL, "exclusiveSignals", T_INT}, {TH_TIME, "timeHeld", T_REAL, PF_RO, .def = -1}};
static const SigDef th_sigs[] = {{"tapped", "eventPoint,button"}, {"singleTapped", "eventPoint,button"}, {"doubleTapped", "eventPoint,button"}, {"longPressed", NULL}};
static TypeDef t_taph = {.name = "TapHandler", .module = "QtQuick", .super = &t_handler, .size = sizeof(Hnd), .nslots = TH_NSLOTS, PROPS(th_props), SIGS(th_sigs), .init = tap_init};

// HoverHandler
enum { HH_HOVERED = PH_NSLOTS, HH_BLOCKING, HH_NSLOTS };
static const PropDef hh_props[] = {{HH_HOVERED, "hovered", T_BOOL, PF_RO}, {HH_BLOCKING, "blocking", T_BOOL}};
static void hover_cancel(QObj* h) { set_bool(h, HH_HOVERED, false); }
static const HndVt hover_vt = {.cancel = hover_cancel};
static void hover_init(QObj* o) { ((Hnd*) o)->vt = &hover_vt; }
static TypeDef t_hoverh = {.name = "HoverHandler", .module = "QtQuick", .super = &t_handler, .size = sizeof(Hnd), .nslots = HH_NSLOTS, PROPS(hh_props), .init = hover_init};

// WheelHandler
enum { WH_ORIENT = PH_NSLOTS, WH_PROPERTY, WH_ROT, WH_RSCALE, WH_INVERT, WH_TSCALE, WH_TTRANS, WH_BLOCKING, WH_TIMEOUT, WH_NSLOTS };
static int s_hwheel;
static bool wh_wheel(QObj* h, PtrEvent* e) {
	bool horiz = h->v[WH_ORIENT].i == 1;
	double a = horiz ? e->ax : e->ay;
	if (!mods_ok(h, e->mods) || (a == 0 && e->px == 0 && e->py == 0)) return false;
	if (a == 0) return false;
	hnd_point(h, e);
	double step = a / 8 * h->v[WH_RSCALE].d;
	set_real(h, WH_ROT, h->v[WH_ROT].d + step);
	if (!obj_alive(h)) return true;
	QObj* t = hnd_target(h);
	const char* prop = str_c(h->v[WH_PROPERTY].s);
	if (*prop && t) {
		JSValue v = obj_get(t, prop);
		obj_set(t, prop, JS_NewNumber(js, js_num(v) + step));
		JS_FreeValue(js, v);
	}
	bool took = !sig_connected(h, s_hwheel) ? *prop != 0 : emit_wheel(h, s_hwheel, e);
	return took && !(obj_alive(h) && !h->v[WH_BLOCKING].b);
}
static const HndVt wheel_vt = {.wheel = wh_wheel};
static void wh_init(QObj* o) { ((Hnd*) o)->vt = &wheel_vt, o->v[PH_ID].i = -1; }
static const PropDef wh_props[] = {{WH_ORIENT, "orientation", T_INT, .def = 2}, {WH_PROPERTY, "property", T_STR}, {WH_ROT, "rotation", T_REAL}, {WH_RSCALE, "rotationScale", T_REAL, .def = 1}, {WH_INVERT, "invertible", T_BOOL, .def = 1}, {WH_TSCALE, "targetScaleMultiplier", T_REAL, .def = 1.189207115002721}, {WH_TTRANS, "targetTransformAroundCursor", T_BOOL, .def = 1}, {WH_BLOCKING, "blocking", T_BOOL, .def = 1}, {WH_TIMEOUT, "activeTimeout", T_REAL, .def = .1}};
static const SigDef wh_sigs[] = {{"wheel", "event"}};
static TypeDef t_wheelh = {.name = "WheelHandler", .module = "QtQuick", .super = &t_handler, .size = sizeof(Hnd), .nslots = WH_NSLOTS, PROPS(wh_props), SIGS(wh_sigs), .init = wh_init};

// DragHandler, PointHandler
enum { DH_XE = PH_NSLOTS, DH_XMIN, DH_XMAX, DH_YE, DH_YMIN, DH_YMAX, DH_TX, DH_TY, DH_PTX, DH_PTY, DH_SNAP, DH_CX, DH_XA = DH_CX + PH_NSLOTS - PH_PX, DH_YA, DH_TRX, DH_TRY, DH_MINP, DH_MAXP, DH_NSLOTS };
static int s_translation;
static bool drag_press(QObj* h, PtrEvent* e) {
	Hnd* d = (Hnd*) h;
	if (!(h->v[PH_BUTTONS].i & e->button) || !mods_ok(h, e->mods)) return false;
	d->wx = e->wx, d->wy = e->wy;
	QObj* t = hnd_target(h);
	if (t && as_item(t)) d->tx = t->v[IT_X].d, d->ty = t->v[IT_Y].d;
	hnd_point(h, e);
	if (obj_alive(h)) hnd_pressed(h, e);
	return false;
}
static bool holds_on(const Item* g) { return g->o.type == &t_mousearea && (g->o.v[MA_PREVENT].b || g->o.v[MA_DACTIVE].b); }
static void drag_move(QObj* h, PtrEvent* e) {
	Hnd* d = (Hnd*) h;
	const Val* v = h->v;
	double dx = v[DH_XE].b ? e->wx - d->wx : 0, dy = v[DH_YE].b ? e->wy - d->wy : 0, th = v[PH_THRESH].i;
	hnd_point(h, e);
	if (!obj_alive(h)) return;
	if (!v[PH_ACTIVE].b) {
		if (fabs(dx) <= th && fabs(dy) <= th) return;
		WinInput* w = d->item ? input_of(d->item) : NULL;
		if (w && w->grab && (!(v[PH_PERM].i & 4) || holds_on(w->grab))) return; // 4: CanTakeOverFromItems
		if (w && w->grab) { // take over from items such as a MouseArea underneath
			Item* g = w->grab;
			w->grab = NULL;
			if (g->vt->cancel) g->vt->cancel(g);
		}
		for (int i = 0; w && i < w->passive.n; i++) {
			QObj* o = w->passive.d[i];
			if (o && o != h && ((Hnd*) o)->vt->cancel) ((Hnd*) o)->vt->cancel(o);
		}
		if (!obj_alive(h)) return;
		set_bool(h, PH_ACTIVE, true);
	}
	QObj* t = d->button == -1 ? NULL : hnd_target(h); // see ph_target
	if (t && as_item(t)) {
		if (v[DH_XE].b) set_real(t, IT_X, CLAMP(d->tx + dx, v[DH_XMIN].d, v[DH_XMAX].d));
		if (v[DH_YE].b && obj_alive(t)) set_real(t, IT_Y, CLAMP(d->ty + dy, v[DH_YMIN].d, v[DH_YMAX].d));
	}
	if (!obj_alive(h)) return;
	const struct { int slot; double v; } to[] = {{DH_TX, dx}, {DH_TY, dy}, {DH_TRX, dx}, {DH_TRY, dy}, {DH_XA, dx}, {DH_YA, dy}};
	group_begin();
	for (int i = 0; i < LEN(to) && obj_alive(h); i++) set_real(h, to[i].slot, to[i].v);
	for (int i = 0; i < PH_PDEV - PH_PX && obj_alive(h); i++) set_val(h, DH_CX + i, h->v[PH_PX + i]);
	group_end();
	if (!obj_alive(h)) return;
	JSValue p = xy(dx, dy);
	emit(h, s_translation, 1, (JSValueConst*) &p);
	JS_FreeValue(js, p);
}
static void drag_release(QObj* h, PtrEvent* e) {
	group_begin();
	set_real(h, DH_PTX, h->v[DH_PTX].d + h->v[DH_TX].d);
	set_real(h, DH_PTY, h->v[DH_PTY].d + h->v[DH_TY].d);
	group_end();
	if (obj_alive(h)) set_bool(h, PH_ACTIVE, false);
}
static void drag_cancel(QObj* h) { set_bool(h, PH_ACTIVE, false); }
static const HndVt drag_vt = {.press = drag_press, .move = drag_move, .release = drag_release, .cancel = drag_cancel};
static void drag_init(QObj* o) { ((Hnd*) o)->vt = &drag_vt; }
#define INF INFINITY
static const PropDef dh_props[] = {{DH_XE, "xAxis.enabled", T_BOOL, .def = 1}, {DH_XMIN, "xAxis.minimum", T_REAL, .def = -INF}, {DH_XMAX, "xAxis.maximum", T_REAL, .def = INF}, {DH_YE, "yAxis.enabled", T_BOOL, .def = 1}, {DH_YMIN, "yAxis.minimum", T_REAL, .def = -INF}, {DH_YMAX, "yAxis.maximum", T_REAL, .def = INF},
    PT(DH_TX, "activeTranslation.x"), PT(DH_TY, "activeTranslation.y"), {DH_PTX, "persistentTranslation.x", T_REAL}, {DH_PTY, "persistentTranslation.y", T_REAL}, {DH_SNAP, "snapMode", T_INT, .def = 1}, POINT_PROPS(DH_CX, "centroid", -1),
    PT(DH_XA, "xAxis.activeValue"), PT(DH_YA, "yAxis.activeValue"), PT(DH_TRX, "translation.x"), PT(DH_TRY, "translation.y"), {DH_MINP, "minimumPointCount", T_INT, .def = 1}, {DH_MAXP, "maximumPointCount", T_INT, .def = 1}};
static const EnumDef dh_enums[] = {{"NoSnap", 0}, {"SnapAuto", 1}, {"SnapIfPressedOutsideTarget", 2}, {"SnapAlways", 3}};
static const SigDef dh_sigs[] = {{"translationChanged", "delta"}};
static TypeDef t_dragh = {.name = "DragHandler", .module = "QtQuick", .super = &t_handler, .size = sizeof(Hnd), .nslots = DH_NSLOTS, PROPS(dh_props), SIGS(dh_sigs), ENUMS(dh_enums), .init = drag_init};
static bool pt_press(QObj* h, PtrEvent* e) {
	if (!(h->v[PH_BUTTONS].i & e->button)) return false;
	hnd_point(h, e);
	if (obj_alive(h)) hnd_pressed(h, e);
	if (obj_alive(h)) set_bool(h, PH_ACTIVE, true);
	return false;
}
enum { PT_TX = PH_NSLOTS, PT_TY, PT_NSLOTS };
static void pt_move(QObj* h, PtrEvent* e) {
	hnd_point(h, e);
	if (obj_alive(h)) set_real(h, PT_TX, e->wx - h->v[PH_SPX].d);
	if (obj_alive(h)) set_real(h, PT_TY, e->wy - h->v[PH_SPY].d);
}
static const PropDef pt_props[] = {PT(PT_TX, "translation.x"), PT(PT_TY, "translation.y")};
static void pt_release(QObj* h, PtrEvent* e) { set_bool(h, PH_ACTIVE, false); }
static const HndVt pt_vt = {.press = pt_press, .move = pt_move, .release = pt_release, .cancel = drag_cancel};
static void pt_init(QObj* o) { ((Hnd*) o)->vt = &pt_vt; }
// PinchHandler: loads and keeps its settings; the input layer has a single pointer, so it never activates
static bool pinch_press(QObj* h, PtrEvent* e) { return false; }
static void pinch_none(QObj* h, PtrEvent* e) {}
static const HndVt pinch_vt = {.press = pinch_press, .move = pinch_none, .release = pinch_none, .cancel = drag_cancel};
static void pinch_init(QObj* o) { ((Hnd*) o)->vt = &pinch_vt; }
enum { PI_MINS = PH_NSLOTS, PI_MAXS, PI_SCALE, PI_ASCALE, PI_PSCALE, PI_MINR, PI_MAXR, PI_ROT, PI_AROT, PI_PROT, PI_TX, PI_TY, PI_ATX, PI_ATY, PI_PTX, PI_PTY, PI_MINP, PI_MAXP, PI_AXES, PI_CX = PI_AXES + 16, PI_NSLOTS = PI_CX + PH_NSLOTS - PH_PX };
// scaleAxis and rotationAxis are other names for the scale and rotation limits
static void pinch_limit(QObj* o, int slot) {
	static const int same[][2] = {{PI_MINS, PI_AXES + 9}, {PI_MAXS, PI_AXES + 10}, {PI_MINR, PI_AXES + 13}, {PI_MAXR, PI_AXES + 14}};
	for (int i = 0; i < LEN(same); i++)
		for (int k = 0; k < 2; k++)
			if (same[i][k] == slot) set_real(o, same[i][!k], o->v[slot].d);
}
#define AXIS(i, n) {i, n ".enabled", T_BOOL, .def = 1}, {i + 1, n ".minimum", T_REAL, .def = -DBL_MAX, .changed = pinch_limit}, {i + 2, n ".maximum", T_REAL, .def = DBL_MAX, .changed = pinch_limit}, {i + 3, n ".activeValue", T_REAL, PF_RO}
static const PropDef pi_props[] = {{PI_MINS, "minimumScale", T_REAL, .def = -DBL_MAX, .changed = pinch_limit}, {PI_MAXS, "maximumScale", T_REAL, .def = DBL_MAX, .changed = pinch_limit}, {PI_SCALE, "scale", T_REAL, PF_RO, .def = 1}, {PI_ASCALE, "activeScale", T_REAL, PF_RO}, {PI_PSCALE, "persistentScale", T_REAL, .def = 1},
    {PI_MINR, "minimumRotation", T_REAL, .def = -DBL_MAX, .changed = pinch_limit}, {PI_MAXR, "maximumRotation", T_REAL, .def = DBL_MAX, .changed = pinch_limit}, {PI_ROT, "rotation", T_REAL, PF_RO}, {PI_AROT, "activeRotation", T_REAL, PF_RO}, {PI_PROT, "persistentRotation", T_REAL},
    PT(PI_TX, "translation.x"), PT(PI_TY, "translation.y"), PT(PI_ATX, "activeTranslation.x"), PT(PI_ATY, "activeTranslation.y"), {PI_PTX, "persistentTranslation.x", T_REAL}, {PI_PTY, "persistentTranslation.y", T_REAL},
    {PI_MINP, "minimumPointCount", T_INT, .def = 2}, {PI_MAXP, "maximumPointCount", T_INT, .def = 2}, AXIS(PI_AXES, "xAxis"), AXIS(PI_AXES + 4, "yAxis"), AXIS(PI_AXES + 8, "scaleAxis"), AXIS(PI_AXES + 12, "rotationAxis"), POINT_PROPS(PI_CX, "centroid", -1)};
static const SigDef pi_sigs[] = {{"updated", NULL}};
static TypeDef t_pinchh = {.name = "PinchHandler", .module = "QtQuick", .super = &t_handler, .size = sizeof(Hnd), .nslots = PI_NSLOTS, PROPS(pi_props), SIGS(pi_sigs), .init = pinch_init};
static TypeDef t_pointh = {.name = "PointHandler", .module = "QtQuick", .super = &t_handler, .size = sizeof(Hnd), .nslots = PT_NSLOTS, PROPS(pt_props), .init = pt_init};

// ---- Delivery -----------------------------------------------------------------------------------
Item* item_grabber(Win* w) {
	WinInput* i = w ? win_input_of(w) : NULL;
	return i ? i->grab : NULL;
}
static void deliver_press(WinInput* w, PtrEvent e) {
	Hits h = hits_at(w, e.wx, e.wy);
	bool taken = false; // from then on only a DragHandler hears of the press: it may take the pointer over later
	for (int i = 0; i < h.n; i++) {
		Item* it = h.d[i].it;
		if (!obj_alive(&it->o)) continue;
		e.x = h.d[i].x, e.y = h.d[i].y;
		bool stop = false;
		for (int k = it->hnd.n - 1; k >= 0 && k < it->hnd.n && !stop; k--) {
			QObj* p = it->hnd.d[k];
			if (!p->v[PH_ENABLED].b || !((Hnd*) p)->vt->press || (taken && ((Hnd*) p)->vt != &drag_vt)) continue;
			vec_push(&w->passive, p);
			if (((Hnd*) p)->vt->press(p, &e)) taken = true;
			stop = !obj_alive(&it->o);
		}
		if (stop || taken || !it->vt || !it->vt->press) continue;
		for (Item* a = it->par; a; a = a->par) { // let flickables above note where the press began
			PtrEvent q = e;
			if (a->vt && a->vt->filter && to_item(a, e.wx, e.wy, &q.x, &q.y)) a->vt->filter(a, it, &q);
		}
		if (it->vt->press(it, &e)) {
			if (obj_alive(&it->o)) w->grab = it;
			taken = true;
		}
	}
	bool blocked = e.button != 2;
	for (int i = 0; i < h.n && !blocked; i++) { // the first item with a ContextMenu, unless one above it took the press
		Item* it = h.d[i].it;
		if (!obj_alive(&it->o)) continue;
		for (int k = 0; k < it->hnd.n; k++) blocked |= it->hnd.d[k]->v[PH_ENABLED].b && ((Hnd*) it->hnd.d[k])->vt == &tap_vt && it->hnd.d[k]->v[PH_BUTTONS].i & e.button;
		blocked = blocked || context_menu(it, h.d[i].x, h.d[i].y) || w->grab == it;
	}
	hits_free(&h);
}
static void to_grabber(WinInput* w, PtrEvent e) {
	Item* g = w->grab;
	if (!g) return;
	if (e.kind == 1 && !holds_on(g))
		for (Item* a = g->par; a; a = a->par) {
			PtrEvent q = e;
			if (a->vt && a->vt->filter && to_item(a, e.wx, e.wy, &q.x, &q.y) && a->vt->filter(a, g, &q)) {
				if (w->grab == g) w->grab = NULL;
				if (g->vt->cancel) g->vt->cancel(g);
				w->grab = a;
				for (int i = 0; i < w->passive.n; i++) {
					QObj* o = w->passive.d[i];
					if (o && ((Hnd*) o)->vt->cancel) ((Hnd*) o)->vt->cancel(o);
				}
				return;
			}
		}
	obj_ref(&g->o);
	to_item(g, e.wx, e.wy, &e.x, &e.y);
	if (e.kind == 1 && g->vt->move) g->vt->move(g, &e);
	else if (e.kind == 2) {
		if (g->vt->release) g->vt->release(g, &e);
		if (w->grab == g && !w->buttons) w->grab = NULL;
	}
	obj_unref(&g->o);
}
static void to_passive(WinInput* w, PtrEvent e) {
	for (int i = 0; i < w->passive.n; i++) {
		QObj* o = w->passive.d[i];
		if (!o) continue;
		Hnd* h = (Hnd*) o;
		if (h->item) to_item(h->item, e.wx, e.wy, &e.x, &e.y);
		void (*f)(QObj*, PtrEvent*) = e.kind == 1 ? h->vt->move : h->vt->release;
		if (f) f(o, &e);
	}
	if (e.kind == 2 && !w->buttons) w->passive.n = 0;
}
static bool has_item(Item* const* d, int n, Item* it) {
	for (int i = 0; i < n; i++)
		if (d[i] == it) return true;
	return false;
}
static void hover_update(WinInput* w, bool inside) {
	PtrEvent e = {.kind = 1, .wx = w->x, .wy = w->y, .buttons = w->buttons, .mods = wl_modifiers(), .time = now_ms()};
	Hits h = {0};
	if (inside) h = hits_at(w, w->x, w->y);
	Vec(Item*) now = {0};
	Vec(QObj*) hh = {0};
	int cursor = -1;
	bool blocked = false;
	for (int i = 0; i < h.n; i++) {
		Item* it = h.d[i].it;
		int c = -1;
		for (int k = 0; k < it->hnd.n && !blocked; k++) {
			QObj* p = it->hnd.d[k];
			if (!p->v[PH_ENABLED].b) continue;
			if (((Hnd*) p)->has_cursor) c = p->v[PH_CURSOR].i;
			if (p->type == &t_hoverh) {
				vec_push(&hh, p);
				if (p->v[HH_BLOCKING].b) blocked = true;
			}
		}
		if (c < 0 && it->vt && it->vt->cursor) c = it->vt->cursor(it);
		if (cursor < 0) cursor = c;
		// Only the topmost hover-enabled item reacts, together with those it is nested in.
		if (it->wants_hover && !blocked) {
			bool ok = !now.n;
			for (Item* a = now.n ? now.d[0]->par : NULL; a && !ok; a = a->par) ok = a == it;
			if (ok) vec_push(&now, it);
		}
	}
	for (int i = 0; i < w->hov.n; i++) {
		Item* it = w->hov.d[i];
		if (it && !has_item(now.d, now.n, it)) {
			w->hov.d[i] = NULL;
			it->hovered = false;
			if (it->vt->hover) it->vt->hover(it, &e, -1);
		}
	}
	for (int i = 0; i < w->hovh.n; i++) {
		QObj* p = w->hovh.d[i];
		if (p && !has_item((Item**) hh.d, hh.n, (Item*) p)) {
			w->hovh.d[i] = NULL;
			set_bool(p, HH_HOVERED, false);
		}
	}
	for (int i = 0; i < now.n; i++) obj_ref(&now.d[i]->o);
	for (int i = 0; i < hh.n; i++) obj_ref(hh.d[i]);
	w->hov.n = w->hovh.n = 0;
	for (int i = 0; i < now.n; i++) vec_push(&w->hov, now.d[i]); // before calling out, so removals are seen
	for (int i = 0; i < hh.n; i++) vec_push(&w->hovh, hh.d[i]);
	for (int i = 0; i < now.n; i++) {
		Item* it = now.d[i];
		if (obj_alive(&it->o) && w->grab != it) {
			to_item(it, w->x, w->y, &e.x, &e.y);
			int phase = it->hovered ? 0 : 1;
			it->hovered = true;
			if (it->vt->hover) it->vt->hover(it, &e, phase);
		} else if (obj_alive(&it->o)) it->hovered = true;
		obj_unref(&it->o);
	}
	for (int i = 0; i < hh.n; i++) {
		QObj* p = hh.d[i];
		if (obj_alive(p) && ((Hnd*) p)->item) {
			to_item(((Hnd*) p)->item, w->x, w->y, &e.x, &e.y);
			hnd_point(p, &e);
			if (obj_alive(p)) set_bool(p, HH_HOVERED, true);
		}
		obj_unref(p);
	}
	vec_free(&now);
	vec_free(&hh);
	hits_free(&h);
	if (!w->grab && inside && w->win) {
		if (cursor < 0) cursor = 0;
		if (cursor != w->cursor) win_set_cursor(w->win, w->cursor = cursor);
	}
}
static bool deliver_wheel(WinInput* w, PtrEvent e) {
	Hits h = hits_at(w, e.wx, e.wy);
	bool done = false;
	for (int i = 0; i < h.n && !done; i++) {
		Item* it = h.d[i].it;
		if (!obj_alive(&it->o)) continue;
		e.x = h.d[i].x, e.y = h.d[i].y;
		for (int k = it->hnd.n - 1; k >= 0 && k < it->hnd.n && !done; k--) {
			QObj* p = it->hnd.d[k];
			if (p->v[PH_ENABLED].b && ((Hnd*) p)->vt->wheel) done = ((Hnd*) p)->vt->wheel(p, &e) || !obj_alive(&it->o);
		}
		if (!done && it->vt && it->vt->wheel) done = it->vt->wheel(it, &e);
	}
	hits_free(&h);
	return done;
}
static void pointer(WinInput* w, int kind, double x, double y, int button, double ax, double ay, double px, double py, bool inverted, double time, bool touch) {
	if (kind == 4) {
		if (!w->buttons) {
			w->inside = false;
			hover_update(w, false);
		}
		return;
	}
	PtrEvent e = {.kind = kind, .wx = x, .wy = y, .button = button, .mods = wl_modifiers(), .ax = ax, .ay = ay, .px = px, .py = py, .inverted = inverted, .touch = touch, .time = time, .clicks = 1};
	w->x = x, w->y = y;
	w->inside = true;
	switch (kind) {
	case 0:
		w->clicks = w->last_button == button && time - w->last_press < DOUBLE_MS && fabs(x - w->press_x) < 5 && fabs(y - w->press_y) < 5 ? w->clicks % 2 + 1 : 1;
		e.clicks = w->clicks;
		w->last_button = button, w->last_press = time, w->press_x = x, w->press_y = y;
		hover_update(w, true);
		w->buttons |= button;
		e.buttons = w->buttons;
		if (w->grab) { // further buttons go to the grabber
			to_item(w->grab, x, y, &e.x, &e.y);
			if (w->grab->vt->press) w->grab->vt->press(w->grab, &e);
		} else deliver_press(w, e);
		break;
	case 1:
		e.buttons = w->buttons;
		if (w->buttons) {
			to_passive(w, e);
			to_grabber(w, e);
		}
		hover_update(w, true);
		break;
	case 2:
		w->buttons &= ~button;
		e.buttons = w->buttons;
		to_grabber(w, e);
		to_passive(w, e);
		if (touch) w->inside = false;
		hover_update(w, !touch);
		break;
	case 3:
		e.buttons = w->buttons;
		deliver_wheel(w, e);
		break;
	}
}
void win_pointer(WinInput* w, int kind, double x, double y, int button, double ax, double ay, double px, double py, bool inverted, double time, bool touch) {
	delivering++;
	pointer(w, kind, x, y, button, ax, ay, px, py, inverted, time, touch);
	deliver_end();
}
static void refresh_later(void* ud) {
	WinInput* w = ud;
	delivering++;
	if (w->inside) hover_update(w, true);
	deliver_end();
}
void win_hover_refresh(WinInput* w) {
	if (!w->inside) return;
	loop_defer_cancel(refresh_later, w);
	loop_defer(refresh_later, w);
}

// ---- Focus ----------------------------------------------------------------------------------------
static Item* scope_of(Item* it) { // the focus scope an item belongs to: an ancestor scope or the tree's root
	Item* p = it->par;
	if (!p) return NULL;
	while (p->par && !p->focus_scope) p = p->par;
	return p;
}
static Item* focus_target(const WinInput* w) { // as in Qt an invisible item keeps the focus, a disabled one does not
	Item* f = w->root;
	while (f->subfocus && f->subfocus->o.v[IT_ENABLED].b) {
		f = f->subfocus;
		if (!f->focus_scope) break;
	}
	return f;
}
void (*win_focus_moved)(Item* root);
static void focus_tell(WinInput* w) {
	Item* f = focus_target(w);
	if (f == w->told) return;
	w->told = f;
	if (win_focus_moved) win_focus_moved(w->root);
}
static void focus_apply(WinInput* w) {
	Item *f = w->active ? focus_target(w) : NULL, *old = w->focus;
	if (f == old) return focus_tell(w);
	delivering++;
	w->focus = f;
	Vec(Item*) up = {0}; // handlers run in between: the chains are held and may be out of date afterwards
	for (Item* i = old; i; i = i->par) vec_push(&up, (Item*) obj_ref(&i->o));
	int n = up.n;
	for (Item* i = f; i; i = i->par)
		if (i == f || i->focus_scope) vec_push(&up, (Item*) obj_ref(&i->o));
	focus_tell(w);
	for (int j = 0; j < up.n; j++) { // scopes on the way are active too
		Item* i = up.d[j];
		bool on = false;
		for (Item* k = w->focus; k && !on; k = k->par) on = k == i && (k == w->focus || k->focus_scope);
		if (obj_alive(&i->o) && on == (j >= n) && i->o.v[IT_ACTIVEFOCUS].b != on) {
			set_bool(&i->o, IT_ACTIVEFOCUS, on);
			if (obj_alive(&i->o) && i->vt && i->vt->focus) i->vt->focus(i, on);
		}
		obj_unref(&i->o);
	}
	vec_free(&up);
	deliver_end();
}
void item_focus_changed(Item* it) {
	Item* s = scope_of(it);
	if (!s) {
		WinInput* w = input_of(it);
		if (w) focus_apply(w);
		return;
	}
	if (it->o.v[IT_FOCUS].b) {
		Item* prev = s->subfocus;
		s->subfocus = it;
		if (prev && prev != it) set_bool(&prev->o, IT_FOCUS, false);
	} else if (s->subfocus == it) s->subfocus = NULL;
	WinInput* w = input_of(it);
	if (w) focus_apply(w);
}
void input_attached(Item* it) {
	Item *f = it->o.v[IT_FOCUS].b ? it : NULL, *s = scope_of(it);
	if (!it->focus_scope && it->subfocus) { // `it` was the root of its own tree
		if (!f) f = it->subfocus;
		it->subfocus = NULL;
	}
	if (f && s) {
		if (!s->subfocus) s->subfocus = f;
		else if (s->subfocus != f) set_bool(&f->o, IT_FOCUS, false);
	}
	WinInput* w = input_of(it);
	if (w) {
		focus_apply(w);
		win_hover_refresh(w);
	}
}
void item_force_focus(Item* it, int reason) {
	set_bool(&it->o, IT_FOCUS, true);
	for (Item* p = it->par; p && obj_alive(&p->o); p = p->par)
		if (p->focus_scope) set_bool(&p->o, IT_FOCUS, true);
}
static bool is_within(Item* it, Item* top) {
	for (; it; it = it->par)
		if (it == top) return true;
	return false;
}
void input_detach(Item* it) { // its scope forgets the focus inside `it`, which keeps it until input_attached()
	Item* s = scope_of(it);
	if (!s || !s->subfocus || !is_within(s->subfocus, it)) return;
	Item* f = s->subfocus;
	s->subfocus = NULL;
	bool leaving = it->o.fl & OF_DESTROYING;
	if (f != it && !it->focus_scope && !leaving) it->subfocus = f;
	WinInput* w = input_of(s);
	if (!w) return;
	if (leaving) focus_tell(w); // the chain above still has the active focus
	else focus_apply(w);
}
void input_item_gone(Item* it) {
	bool leaving = it->o.fl & OF_DESTROYING;
	for (WinInput* w = inputs; w; w = w->next) {
		if (w->grab && is_within(w->grab, it)) {
			Item* g = w->grab;
			w->grab = NULL;
			if (!(g->o.fl & OF_DESTROYING) && g->vt->cancel) g->vt->cancel(g);
		}
		for (int i = 0; i < w->hov.n; i++) {
			Item* h = w->hov.d[i];
			if (!h || !is_within(h, it)) continue;
			w->hov.d[i] = NULL;
			h->hovered = false;
			if (!(h->o.fl & OF_DESTROYING) && h->vt->hover) h->vt->hover(h, &(PtrEvent) {0}, -1);
		}
		for (int i = 0; i < w->hovh.n; i++) {
			QObj* h = w->hovh.d[i];
			if (!h || !((Hnd*) h)->item || !is_within(((Hnd*) h)->item, it)) continue;
			w->hovh.d[i] = NULL;
			if (!(h->fl & OF_DESTROYING)) set_bool(h, HH_HOVERED, false);
		}
		if (leaving && w->focus == it) w->focus = NULL;
		if (leaving && w->told == it) w->told = NULL;
		if (w->focus && is_within(w->focus, it)) focus_apply(w);
		if (is_within(it, w->root)) win_hover_refresh(w);
	}
	if (leaving) input_detach(it);
}
typedef Vec(Item*) ItemList;
static void tab_collect(Item* it, ItemList* out) {
	if (!item_visible(it) || !it->o.v[IT_ENABLED].b) return;
	if (it->o.v[IT_TABFOCUS].b) vec_push(out, it);
	for (int i = 0; i < it->nch; i++) tab_collect(it->ch[i], out);
}
static Item* next_focus(Item* from, bool fwd) {
	ItemList l = {0};
	tab_collect(item_root(from), &l);
	Item* r = NULL;
	int at = -1;
	for (int i = 0; i < l.n; i++)
		if (l.d[i] == from) at = i;
	if (l.n) r = l.d[at < 0 ? (fwd ? 0 : l.n - 1) : (at + (fwd ? 1 : l.n - 1)) % l.n];
	vec_free(&l);
	return r;
}
JSValue item_next_focus(QObj* o, int argc, JSValueConst* argv) {
	Item* n = next_focus((Item*) o, !argc || JS_ToBool(js, argv[0]) > 0);
	return obj_js(n ? &n->o : o);
}
Item* win_focus_item(WinInput* w) { return focus_target(w); }
bool win_is_active(WinInput* w) { return w->active; }
void win_focus(WinInput* w, bool in) {
	w->active = in;
	focus_apply(w);
}

// ---- Keys -------------------------------------------------------------------------------------------
enum { KS_ENABLED, KS_PRIO, KS_FORWARD, KS_NSLOTS };
static const struct { int key; const char* sig; } key_sigs[] = {{0x01000012, "leftPressed"}, {0x01000014, "rightPressed"}, {0x01000013, "upPressed"}, {0x01000015, "downPressed"}, {0x01000001, "tabPressed"}, {0x01000002, "backtabPressed"}, {0x01000000, "escapePressed"}, {0x01000004, "returnPressed"}, {0x01000005, "enterPressed"},
    {0x01000007, "deletePressed"}, {0x20, "spacePressed"}, {'*', "asteriskPressed"}, {'#', "numberSignPressed"}, {0x01000061, "backPressed"}, {0x01000055, "menuPressed"}, {0x01000072, "volumeUpPressed"}, {0x01000070, "volumeDownPressed"}, {0x01020001, "cancelPressed"},
    {'0', "digit0Pressed"}, {'1', "digit1Pressed"}, {'2', "digit2Pressed"}, {'3', "digit3Pressed"}, {'4', "digit4Pressed"}, {'5', "digit5Pressed"}, {'6', "digit6Pressed"}, {'7', "digit7Pressed"}, {'8', "digit8Pressed"}, {'9', "digit9Pressed"}};
static const PropDef ks_props[] = {{KS_ENABLED, "enabled", T_BOOL, .def = 1}, {KS_PRIO, "priority", T_INT}, {KS_FORWARD, "forwardTo", T_LIST}};
#define EV "event"
static const SigDef ks_sigs[] = {{"pressed", EV}, {"released", EV}, {"shortcutOverride", EV}, {"leftPressed", EV}, {"rightPressed", EV}, {"upPressed", EV}, {"downPressed", EV}, {"tabPressed", EV}, {"backtabPressed", EV}, {"escapePressed", EV}, {"returnPressed", EV}, {"enterPressed", EV}, {"deletePressed", EV}, {"spacePressed", EV},
    {"asteriskPressed", EV}, {"numberSignPressed", EV}, {"backPressed", EV}, {"menuPressed", EV}, {"volumeUpPressed", EV}, {"volumeDownPressed", EV}, {"cancelPressed", EV}, {"digit0Pressed", EV}, {"digit1Pressed", EV}, {"digit2Pressed", EV}, {"digit3Pressed", EV}, {"digit4Pressed", EV}, {"digit5Pressed", EV}, {"digit6Pressed", EV},
    {"digit7Pressed", EV}, {"digit8Pressed", EV}, {"digit9Pressed", EV}};
static const EnumDef ks_enums[] = {{"BeforeItem", 0}, {"AfterItem", 1}};
static TypeDef t_keys_att = {.name = "KeysAttached", .size = sizeof(QObj), .nslots = KS_NSLOTS, PROPS(ks_props), SIGS(ks_sigs), .fl = TF_ATTACHED_ONLY};
static TypeDef t_keys = {.name = "Keys", .module = "QtQuick", .size = sizeof(QObj), ENUMS(ks_enums), .fl = TF_UNCREATABLE, .attached = &t_keys_att};
enum { KN_LEFT, KN_RIGHT, KN_UP, KN_DOWN, KN_TAB, KN_BACKTAB, KN_PRIO, KN_NSLOTS };
static const PropDef kn_props[] = {{KN_LEFT, "left", T_OBJ}, {KN_RIGHT, "right", T_OBJ}, {KN_UP, "up", T_OBJ}, {KN_DOWN, "down", T_OBJ}, {KN_TAB, "tab", T_OBJ}, {KN_BACKTAB, "backtab", T_OBJ}, {KN_PRIO, "priority", T_INT}};
static TypeDef t_keynav_att = {.name = "KeyNavigationAttached", .size = sizeof(QObj), .nslots = KN_NSLOTS, PROPS(kn_props), .fl = TF_ATTACHED_ONLY};
static TypeDef t_keynav = {.name = "KeyNavigation", .module = "QtQuick", .size = sizeof(QObj), .fl = TF_UNCREATABLE, .attached = &t_keynav_att};

static JSValue key_js(const KeyEvent* e, bool accepted) {
	JSValue o = JS_NewObject(js);
	js_set(o, "key", JS_NewInt32(js, e->key));
	js_set(o, "text", js_str(e->text));
	js_set(o, "modifiers", JS_NewInt32(js, e->mods));
	js_set(o, "isAutoRepeat", JS_NewBool(js, e->repeat));
	js_set(o, "count", JS_NewInt32(js, 1));
	js_set(o, "nativeScanCode", JS_NewInt32(js, (int) e->scan));
	js_set(o, "accepted", JS_NewBool(js, accepted));
	return o;
}
static bool emit_key(QObj* k, int sig, const KeyEvent* e, bool accepted) {
	JSValue o = key_js(e, accepted);
	emit(k, sig, 1, (JSValueConst*) &o);
	accepted = js_flag(o, "accepted");
	JS_FreeValue(js, o);
	return accepted;
}
static bool item_key(Item* it, KeyEvent* e, int depth);
static bool keys_deliver(Item* it, KeyEvent* e, int prio, int depth) {
	QObj* k = attached_get(&it->o, &t_keys, false);
	if (!k || !k->v[KS_ENABLED].b || k->v[KS_PRIO].i != prio) return false;
	const ObjList* f = k->v[KS_FORWARD].l;
	for (int i = 0; f && i < f->n && depth < 8; i++)
		if (obj_alive(f->d[i]) && as_item(f->d[i]) && item_key((Item*) f->d[i], e, depth + 1)) return true;
	if (!obj_alive(k)) return true;
	if (e->down) {
		for (int i = 0; i < LEN(key_sigs); i++) {
			if (key_sigs[i].key != e->key) continue;
			int s = sig_find(k, key_sigs[i].sig);
			if (sig_connected(k, s) && emit_key(k, s, e, true)) return true;
			break;
		}
	}
	if (!obj_alive(k)) return true;
	int s = sig_find(k, e->down ? "pressed" : "released");
	return sig_connected(k, s) && emit_key(k, s, e, false);
}
static bool keynav(Item* it, const KeyEvent* e) {
	if (!e->down || e->mods & ~(MOD_KEYPAD | MOD_SHIFT)) return false;
	static const int map[] = {0x01000012, 0x01000014, 0x01000013, 0x01000015, 0x01000001, 0x01000002};
	QObj* k = attached_get(&it->o, &t_keynav, false);
	for (int i = 0; k && i < LEN(map); i++) {
		QObj* t = map[i] == e->key ? slot_obj(k, i) : NULL;
		if (t && as_item(t)) return item_force_focus((Item*) t, 1), true;
	}
	return false;
}
static bool item_key(Item* it, KeyEvent* e, int depth) {
	if (keys_deliver(it, e, 0, depth)) return true;
	if (!obj_alive(&it->o)) return true;
	if (keynav(it, e)) return true;
	if (it->vt && it->vt->key && it->vt->key(it, e)) return true;
	return obj_alive(&it->o) && keys_deliver(it, e, 1, depth);
}

// ---- Shortcut -----------------------------------------------------------------------------------------
enum { SC_SEQ, SC_SEQS, SC_ENABLED, SC_CONTEXT, SC_REPEAT, SC_NATIVE, SC_PORTABLE, SC_NSLOTS };
static int s_activated;
static const struct { const char* n; int k; } key_names[] = {{"esc", 0x01000000}, {"escape", 0x01000000}, {"tab", 0x01000001}, {"backtab", 0x01000002}, {"backspace", 0x01000003}, {"return", 0x01000004}, {"enter", 0x01000005}, {"ins", 0x01000006}, {"insert", 0x01000006}, {"del", 0x01000007}, {"delete", 0x01000007}, {"pause", 0x01000008}, {"print", 0x01000009},
    {"home", 0x01000010}, {"end", 0x01000011}, {"left", 0x01000012}, {"up", 0x01000013}, {"right", 0x01000014}, {"down", 0x01000015}, {"pgup", 0x01000016}, {"pageup", 0x01000016}, {"pgdown", 0x01000017}, {"pagedown", 0x01000017}, {"space", 0x20}, {"menu", 0x01000055}, {"plus", '+'}};
static bool parse_combo(const char* s, int* key, int* mods) {
	char b[96];
	snprintf(b, sizeof b, "%s", s);
	*mods = 0;
	*key = 0;
	char* p = b;
	while (*p == ' ') p++;
	for (char* plus; (plus = strchr(p + (*p == '+'), '+')); p = plus + 1) {
		*plus = 0;
		if (!strcasecmp(p, "ctrl") || !strcasecmp(p, "control")) *mods |= MOD_CTRL;
		else if (!strcasecmp(p, "shift")) *mods |= MOD_SHIFT;
		else if (!strcasecmp(p, "alt")) *mods |= MOD_ALT;
		else if (!strcasecmp(p, "meta") || !strcasecmp(p, "super")) *mods |= MOD_META;
		else return false;
	}
	size_t n = strcspn(p, ", ");
	p[n] = 0;
	if (n == 1) return *key = toupper((unsigned char) *p), true;
	for (int i = 0; i < LEN(key_names); i++)
		if (!strcasecmp(p, key_names[i].n)) return *key = key_names[i].k, true;
	if ((*p == 'f' || *p == 'F') && isdigit((unsigned char) p[1])) return *key = 0x01000030 + atoi(p + 1) - 1, true;
	return false;
}
static const struct { int std; const char* seq; } std_keys[] = {
    {1, "F1"}, {3, "Ctrl+O"}, {4, "Ctrl+W"}, {5, "Ctrl+S"}, {6, "Ctrl+N"}, {7, "Delete"}, {8, "Ctrl+X"}, {9, "Ctrl+C"}, {10, "Ctrl+V"}, {11, "Ctrl+Z"}, {12, "Ctrl+Shift+Z"}, {13, "Alt+Left"}, {14, "Alt+Right"}, {15, "F5"},
    {16, "Ctrl++"}, {17, "Ctrl+-"}, {22, "Ctrl+F"}, {26, "Ctrl+A"}, {65, "Ctrl+Q"}, {69, "Escape"}, {2, "Shift+F1"}, {18, "Ctrl+P"}, {19, "Ctrl+T"}, {20, "Ctrl+Tab"}, {21, "Ctrl+Shift+Backtab"}, {23, "F3"},
    {24, "Shift+F3"}, {25, "Ctrl+H"}, {27, "Ctrl+B"}, {28, "Ctrl+I"}, {29, "Ctrl+U"}, {30, "Right"}, {31, "Left"}, {32, "Ctrl+Right"}, {33, "Ctrl+Left"}, {34, "Down"}, {35, "Up"}, {36, "PgDown"}, {37, "PgUp"},
    {38, "Home"}, {39, "End"}, {42, "Ctrl+Home"}, {43, "Ctrl+End"}, {44, "Shift+Right"}, {45, "Shift+Left"}, {46, "Ctrl+Shift+Right"}, {47, "Ctrl+Shift+Left"}, {48, "Shift+Down"}, {49, "Shift+Up"}, {50, "Shift+PgDown"},
    {51, "Shift+PgUp"}, {52, "Shift+Home"}, {53, "Shift+End"}, {56, "Ctrl+Shift+Home"}, {57, "Ctrl+Shift+End"}, {58, "Ctrl+Backspace"}, {59, "Ctrl+Del"}, {61, "Enter"}, {62, "Shift+Enter"}, {63, "Ctrl+Shift+S"},
    {66, "F11"}, {70, "Esc"}};
static const EnumDef std_enums[] = {
    {"UnknownKey", 0}, {"HelpContents", 1}, {"WhatsThis", 2}, {"Open", 3}, {"Close", 4}, {"Save", 5}, {"New", 6}, {"Delete", 7}, {"Cut", 8}, {"Copy", 9}, {"Paste", 10}, {"Undo", 11}, {"Redo", 12}, {"Back", 13},
    {"Forward", 14}, {"Refresh", 15}, {"ZoomIn", 16}, {"ZoomOut", 17}, {"Print", 18}, {"AddTab", 19}, {"NextChild", 20}, {"PreviousChild", 21}, {"Find", 22}, {"FindNext", 23}, {"FindPrevious", 24}, {"Replace", 25},
    {"SelectAll", 26}, {"Bold", 27}, {"Italic", 28}, {"Underline", 29}, {"MoveToNextChar", 30}, {"MoveToPreviousChar", 31}, {"MoveToNextWord", 32}, {"MoveToPreviousWord", 33}, {"MoveToNextLine", 34},
    {"MoveToPreviousLine", 35}, {"MoveToNextPage", 36}, {"MoveToPreviousPage", 37}, {"MoveToStartOfLine", 38}, {"MoveToEndOfLine", 39}, {"MoveToStartOfBlock", 40}, {"MoveToEndOfBlock", 41}, {"MoveToStartOfDocument", 42},
    {"MoveToEndOfDocument", 43}, {"SelectNextChar", 44}, {"SelectPreviousChar", 45}, {"SelectNextWord", 46}, {"SelectPreviousWord", 47}, {"SelectNextLine", 48}, {"SelectPreviousLine", 49}, {"SelectNextPage", 50},
    {"SelectPreviousPage", 51}, {"SelectStartOfLine", 52}, {"SelectEndOfLine", 53}, {"SelectStartOfBlock", 54}, {"SelectEndOfBlock", 55}, {"SelectStartOfDocument", 56}, {"SelectEndOfDocument", 57},
    {"DeleteStartOfWord", 58}, {"DeleteEndOfWord", 59}, {"DeleteEndOfLine", 60}, {"InsertParagraphSeparator", 61}, {"InsertLineSeparator", 62}, {"SaveAs", 63}, {"Preferences", 64}, {"Quit", 65}, {"FullScreen", 66},
    {"Deselect", 67}, {"DeleteCompleteLine", 68}, {"Backspace", 69}, {"Cancel", 70}};
static char* seq_str(JSValueConst v) { // malloc'd; NULL when there is none
	if (JS_IsNumber(v)) {
		for (int i = 0; i < LEN(std_keys); i++)
			if (std_keys[i].std == js_int(v)) return xstrdup(std_keys[i].seq);
		return NULL;
	}
	return JS_IsString(v) ? js_cstr(v) : NULL;
}
static void seq_text(Buf* b, const char* s) { // as QKeySequence::PortableText writes it
	static const struct { int k; const char* n; } names[] = {{0x01000000, "Esc"}, {0x01000001, "Tab"}, {0x01000002, "Backtab"}, {0x01000003, "Backspace"}, {0x01000004, "Return"}, {0x01000005, "Enter"}, {0x01000006, "Ins"}, {0x01000007, "Del"},
	    {0x01000008, "Pause"}, {0x01000009, "Print"}, {0x01000010, "Home"}, {0x01000011, "End"}, {0x01000012, "Left"}, {0x01000013, "Up"}, {0x01000014, "Right"}, {0x01000015, "Down"}, {0x01000016, "PgUp"}, {0x01000017, "PgDown"}, {0x20, "Space"}, {0x01000055, "Menu"}};
	for (int chord = 0; s && *s && chord < 4; chord++) {
		int k, m;
		const char* next = strstr(s, ", ");
		char one[96];
		snprintf(one, sizeof one, "%.*s", next ? (int) (next - s) : (int) strlen(s), s);
		if (!parse_combo(one, &k, &m)) return;
		buf_printf(b, "%s%s%s%s%s", chord ? ", " : "", m & MOD_META ? "Meta+" : "", m & MOD_CTRL ? "Ctrl+" : "", m & MOD_ALT ? "Alt+" : "", m & MOD_SHIFT ? "Shift+" : "");
		const char* n = NULL;
		for (int i = 0; i < LEN(names); i++)
			if (names[i].k == k) n = names[i].n;
		if (n) buf_printf(b, "%s", n);
		else if (k >= 0x01000030) buf_printf(b, "F%d", k - 0x01000030 + 1);
		else buf_printf(b, "%c", k);
		s = next ? next + 2 : NULL;
	}
}
static void sc_text(QObj* o, int slot) { // the text of the first sequence
	JSValueConst l = val_js(&o->v[SC_SEQS]);
	char* s = seq_str(val_js(&o->v[SC_SEQ]));
	if (!s && js_len(l) > 0) {
		JSValue x = js_at(l, 0);
		s = seq_str(x);
		JS_FreeValue(js, x);
	}
	Buf b = {0};
	seq_text(&b, s);
	free(s);
	char* t = b.n ? xstrndup(b.d, (size_t) b.n) : xstrdup("");
	buf_free(&b);
	set_str(o, SC_NATIVE, t);
	if (obj_alive(o)) set_str(o, SC_PORTABLE, t);
	free(t);
}
static bool seq_matches(JSValueConst v, const KeyEvent* e) {
	char* s = seq_str(v);
	int k, m, em = e->mods & (MOD_SHIFT | MOD_CTRL | MOD_ALT | MOD_META);
	bool ok = s && parse_combo(s, &k, &m) && (e->key == k || (k == 0x01000004 && e->key == 0x01000005) || (k == 0x01000001 && e->key == 0x01000002)) &&
	    (em == m || (em == (m | MOD_SHIFT) && k < 0x01000000 && k > 0x20 && !isalnum(k))); // symbols may need shift
	free(s);
	return ok;
}
static bool try_shortcuts(WinInput* w, const KeyEvent* e) {
	for (int i = shortcuts.n - 1; i >= 0; i--) {
		QObj* o = shortcuts.d[i];
		if (!o->v[SC_ENABLED].b || (e->repeat && !o->v[SC_REPEAT].b)) continue;
		if (o->v[SC_CONTEXT].i == 1) { // the window the shortcut is declared in
			Item* it = NULL;
			QObj* p = o->parent;
			for (; p && !(it = as_item(p)) && p != win_obj(w->win); p = p->parent) {}
			if (it ? item_win(it) != w->win : p != win_obj(w->win)) continue;
			if (it && (!item_visible(it) || !it->o.v[IT_ENABLED].b)) continue;
		}
		bool hit = seq_matches(val_js(&o->v[SC_SEQ]), e);
		JSValueConst l = val_js(&o->v[SC_SEQS]);
		for (int k = 0; !hit && k < js_len(l); k++) {
			JSValue x = js_at(l, k);
			hit = seq_matches(x, e);
			JS_FreeValue(js, x);
		}
		if (!hit) continue;
		emit0(o, s_activated);
		return true;
	}
	return false;
}
static void sc_init(QObj* o) { vec_push(&shortcuts, o); }
static void sc_destroy(QObj* o) {
	for (int i = 0; i < shortcuts.n; i++)
		if (shortcuts.d[i] == o) {
			vec_del(&shortcuts, i);
			break;
		}
	if (!shortcuts.n) vec_free(&shortcuts);
}
static const PropDef sc_props[] = {{SC_SEQ, "sequence", T_VAR, .changed = sc_text}, {SC_SEQS, "sequences", T_VAR, .changed = sc_text}, {SC_ENABLED, "enabled", T_BOOL, .def = 1}, {SC_CONTEXT, "context", T_INT, .def = 1}, {SC_REPEAT, "autoRepeat", T_BOOL, .def = 1}, {SC_NATIVE, "nativeText", T_STR, PF_RO}, {SC_PORTABLE, "portableText", T_STR, PF_RO}};
static const SigDef sc_sigs[] = {{"activated", NULL}, {"activatedAmbiguously", NULL}};
static TypeDef t_shortcut = {.name = "Shortcut", .module = "QtQuick", .size = sizeof(QObj), .nslots = SC_NSLOTS, PROPS(sc_props), SIGS(sc_sigs), .init = sc_init, .destroy = sc_destroy};

static void key(WinInput* w, KeyEvent* e) {
	Item* f = w->focus;
	bool typing = f && f->vt && f->vt->wants_text && !(e->mods & (MOD_CTRL | MOD_ALT | MOD_META)) && e->text && (unsigned char) *e->text >= 0x20 && *e->text != 0x7f;
	if (e->down && !typing && try_shortcuts(w, e)) return;
	Vec(Item*) chain = {0};
	for (Item* i = w->focus; i; i = i->par) {
		obj_ref(&i->o);
		vec_push(&chain, i);
	}
	bool done = false;
	for (int i = 0; i < chain.n; i++) {
		if (!done && obj_alive(&chain.d[i]->o)) done = item_key(chain.d[i], e, 0);
		obj_unref(&chain.d[i]->o);
	}
	if (!done && e->down && f && obj_alive(&f->o) && (e->key == 0x01000001 || e->key == 0x01000002) && !(e->mods & (MOD_CTRL | MOD_ALT | MOD_META))) {
		Item* n = next_focus(f, e->key == 0x01000001 && !(e->mods & MOD_SHIFT));
		if (n) item_force_focus(n, 1);
	}
	vec_free(&chain);
	e->accepted = done;
}
void win_key(WinInput* w, KeyEvent* e) {
	delivering++;
	key(w, e);
	deliver_end();
}
void win_text_input(WinInput* w, const char* preedit, const char* commit, int before, int after) {
	if (w->focus && w->focus->vt && w->focus->vt->text_input) w->focus->vt->text_input(w->focus, preedit, commit, before, after);
}

WinInput* win_input_new(Win* win, Item* root) {
	WinInput* w = xcalloc(1, sizeof *w);
	w->win = win;
	w->root = root;
	w->cursor = -1;
	w->next = inputs;
	inputs = w;
	root->focus_scope = true;
	return w;
}
void win_input_free(WinInput* w) {
	loop_defer_cancel(refresh_later, w);
	for (WinInput** p = &inputs; *p; p = &(*p)->next)
		if (*p == w) {
			*p = w->next;
			break;
		}
	w->win = NULL, w->root = w->grab = w->focus = NULL, w->inside = false;
	w->passive.n = w->hov.n = w->hovh.n = 0;
	w->next = gone;
	gone = w;
	delivering++;
	deliver_end();
}

// ---- Drag and DropArea: in-scene drag and drop -----------------------------------------------------------
enum { DG_ACTIVE, DG_SOURCE, DG_TARGET, DG_HSX, DG_HSY, DG_KEYS, DG_MIME, DG_ACTIONS, DG_ACTION, DG_TYPE, DG_IMG, DG_NSLOTS };
enum { DA_CONTAINS = ITEM_NSLOTS, DA_KEYS, DA_DX, DA_DY, DA_DSRC, DA_NSLOTS };
static TypeDef t_droparea;
typedef struct { QObj o; Item* over; Watch w; } DragAtt;
static JSValue drag_event(DragAtt* d, double x, double y) {
	JSValue e = xy(x, y);
	QObj* s = slot_obj(&d->o, DG_SOURCE);
	js_set(e, "source", obj_js(s ? s : d->o.parent));
	js_set(e, "keys", val_to_js(&d->o.v[DG_KEYS]));
	js_set(e, "accepted", JS_TRUE);
	js_set(e, "action", JS_NewInt32(js, 1));
	js_set(e, "proposedAction", JS_NewInt32(js, 1));
	return e;
}
static bool keys_match(JSValueConst a, JSValueConst b) {
	int n = js_len(a);
	if (!n) return true;
	bool ok = false;
	for (int i = 0; i < n && !ok; i++)
		for (int k = 0; k < js_len(b) && !ok; k++) {
			JSValue x = js_at(a, i), y = js_at(b, k);
			ok = JS_IsStrictEqual(js, x, y);
			JS_FreeValue(js, x);
			JS_FreeValue(js, y);
		}
	return ok;
}
static void drag_over(DragAtt* d, Item* t, double x, double y) {
	if (d->over && !obj_alive(&d->over->o)) obj_unref(&d->over->o), d->over = NULL;
	if (d->over != t) {
		if (d->over) {
			set_bool(&d->over->o, DA_CONTAINS, false);
			emit_name(&d->over->o, "exited", 0, NULL);
			obj_unref(&d->over->o);
		}
		d->over = t;
		if (t) {
			obj_ref(&t->o);
			JSValue e = drag_event(d, x, y);
			emit_name(&t->o, "entered", 1, (JSValueConst*) &e);
			JS_FreeValue(js, e);
			if (obj_alive(&t->o)) set_bool(&t->o, DA_CONTAINS, true);
		}
		set_obj(&d->o, DG_TARGET, t ? &t->o : NULL);
	}
	if (t && obj_alive(&t->o)) {
		QObj* s = slot_obj(&d->o, DG_SOURCE);
		set_real(&t->o, DA_DX, x);
		set_real(&t->o, DA_DY, y);
		set_obj(&t->o, DA_DSRC, s ? s : d->o.parent);
		JSValue e = drag_event(d, x, y);
		emit_name(&t->o, "positionChanged", 1, (JSValueConst*) &e);
		JS_FreeValue(js, e);
	}
}
static void drag_track(Watch* w, QObj* o, int slot) {
	DragAtt* d = container_of(w, DragAtt, w);
	Item* it = d->o.parent ? as_item(d->o.parent) : NULL;
	WinInput* wi = it ? input_of(it) : NULL;
	if (!wi || !d->o.v[DG_ACTIVE].b) return;
	double x = d->o.v[DG_HSX].d, y = d->o.v[DG_HSY].d;
	item_map(it, NULL, &x, &y);
	Hits h = hits_at(wi, x, y);
	Item* t = NULL;
	double lx = 0, ly = 0;
	for (int i = 0; i < h.n && !t; i++)
		if (h.d[i].it->o.type == &t_droparea && !is_within(h.d[i].it, it) && keys_match(val_js(&h.d[i].it->o.v[DA_KEYS]), val_js(&d->o.v[DG_KEYS]))) t = h.d[i].it, lx = h.d[i].x, ly = h.d[i].y;
	drag_over(d, t, lx, ly);
	hits_free(&h);
}
static void drag_active(QObj* o, int slot) {
	DragAtt* d = (DragAtt*) o;
	watch_clear(&d->w);
	if (o->v[DG_ACTIVE].b && o->parent) {
		d->w.fn = drag_track;
		watch_add(&d->w, o->parent, IT_X);
		watch_add(&d->w, o->parent, IT_Y);
		emit_name(o, "dragStarted", 0, NULL);
		drag_track(&d->w, o->parent, IT_X);
	} else drag_over(d, NULL, 0, 0);
}
static JSValue drag_drop(QObj* o, int argc, JSValueConst* argv) {
	DragAtt* d = (DragAtt*) o;
	Item* t = d->over && obj_alive(&d->over->o) ? d->over : NULL;
	int act = 0;
	if (t) {
		JSValue e = drag_event(d, t->o.v[DA_DX].d, t->o.v[DA_DY].d);
		emit_name(&t->o, "dropped", 1, (JSValueConst*) &e);
		act = js_flag(e, "accepted") ? 1 : 0;
		JS_FreeValue(js, e);
		if (obj_alive(&t->o)) set_bool(&t->o, DA_CONTAINS, false);
		obj_unref(&t->o);
		d->over = NULL;
	}
	if (obj_alive(o)) {
		set_obj(o, DG_TARGET, NULL);
		set_bool(o, DG_ACTIVE, false);
	}
	return JS_NewInt32(js, act);
}
static JSValue drag_cancel_m(QObj* o, int argc, JSValueConst* argv) { return set_bool(o, DG_ACTIVE, false), JS_UNDEFINED; }
static JSValue drag_start_m(QObj* o, int argc, JSValueConst* argv) { return set_bool(o, DG_ACTIVE, true), JS_UNDEFINED; }
static void dragatt_destroy(QObj* o) {
	watch_clear(&((DragAtt*) o)->w);
	if (((DragAtt*) o)->over) obj_unref(&((DragAtt*) o)->over->o);
}
static const PropDef dg_props[] = {{DG_ACTIVE, "active", T_BOOL, .changed = drag_active}, {DG_SOURCE, "source", T_OBJ}, {DG_TARGET, "target", T_OBJ, PF_RO}, {DG_HSX, "hotSpot.x", T_REAL}, {DG_HSY, "hotSpot.y", T_REAL}, {DG_KEYS, "keys", T_VAR}, {DG_MIME, "mimeData", T_VAR}, {DG_ACTIONS, "supportedActions", T_INT, .def = 7}, {DG_ACTION, "proposedAction", T_INT, .def = 2}, {DG_TYPE, "dragType", T_INT, .def = 2}, {DG_IMG, "imageSource", T_URL}};
static const SigDef dg_sigs[] = {{"dragStarted", NULL}, {"dragFinished", "dropAction"}};
static const MethodDef dg_methods[] = {{"drop", drag_drop, 0}, {"cancel", drag_cancel_m, 0}, {"start", drag_start_m, 0}, {"startDrag", drag_start_m, 0}};
static TypeDef t_drag_att = {.name = "DragAttached", .size = sizeof(DragAtt), .nslots = DG_NSLOTS, PROPS(dg_props), SIGS(dg_sigs), METHODS(dg_methods), .destroy = dragatt_destroy, .fl = TF_ATTACHED_ONLY};
static TypeDef t_drag = {.name = "Drag", .module = "QtQuick", .size = sizeof(QObj), ENUMS(drag_enums), .fl = TF_UNCREATABLE, .attached = &t_drag_att};
static const PropDef da_props[] = {{DA_CONTAINS, "containsDrag", T_BOOL, PF_RO}, {DA_KEYS, "keys", T_VAR}, {DA_DX, "drag.x", T_REAL, PF_RO}, {DA_DY, "drag.y", T_REAL, PF_RO}, {DA_DSRC, "drag.source", T_OBJ, PF_RO}};
static const SigDef da_sigs[] = {{"entered", "drag"}, {"exited", NULL}, {"positionChanged", "drag"}, {"dropped", "drop"}};
static TypeDef t_droparea = {.name = "DropArea", .module = "QtQuick", .super = &t_item, .size = sizeof(Item), .nslots = DA_NSLOTS, PROPS(da_props), SIGS(da_sigs)};

void reg_input(void) {
	TypeDef* t[] = {&t_mousearea, &t_handler, &t_taph, &t_hoverh, &t_wheelh, &t_dragh, &t_pointh, &t_keys, &t_keynav, &t_shortcut, &t_drag, &t_droparea};
	for (int i = 0; i < LEN(t); i++) type_register(t[i]);
	type_register(&t_pinchh);
	enum_register("QtQuick", "StandardKey", std_enums, LEN(std_enums));
	static const EnumDef dev[] = {{"Unknown", 0}, {"Mouse", 1}, {"TouchScreen", 2}, {"TouchPad", 4}, {"Puck", 8}, {"Stylus", 16}, {"Airbrush", 32}, {"Keyboard", 4096}, {"AllDevices", 0x7fffffff}, {"Generic", 1}, {"Finger", 2}, {"Pen", 4}, {"Eraser", 8}, {"Cursor", 16}, {"AllPointerTypes", 0x7fffffff},
		{"GrabPassive", 1}, {"UngrabPassive", 2}, {"CancelGrabPassive", 3}, {"OverrideGrabPassive", 4}, {"GrabExclusive", 16}, {"UngrabExclusive", 32}, {"CancelGrabExclusive", 48}};
	enum_register("QtQuick", "PointerDevice", dev, LEN(dev));
	QObj m = {.shape = t_mousearea.shape}, k = {.shape = t_taph.shape}, wh = {.shape = t_wheelh.shape}, sc = {.shape = t_shortcut.shape}, dh = {.shape = t_dragh.shape};
	s_canceled = sig_find(&m, "canceled"), s_clicked = sig_find(&m, "clicked"), s_dbl = sig_find(&m, "doubleClicked"), s_entered = sig_find(&m, "entered"), s_exited = sig_find(&m, "exited");
	s_poschg = sig_find(&m, "positionChanged"), s_hold = sig_find(&m, "pressAndHold"), s_pressed = sig_find(&m, "pressed"), s_released = sig_find(&m, "released"), s_wheel = sig_find(&m, "wheel");
	s_tapped = sig_find(&k, "tapped"), s_single = sig_find(&k, "singleTapped"), s_double = sig_find(&k, "doubleTapped"), s_long = sig_find(&k, "longPressed");
	s_hwheel = sig_find(&wh, "wheel"), s_activated = sig_find(&sc, "activated"), s_translation = sig_find(&dh, "translationChanged");
}
