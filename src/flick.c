// flick: Flickable. Dragging, kinetic scrolling, wheel, bounds and the visibleArea group.
#include "flick.h"
#include "loop.h"
#include "wl.h"
#include <math.h>

#define DRAG_DIST 10
#define OVERSHOOT 150 // how far a flick goes past the bounds at most
static int s_mstart, s_mend, s_fstart, s_fend, s_dstart, s_dend;
static double size_of(const Flick* f, int a) { return a ? item_h(&f->it) : item_w(&f->it); }
static double content(const Flick* f, int a) {
	double c = f->it.o.v[FL_CW + a].d;
	return c < 0 ? size_of(f, a) : c;
}
void flick_bounds(Flick* f, int a, double* lo, double* hi) {
	const Val* v = f->it.o.v;
	*lo = v[FL_OX + a].d - v[a ? FL_TM : FL_LM].d;
	*hi = v[FL_OX + a].d + content(f, a) + v[a ? FL_BM : FL_RM].d - size_of(f, a);
	if (f->extent) f->extent(f, a, lo, hi);
	if (*hi < *lo) *hi = *lo;
}
static bool can_move(Flick* f, int a) {
	int d = f->it.o.v[FL_DIR].i; // 0 auto, 1 horizontal, 2 vertical, 3 both, 12 auto if needed
	if (d == 0 || d == 12) return d == 12 ? content(f, a) > size_of(f, a) : fabs(content(f, a) - size_of(f, a)) > .01;
	return d & (a ? 2 : 1);
}
void flick_metrics(Flick* f) {
	QObj* o = &f->it.o;
	for (int a = 0; a < 2 && obj_alive(o); a++) {
		double lo, hi, pos = o->v[FL_CX + a].d, c, sz = size_of(f, a);
		flick_bounds(f, a, &lo, &hi);
		c = hi - lo + sz;
		set_bool(o, a ? FL_ATYB : FL_ATXB, pos <= lo + .01);
		if (obj_alive(o)) set_bool(o, a ? FL_ATYE : FL_ATXE, pos >= hi - .01);
		double span = c > 0 ? c : 1, at = CLAMP((pos - lo) / span, 0, 1), len = CLAMP(sz / span, 0, 1);
		if (pos < lo) at = 0, len = MAX(0, len - (lo - pos) / span);
		else if (pos > hi) len = MAX(0, len - (pos - hi) / span), at = 1 - len;
		if (obj_alive(o)) set_real(o, a ? FL_VY : FL_VX, at);
		if (obj_alive(o)) set_real(o, a ? FL_VH : FL_VW, len);
	}
}
static void body_place(Flick* f) {
	const Val* v = f->it.o.v;
	double x = v[FL_CX].d, y = v[FL_CY].d;
	if (v[FL_PIXEL].b) x = round(x), y = round(y);
	item_set_pos(f->body, -x, -y);
}
static void pos_changed(QObj* o, int slot) {
	Flick* f = (Flick*) o;
	body_place(f);
	if (f->moved && obj_alive(o)) f->moved(f);
	if (obj_alive(o)) flick_metrics(f);
}
static bool pos_set(QObj* o, int slot, const Val* v) { // a write from outside cancels the running movement on that axis
	Flick* f = (Flick*) o;
	Axis* a = &f->ax[slot - FL_CX];
	a->dur = 0;
	if (o->v[slot].d == v->d) return true;
	o->v[slot].d = v->d;
	pos_changed(o, slot);
	if (obj_alive(o)) slot_notify(o, slot);
	return true;
}
static void put(Flick* f, int a, double p) {
	QObj* o = &f->it.o;
	double lo, hi;
	flick_bounds(f, a, &lo, &hi);
	double over = p < lo ? p - lo : p > hi ? p - hi : 0;
	if (!o->v[FL_BMOVE].i) p = CLAMP(p, lo, hi); // StopAtBounds: the content stays, only the overshoot tells
	if (over != o->v[FL_OVERX + a].d) {
		set_real(o, FL_OVERX + a, over);
		if (!obj_alive(o)) return;
	}
	if (o->v[FL_CX + a].d == p) return;
	o->v[FL_CX + a].d = p;
	pos_changed(o, FL_CX + a);
	if (obj_alive(o)) slot_notify(o, FL_CX + a);
}
static void on_tick(void* ud, double now);
static void flags(Flick* f) {
	QObj* o = obj_ref(&f->it.o);
	bool fl[2] = {f->ax[0].dur > 0, f->ax[1].dur > 0}, dr[2] = {f->ax[0].drag, f->ax[1].drag};
	bool was_m = o->v[FL_MOVING].b, was_f = o->v[FL_FLICKING].b, was_d = o->v[FL_DRAGGING].b;
	bool now_f = fl[0] || fl[1], now_d = dr[0] || dr[1], now_m = now_f || now_d;
	struct { int s; bool v; } set[] = {{FL_FLICKINGH, fl[0]}, {FL_FLICKINGV, fl[1]}, {FL_FLICKING, now_f}, {FL_DRAGGINGH, dr[0]}, {FL_DRAGGINGV, dr[1]}, {FL_DRAGGING, now_d}, {FL_MOVINGH, fl[0] || dr[0]}, {FL_MOVINGV, fl[1] || dr[1]}, {FL_MOVING, now_m}};
	for (int i = 0; i < LEN(set) && obj_alive(o); i++) set_bool(o, set[i].s, set[i].v);
	if (now_m && !was_m && obj_alive(o)) emit0(o, s_mstart);
	if (now_d != was_d && obj_alive(o)) emit0(o, now_d ? s_dstart : s_dend);
	if (now_f != was_f && obj_alive(o)) emit0(o, now_f ? s_fstart : s_fend);
	if (!now_m && was_m && obj_alive(o)) emit0(o, s_mend);
	obj_unref(o);
}
static void go(Flick* f, int a, double from, double to, double ms, int ease) {
	f->ax[a] = (Axis) {.from = from, .to = to, .t0 = now_ms(), .dur = ms, .ease = ease};
	f->tick.fn = on_tick;
	f->tick.ud = f;
	anim_tick_start(&f->tick);
}
static double at(const Flick* f, int a) { return f->it.o.v[FL_CX + a].d + (f->it.o.v[FL_BMOVE].i ? 0 : f->it.o.v[FL_OVERX + a].d); }
// Back inside the bounds, the way `rebound` says.
static void come_back(Flick* f, int a, double to) {
	double ms = 400;
	int ease = 22; // OutExpo
	QObj* t = slot_obj(&f->it.o, FL_REBOUND);
	JSValue l = t ? obj_get(t, "animations") : JS_UNDEFINED, k = t ? JS_GetPropertyUint32(js, l, 0) : JS_UNDEFINED;
	QObj* n = js_obj(k);
	if (n) {
		JSValue d = obj_get(n, "duration"), e = obj_get(n, "easing"), y = JS_GetPropertyStr(js, e, "type");
		if (JS_IsNumber(d)) ms = js_num(d);
		if (JS_IsNumber(y)) ease = js_int(y);
		JS_FreeValue(js, d), JS_FreeValue(js, e), JS_FreeValue(js, y);
	}
	JS_FreeValue(js, k), JS_FreeValue(js, l);
	go(f, a, at(f, a), to, MAX(ms, 1), ease + 1);
}
static void on_tick(void* ud, double now) {
	Flick* f = ud;
	QObj* o = obj_ref(&f->it.o);
	bool busy = false;
	for (int a = 0; a < 2 && obj_alive(o); a++) {
		Axis* x = &f->ax[a];
		if (x->dur <= 0) continue;
		double t = (now - x->t0) / x->dur;
		if (t >= 1) {
			double end = x->to, lo, hi;
			x->dur = 0;
			put(f, a, end);
			if (obj_alive(o)) set_real(o, FL_HV + a, 0);
			if (!obj_alive(o) || x->dur > 0) continue;
			flick_bounds(f, a, &lo, &hi);
			if (end < lo - .01 || end > hi + .01) come_back(f, a, CLAMP(end, lo, hi)), busy = true;
			continue;
		}
		busy = true;
		double e = x->ease ? easing_apply(x->ease - 1, t, 1, 1.70158, .3, NULL, 0) : 1 - (1 - t) * (1 - t); // constant deceleration
		set_real(o, FL_HV + a, x->ease ? 0 : (x->to - x->from) * 2 * (1 - t) / x->dur * 1000);
		if (obj_alive(o)) put(f, a, x->from + (x->to - x->from) * e);
	}
	if (obj_alive(o)) {
		if (!busy && f->ax[0].dur <= 0 && f->ax[1].dur <= 0) anim_tick_stop(&f->tick);
		flags(f);
	}
	obj_unref(o);
}
void flick_to(Flick* f, int a, double pos, double ms) {
	Axis* x = &f->ax[a];
	double cur = at(f, a);
	if (ms <= 0 || fabs(pos - cur) < .01) {
		x->dur = 0;
		put(f, a, pos);
		if (obj_alive(&f->it.o)) flags(f);
		return;
	}
	go(f, a, cur, pos, ms, 0);
	flags(f);
}
void flick_stop(Flick* f) {
	f->ax[0].dur = f->ax[1].dur = 0;
	f->ax[0].drag = f->ax[1].drag = false;
	anim_tick_stop(&f->tick);
	if (obj_alive(&f->it.o)) flags(f);
}
// Lets the content glide with the given speed (px/s), ending inside the bounds.
static void glide(Flick* f, int a, double vel) {
	const Val* v = f->it.o.v;
	double lo, hi, pos = at(f, a), dec = MAX(v[FL_DECEL].d, 1);
	vel = CLAMP(vel, -v[FL_MAXV].d, v[FL_MAXV].d);
	flick_bounds(f, a, &lo, &hi);
	double to = pos + vel * fabs(vel) / (2 * dec), ms = fabs(vel) / dec * 1000;
	if (pos < lo || pos > hi) {
		come_back(f, a, CLAMP(pos, lo, hi));
		return flags(f);
	}
	if ((!f->snap || f->snap(f, a, to) == to) && v[FL_BOUNDS].i & 2 && (to < lo || to > hi) && fabs(vel) > 1) { // OvershootBounds
		double end = CLAMP(to, lo - OVERSHOOT, hi + OVERSHOOT);
		flick_to(f, a, end, MAX(2000 * fabs(end - pos) / fabs(vel), 30));
		return;
	}
	if (f->snap) {
		to = f->snap(f, a, to);
		ms = MAX(ms, 150);
	}
	double end = CLAMP(to, lo, hi);
	if (end != to && fabs(to - pos) > .01 && pos >= lo && pos <= hi) ms *= sqrt(fabs((end - pos) / (to - pos)));
	if (fabs(end - pos) < .5) {
		put(f, a, end);
		return;
	}
	flick_to(f, a, end, MAX(ms, 60));
}

// ---- Pointer ---------------------------------------------------------------------------------
static void press_note(Flick* f, const PtrEvent* e) {
	for (int a = 0; a < 2; a++) {
		f->ax[a].press = a ? e->wy : e->wx;
		f->ax[a].start = at(f, a);
		f->ax[a].vel = 0;
		f->ax[a].drag = false;
	}
	f->last_x = e->wx, f->last_y = e->wy, f->last_t = e->time;
	f->stole = false;
}
static bool drag_begin(Flick* f, const PtrEvent* e) {
	if (!f->it.o.v[FL_INTERACTIVE].b) return false;
	bool any = false;
	for (int a = 0; a < 2; a++) {
		double d = (a ? e->wy : e->wx) - f->ax[a].press;
		if (!can_move(f, a) || fabs(d) <= DRAG_DIST || f->ax[a].drag) continue;
		f->ax[a].drag = any = true;
		f->ax[a].press += d > 0 ? DRAG_DIST : -DRAG_DIST;
		f->ax[a].start = at(f, a);
	}
	return any;
}
static void drag_move(Flick* f, const PtrEvent* e) {
	QObj* o = &f->it.o;
	double dt = MAX(e->time - f->last_t, 1), d[2] = {e->wx - f->last_x, e->wy - f->last_y};
	f->last_x = e->wx, f->last_y = e->wy, f->last_t = e->time;
	for (int a = 0; a < 2 && obj_alive(o); a++) {
		Axis* x = &f->ax[a];
		if (!x->drag) continue;
		x->vel = .7 * (-d[a] / dt * 1000) + .3 * x->vel;
		double lo, hi, p = x->start - ((a ? e->wy : e->wx) - x->press);
		flick_bounds(f, a, &lo, &hi);
		bool over = o->v[FL_BOUNDS].i & 1; // DragOverBounds
		if (p < lo) p = over ? lo - (lo - p) / 2 : lo;
		if (p > hi) p = over ? hi + (p - hi) / 2 : hi;
		put(f, a, p);
	}
}
static bool fl_press(Item* it, PtrEvent* e) {
	Flick* f = (Flick*) it;
	if (!it->o.v[FL_INTERACTIVE].b || e->button != 1) return false;
	if (!can_move(f, 0) && !can_move(f, 1)) return false;
	bool was = it->o.v[FL_FLICKING].b;
	flick_stop(f);
	press_note(f, e);
	(void) was;
	return true;
}
static void fl_move(Item* it, PtrEvent* e) {
	Flick* f = (Flick*) it;
	if (drag_begin(f, e)) flags(f);
	if (obj_alive(&it->o)) drag_move(f, e);
}
static void fl_end(Item* it, PtrEvent* e) {
	Flick* f = (Flick*) it;
	QObj* o = obj_ref(&it->o);
	bool stale = !e || e->time - f->last_t > 60; // held still before letting go
	for (int a = 0; a < 2 && obj_alive(o); a++) {
		if (!f->ax[a].drag) continue;
		double v = stale ? 0 : f->ax[a].vel;
		f->ax[a].drag = false;
		glide(f, a, fabs(v) < 75 ? 0 : v);
	}
	if (obj_alive(o)) flags(f);
	obj_unref(o);
}
static void fl_cancel(Item* it) { fl_end(it, NULL); }
static bool fl_filter(Item* it, Item* target, PtrEvent* e) {
	Flick* f = (Flick*) it;
	if (!it->o.v[FL_INTERACTIVE].b) return false;
	if (e->kind == 0) {
		flick_stop(f);
		press_note(f, e);
		return false;
	}
	if (e->kind != 1 || !(e->buttons & 1) || !drag_begin(f, e)) return false;
	flags(f);
	return true;
}
static bool fl_wheel(Item* it, PtrEvent* e) {
	Flick* f = (Flick*) it;
	QObj* o = &it->o;
	if (!o->v[FL_INTERACTIVE].b) return false;
	double ax = e->ax, ay = e->ay, px = e->px, py = e->py;
	if (e->mods & MOD_ALT) ax = ay, px = py, ay = py = 0;
	bool used = false;
	for (int a = 0; a < 2 && obj_alive(o); a++) {
		double ang = a ? ay : ax, pix = a ? py : px, lo, hi, cur = o->v[FL_CX + a].d;
		if ((ang == 0 && pix == 0) || !can_move(f, a)) continue;
		flick_bounds(f, a, &lo, &hi);
		double base = f->ax[a].dur > 0 ? f->ax[a].to : cur;
		if ((ang > 0 || pix > 0) ? base <= lo + .01 : base >= hi - .01) continue; // let an outer flickable have it
		used = true;
		if (pix != 0) {
			f->ax[a].dur = 0;
			put(f, a, CLAMP(cur - pix, lo, hi));
			continue;
		}
		double to = CLAMP(base - ang / 120 * 72, lo, hi);
		if (f->snap) to = CLAMP(f->snap(f, a, to), lo, hi);
		flick_to(f, a, to, 120);
	}
	return used;
}

// ---- Type ---------------------------------------------------------------------------------------
static void fl_geom(Item* it, RectF old) {
	Flick* f = (Flick*) it;
	if (old.w == (float) item_w(it) && old.h == (float) item_h(it)) return;
	const Val* v = it->o.v;
	if (v[FL_CW].d < 0 || v[FL_CH].d < 0) {
		double w = content(f, 0), h = content(f, 1);
		if (f->body->o.v[IT_W].d != w || f->body->o.v[IT_H].d != h) item_set_size(f->body, w, h);
	}
	if (f->moved && obj_alive(&it->o)) f->moved(f);
	if (obj_alive(&it->o)) flick_metrics(f);
}
static void size_changed(QObj* o, int slot) {
	Flick* f = (Flick*) o;
	item_set_size(f->body, content(f, 0), content(f, 1));
	if (!obj_alive(o)) return;
	flick_metrics(f);
	for (int a = 0; a < 2 && obj_alive(o) && o->fl & OF_COMPLETE; a++) { // content shrank while scrolled to its end
		double lo, hi, p = o->v[FL_CX + a].d;
		flick_bounds(f, a, &lo, &hi);
		if (!f->ax[a].drag && f->ax[a].dur <= 0 && p > hi && slot == FL_CW + a && !f->moved) put(f, a, hi);
	}
}
static void margin_changed(QObj* o, int slot) {
	Flick* f = (Flick*) o;
	double lo, hi;
	int a = slot == FL_TM || slot == FL_BM;
	flick_bounds(f, a, &lo, &hi);
	if (!(o->fl & OF_COMPLETE) || (slot != FL_TM && slot != FL_LM) || o->v[FL_CX + a].d > lo) flick_metrics(f);
	else put(f, a, lo);
}
static void fl_append(QObj* o, int slot, QObj* c) {
	Item* it = as_item(c);
	if (it) item_set_parent(it, ((Flick*) o)->body, -1);
	else if (c->parent != o) obj_set_parent(c, o);
}
static JSValue fl_data(QObj* o, int slot) { return obj_get(&((Flick*) o)->body->o, slot == IT_CHILDREN ? "children" : "data"); }
static JSValue m_flick(QObj* o, int argc, JSValueConst* argv) {
	Flick* f = (Flick*) o;
	for (int a = 0; a < 2 && obj_alive(o); a++) {
		double v = js_num(ARG(a));
		if (v == v && v != 0 && can_move(f, a)) glide(f, a, -v); // positive: content moves right/down
	}
	return JS_UNDEFINED;
}
static JSValue m_cancel(QObj* o, int argc, JSValueConst* argv) { return flick_stop((Flick*) o), JS_UNDEFINED; }
static JSValue m_return(QObj* o, int argc, JSValueConst* argv) {
	Flick* f = (Flick*) o;
	for (int a = 0; a < 2 && obj_alive(o); a++) {
		double lo, hi, p = at(f, a);
		flick_bounds(f, a, &lo, &hi);
		if (p < lo || p > hi) come_back(f, a, CLAMP(p, lo, hi));
	}
	if (obj_alive(o)) flags(f);
	return JS_UNDEFINED;
}
enum { AL_LEFT = 1, AL_RIGHT = 2, AL_HC = 4, AL_TOP = 32, AL_BOTTOM = 64, AL_VC = 128, AL_VISIBLE = 4096, AL_CONTAIN = 8192 };
static bool child_target(Flick* f, JSValueConst item, int mode, JSValueConst off, double to[2]) {
	Item* k = as_item(js_obj(item));
	const Item* i = k;
	while (i && i != f->body) i = i->par;
	if (!i) return false;
	double x0 = 0, y0 = 0, x1 = item_w(k), y1 = item_h(k);
	item_map(k, f->body, &x0, &y0);
	item_map(k, f->body, &x1, &y1);
	double p[2] = {x0, y0}, e[2] = {x1, y1}, o[2] = {js_prop_num(off, "x", 0), js_prop_num(off, "y", 0)};
	for (int a = 0; a < 2; a++) {
		double sz = size_of(f, a), cur = f->it.o.v[FL_CX + a].d, t = cur, lo, hi;
		bool part = e[a] > cur && p[a] < cur + sz, whole = p[a] >= cur && e[a] <= cur + sz;
		if (mode & (a ? AL_TOP : AL_LEFT)) t = p[a] + o[a];
		else if (mode & (a ? AL_BOTTOM : AL_RIGHT)) t = e[a] - sz + o[a];
		else if (mode & (a ? AL_VC : AL_HC)) t = (p[a] + e[a] - sz) / 2 + o[a];
		else if ((mode & AL_VISIBLE && !part) || (mode & AL_CONTAIN && !whole)) t = p[a] < cur ? p[a] + o[a] : e[a] - sz + o[a];
		flick_bounds(f, a, &lo, &hi);
		to[a] = CLAMP(t, lo, hi);
	}
	return true;
}
static JSValue m_pos_child(QObj* o, int argc, JSValueConst* argv) {
	Flick* f = (Flick*) o;
	double to[2];
	if (child_target(f, ARG(0), js_int(ARG(1)), ARG(2), to))
		for (int a = 0; a < 2 && obj_alive(o); a++) flick_to(f, a, to[a], 0);
	return JS_UNDEFINED;
}
static void flick_near(Flick* f, const double to[2]) {
	for (int a = 0; a < 2 && obj_alive(&f->it.o); a++) {
		double d = fabs(to[a] - at(f, a));
		if (d > .01) flick_to(f, a, to[a], CLAMP(2000 * d / MAX(f->it.o.v[FL_MAXV].d, 1), 100, 1000));
	}
}
static JSValue m_flick_child(QObj* o, int argc, JSValueConst* argv) {
	double to[2];
	if (child_target((Flick*) o, ARG(0), js_int(ARG(1)), ARG(2), to)) flick_near((Flick*) o, to);
	return JS_UNDEFINED;
}
static JSValue m_flick_to(QObj* o, int argc, JSValueConst* argv) {
	double to[2] = {js_prop_num(ARG(0), "x", 0), js_prop_num(ARG(0), "y", 0)}, lo, hi;
	for (int a = 0; a < 2; a++) flick_bounds((Flick*) o, a, &lo, &hi), to[a] = CLAMP(to[a], lo, hi);
	flick_near((Flick*) o, to);
	return JS_UNDEFINED;
}
static JSValue m_resize(QObj* o, int argc, JSValueConst* argv) {
	Flick* f = (Flick*) o;
	double sx = js_num(ARG(0)) / MAX(content(f, 0), 1), sy = js_num(ARG(1)) / MAX(content(f, 1), 1), cx = js_prop_num(ARG(2), "x", 0), cy = js_prop_num(ARG(2), "y", 0);
	double px = o->v[FL_CX].d, py = o->v[FL_CY].d;
	set_real(o, FL_CW, js_num(ARG(0)));
	set_real(o, FL_CH, js_num(ARG(1)));
	put(f, 0, px + cx * sx - cx);
	put(f, 1, py + cy * sy - cy);
	return JS_UNDEFINED;
}
const ItemVt flick_vt = {.geom = fl_geom, .press = fl_press, .move = fl_move, .release = fl_end, .cancel = fl_cancel, .wheel = fl_wheel, .filter = fl_filter};
static void fl_init(QObj* o) {
	Flick* f = (Flick*) o;
	f->it.vt = &flick_vt;
	f->body = item_new(&t_item, &f->it);
	slot_store(o, FL_CONTENT, v_obj(&f->body->o));
}
static void fl_complete(QObj* o) {
	Flick* f = (Flick*) o;
	item_set_size(f->body, content(f, 0), content(f, 1));
	for (int a = 0; a < 2; a++) { // margins: the start is the top of the margin, not 0
		double lo, hi;
		flick_bounds(f, a, &lo, &hi);
		if (o->v[FL_CX + a].d == 0 && lo < 0) set_real(o, FL_CX + a, lo);
	}
	body_place(f);
	flick_metrics(f);
}
static void fl_destroy(QObj* o) { anim_tick_stop(&((Flick*) o)->tick); }
#define RB(s, n) {s, n, T_BOOL, PF_RO}
#define RR(s, n) {s, n, T_REAL, PF_RO}
static const PropDef fl_props[] = {{FL_CX, "contentX", T_REAL, .set = pos_set}, {FL_CY, "contentY", T_REAL, .set = pos_set}, {FL_CW, "contentWidth", T_REAL, .def = -1, .changed = size_changed}, {FL_CH, "contentHeight", T_REAL, .def = -1, .changed = size_changed}, {FL_CONTENT, "contentItem", T_OBJ, PF_RO},
    {FL_DIR, "flickableDirection", T_INT}, {FL_BOUNDS, "boundsBehavior", T_INT, .def = 3}, {FL_BMOVE, "boundsMovement", T_INT, .def = 1}, {FL_INTERACTIVE, "interactive", T_BOOL, .def = 1}, {FL_MAXV, "maximumFlickVelocity", T_REAL, .def = 2500}, {FL_DECEL, "flickDeceleration", T_REAL, .def = 1500},
    RB(FL_MOVING, "moving"), RB(FL_MOVINGH, "movingHorizontally"), RB(FL_MOVINGV, "movingVertically"), RB(FL_FLICKING, "flicking"), RB(FL_FLICKINGH, "flickingHorizontally"), RB(FL_FLICKINGV, "flickingVertically"), RB(FL_DRAGGING, "dragging"), RB(FL_DRAGGINGH, "draggingHorizontally"), RB(FL_DRAGGINGV, "draggingVertically"),
    RR(FL_HV, "horizontalVelocity"), RR(FL_VV, "verticalVelocity"), {FL_ATXB, "atXBeginning", T_BOOL, PF_RO, .def = 1}, RB(FL_ATXE, "atXEnd"), {FL_ATYB, "atYBeginning", T_BOOL, PF_RO, .def = 1}, RB(FL_ATYE, "atYEnd"),
    {FL_TM, "topMargin", T_REAL, .changed = margin_changed}, {FL_BM, "bottomMargin", T_REAL, .changed = margin_changed}, {FL_LM, "leftMargin", T_REAL, .changed = margin_changed}, {FL_RM, "rightMargin", T_REAL, .changed = margin_changed}, RR(FL_OX, "originX"), RR(FL_OY, "originY"),
    RR(FL_VX, "visibleArea.xPosition"), RR(FL_VW, "visibleArea.widthRatio"), RR(FL_VY, "visibleArea.yPosition"), RR(FL_VH, "visibleArea.heightRatio"), {FL_PDELAY, "pressDelay", T_INT}, {FL_PIXEL, "pixelAligned", T_BOOL}, {FL_SYNCD, "synchronousDrag", T_BOOL}, {FL_HOVER, "acceptedButtons", T_INT, .def = 1},
    RR(FL_OVERX, "horizontalOvershoot"), RR(FL_OVERY, "verticalOvershoot"), {FL_REBOUND, "rebound", T_OBJ},
    {FL_FDATA, "flickableData", T_LIST, .append = fl_append, .js_get = fl_data}};
static const SigDef fl_sigs[] = {{"movementStarted", NULL}, {"movementEnded", NULL}, {"flickStarted", NULL}, {"flickEnded", NULL}, {"dragStarted", NULL}, {"dragEnded", NULL}};
static const MethodDef fl_methods[] = {{"flick", m_flick, 2}, {"cancelFlick", m_cancel, 0}, {"returnToBounds", m_return, 0}, {"resizeContent", m_resize, 3}, {"flickTo", m_flick_to, 1}, {"flickToChild", m_flick_child, 3}, {"positionViewAtChild", m_pos_child, 3}};
static const EnumDef fl_enums[] = {{"StopAtBounds", 0}, {"DragOverBounds", 1}, {"OvershootBounds", 2}, {"DragAndOvershootBounds", 3}, {"FollowBoundsBehavior", 1}, {"AutoFlickDirection", 0}, {"AutoFlickIfNeeded", 12}, {"HorizontalFlick", 1}, {"VerticalFlick", 2}, {"HorizontalAndVerticalFlick", 3},
    {"AlignLeft", AL_LEFT}, {"AlignRight", AL_RIGHT}, {"AlignHCenter", AL_HC}, {"AlignTop", AL_TOP}, {"AlignBottom", AL_BOTTOM}, {"AlignVCenter", AL_VC}, {"AlignCenter", AL_HC | AL_VC}, {"Visible", AL_VISIBLE}, {"Contain", AL_CONTAIN}};
TypeDef t_flickable = {.name = "Flickable", .module = "QtQuick", .super = &t_item, .size = sizeof(Flick), .nslots = FL_NSLOTS, PROPS(fl_props), SIGS(fl_sigs), METHODS(fl_methods), ENUMS(fl_enums), .default_prop = "flickableData", .init = fl_init, .complete = fl_complete, .destroy = fl_destroy};
void reg_flick(void);
void reg_flick(void) {
	type_register(&t_flickable);
	QObj f = {.shape = t_flickable.shape};
	s_mstart = sig_find(&f, "movementStarted"), s_mend = sig_find(&f, "movementEnded"), s_fstart = sig_find(&f, "flickStarted"), s_fend = sig_find(&f, "flickEnded"), s_dstart = sig_find(&f, "dragStarted"), s_dend = sig_find(&f, "dragEnded");
}
