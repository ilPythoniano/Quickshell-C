// pathview: PathView, PathInterpolator, and the geometry they share with PathAnimation.
#include "pathview.h"
#include "loop.h"
#include "objmodel.h"
#include <math.h>
void reg_pathview(void);

// ---- Track: a path measured ------------------------------------------------------------------------
static void bez_measure(double* len, const double* p, int depth) {
	double poly = hypot(p[2] - p[0], p[3] - p[1]) + hypot(p[4] - p[2], p[5] - p[3]) + hypot(p[6] - p[4], p[7] - p[5]);
	if (poly - hypot(p[6] - p[0], p[7] - p[1]) <= .01 || depth > 20) {
		*len += poly;
		return;
	}
	double l[8], r[8];
	for (int k = 0; k < 2; k++) { // halves
		double a = p[k], b = p[2 + k], c = p[4 + k], d = p[6 + k], ab = (a + b) / 2, bc = (b + c) / 2, cd = (c + d) / 2, m1 = (ab + bc) / 2, m2 = (bc + cd) / 2;
		l[k] = a, l[2 + k] = ab, l[4 + k] = m1, l[6 + k] = r[k] = (m1 + m2) / 2, r[2 + k] = m2, r[4 + k] = cd, r[6 + k] = d;
	}
	bez_measure(len, l, depth + 1);
	bez_measure(len, r, depth + 1);
}
static double bez_at(const double* p, double t) {
	double u = 1 - t;
	return u * u * u * p[0] + 3 * u * u * t * p[2] + 3 * u * t * t * p[4] + t * t * t * p[6];
}
static double bez_slope(const double* p, double t) {
	double a = p[0], b = p[2], c = p[4], d = p[6];
	return 3 * t * t * (d - 3 * c + 3 * b - a) + 6 * t * (c - 2 * b + a) + 3 * (b - a);
}
static double* val_at(const Track* t, int mark, int name) { return &t->val.d[mark * (t->names.n + 1) + name]; }
static void mark_add(Track* t) {
	vec_push(&t->mk, ((PathMark) {t->len, 0, 1}));
	for (int i = 0; i <= t->names.n; i++) vec_push(&t->val, NAN);
}
static void mark_put(Track* t, int name, double v) { // on the last mark; those before it without a value get one in between
	int at = t->mk.n - 1, from = at - 1;
	*val_at(t, at, name) = v;
	while (from >= 0 && isnan(*val_at(t, from, name))) from--;
	double v0 = from >= 0 ? *val_at(t, from, name) : 0, o0 = from >= 0 ? t->mk.d[from].orig : 0, span = t->mk.d[at].orig - o0;
	for (int i = from + 1; i < at; i++) *val_at(t, i, name) = span > 0 ? v0 + (v - v0) * (t->mk.d[i].orig - o0) / span : v;
}
static int name_of(const Track* t, const char* n) {
	JSAtom a = atom_of(n);
	for (int i = 0; i < t->names.n; i++)
		if (t->names.d[i] == a) return i;
	return -1;
}
static void on_path(void* ud, QObj* o, int argc, JSValueConst* argv) {
	Track* t = ud;
	t->stale = true;
	if (t->changed) t->changed(t->ud);
}
void track_set(Track* t, QObj* path, void (*changed)(void*), void* ud) {
	if (path && slot_find(path, "pathElements") < 0) path = NULL;
	if (t->path && obj_alive(t->path)) obj_disconnect(t->path, sig_find(t->path, "changed"), on_path, t);
	if (t->path) obj_unref(t->path);
	t->path = path ? obj_ref(path) : NULL;
	t->stale = true;
	t->at = -1;
	t->changed = changed, t->ud = ud;
	if (path) {
		obj_connect(path, sig_find(path, "changed"), on_path, t);
		return;
	}
	vec_free(&t->seg);
	vec_free(&t->mk);
	vec_free(&t->names);
	vec_free(&t->val);
	vec_free(&t->pts);
	t->len = 0;
}
static double percent_scale(const Track* t, int i) { return isfinite(t->mk.d[i].scale) ? t->mk.d[i].scale : 0; }
static double to_length(const Track* t, double pc) { // PathPercent: position on the path → part of its length
	double pp = 0, po = 0;
	for (int i = 0; i < t->mk.n; i++) {
		const PathMark* m = &t->mk.d[i];
		if (pc < m->pc || i == t->mk.n - 1) return po + (pc - pp) * percent_scale(t, i);
		pp = m->pc, po = m->orig;
	}
	return pc;
}
void track_build(Track* t) {
	if (!t->stale) return;
	t->stale = false;
	t->at = -1;
	t->seg.n = t->mk.n = t->names.n = t->val.n = t->pts.n = 0;
	t->len = 0;
	if (!obj_alive(t->path)) return;
	const char* name = "";
	double v = 0;
	int k;
	for (int i = 0; (k = path_element(t->path, i, &name, &v)) != PATHEL_END; i++)
		if (k == PATHEL_ATTR && *name && name_of(t, name) < 0) vec_push(&t->names, atom_of(name));
	const int* ends;
	int ne, op = 0, pt = 0, curve = 0, pct = t->names.n;
	const Path* p = path_curves(t->path, t->from, &ends, &ne);
	double x = 0, y = 0, sx = 0, sy = 0;
	bool percent = false;
	mark_add(t);
	for (int i = 0; i < pct; i++) *val_at(t, 0, i) = 0;
	for (int i = 0; (k = path_element(t->path, i, &name, &v)) != PATHEL_END; i++) {
		if (k == PATHEL_ATTR && *name) mark_put(t, name_of(t, name), v);
		if (k == PATHEL_PERCENT) mark_put(t, pct, v), percent = true;
		if (k != PATHEL_CURVE || curve >= ne) continue;
		for (int end = ends[curve++]; op < end; op++) {
			const float* f = p->pts.d + pt;
			PathSeg s = {{x, y}, 0};
			double ex = sx, ey = sy; // PATH_CLOSE
			switch (p->ops.d[op]) {
			case PATH_MOVE:
				x = sx = f[0], y = sy = f[1], pt += 2;
				continue;
			case PATH_CUBIC:
				for (int j = 0; j < 6; j++) s.p[2 + j] = f[j];
				bez_measure(&s.len, s.p, 0);
				pt += 6;
				break;
			case PATH_LINE: ex = f[0], ey = f[1], pt += 2; // fall through
			default:
				for (int j = 1; j < 4; j++) s.p[j * 2] = x + (ex - x) * j / 3, s.p[j * 2 + 1] = y + (ey - y) * j / 3;
				s.len = hypot(ex - x, ey - y);
			}
			x = s.p[6], y = s.p[7];
			if (s.len <= 0) continue;
			vec_push(&t->seg, s);
			t->len += s.len;
		}
		mark_add(t);
	}
	int last = t->mk.n - 1;
	for (int i = 0; i < pct; i++) // after its last value an attribute goes back to the first one
		for (int m = last; m > 0 && isnan(*val_at(t, m, i)); m--) *val_at(t, m, i) = *val_at(t, 0, i);
	if (percent && isnan(*val_at(t, last, pct))) mark_put(t, pct, 1);
	double pp = 0, po = 0;
	for (int i = 0; i < t->mk.n && t->len > 0; i++) {
		PathMark* m = &t->mk.d[i];
		double given = *val_at(t, i, pct);
		m->orig /= t->len;
		m->pc = isnan(given) ? m->orig : given;
		if (isnan(given)) continue;
		if (i) m->scale = (m->orig - po) / (given - pp);
		pp = given, po = m->orig;
	}
}
static void track_points(Track* t) {
	if (t->pts.n || !(t->len > 0)) return;
	bool line = t->seg.n == 1 && t->mk.n == 2 && t->seg.d[0].p[2] == t->seg.d[0].p[0] + (t->seg.d[0].p[6] - t->seg.d[0].p[0]) / 3;
	int n = line ? 1 : (int) ceil(MIN(t->len, 1e6) * 5), s = 0;
	double before = 0;
	vec_grow(&t->pts, (n + 1) * 2);
	for (int i = 0; i <= n; i++) {
		double want = to_length(t, (double) i / n) * t->len;
		while (s < t->seg.n - 1 && want > before + t->seg.d[s].len) before += t->seg.d[s++].len;
		double u = CLAMP((want - before) / t->seg.d[s].len, 0, 1);
		t->pts.d[t->pts.n++] = bez_at(t->seg.d[s].p, u);
		t->pts.d[t->pts.n++] = bez_at(t->seg.d[s].p + 1, u);
	}
}
void track_point(Track* t, double pc, double* x, double* y) {
	track_build(t);
	track_points(t);
	int n = t->pts.n / 2;
	*x = *y = 0;
	if (!n) return;
	double f = pc * (n - 1);
	int a = (int) CLAMP(floor(f), 0, n - 1), b = MIN(a + 1, n - 1);
	*x = (1 - (f - a)) * t->pts.d[a * 2] + (f - a) * t->pts.d[b * 2];
	*y = (1 - (f - a)) * t->pts.d[a * 2 + 1] + (f - a) * t->pts.d[b * 2 + 1];
}
void track_walk(Track* t, double pc, double* x, double* y, double* angle) {
	track_build(t);
	*x = *y = *angle = 0;
	if (!t->seg.n) return;
	if (t->at < 0) { // where two segments meet, the one the walk comes from counts
		t->at = pc > .5 ? t->seg.n - 1 : 0;
		t->at_len = t->at ? t->len - t->seg.d[t->at].len : 0;
	}
	double want = to_length(t, pc) * t->len;
	while (t->at < t->seg.n - 1 && want > t->at_len + t->seg.d[t->at].len) t->at_len += t->seg.d[t->at++].len;
	while (t->at > 0 && want < t->at_len) t->at_len -= t->seg.d[--t->at].len;
	const PathSeg* s = &t->seg.d[t->at];
	double u = CLAMP((want - t->at_len) / s->len, 0, 1);
	*x = bez_at(s->p, u), *y = bez_at(s->p + 1, u);
	*angle = atan2(-bez_slope(s->p + 1, u), bez_slope(s->p, u)) * 180 / M_PI;
	if (*angle < 0) *angle += 360;
}
double track_attr(const Track* t, int name, double pc) {
	if (pc < 0 || pc > 1) return 0;
	for (int i = 0; i < t->mk.n; i++) {
		double b = t->mk.d[i].pc, v = *val_at(t, i, name);
		if (b == pc) return v;
		if (b < pc) continue;
		double a = i ? t->mk.d[i - 1].pc : 0, u = i ? *val_at(t, i - 1, name) : 0;
		return u + (v - u) * (pc - a) / (b - a);
	}
	return 0;
}

// ---- PathAnimation: one step ----------------------------------------------------------------------------
void mover_step(Mover* m, Item* it, double v, bool rev, const MoveSpec* s) {
	v = CLAMP(v, 0, 1);
	double x, y, a;
	track_walk(&m->t, v, &x, &y, &a);
	if (!m->t.seg.n) return;
	if (s->orient) {
		static const double turn[] = {0, 0, 180, 270, 90}; // Fixed, RightFirst, LeftFirst, BottomFirst, TopFirst
		a = turn[CLAMP(s->orient, 0, 4)] - a;
		if (!m->has_rot && !rev) {
			m->has_rot = true;
			m->rot = it->o.v[IT_ROTATION].d;
			while (a - m->rot > 180) m->rot += 360; // the short way round
			while (a - m->rot < -180) m->rot -= 360;
		}
		if (m->has_rot && rev && v == 0) a = m->rot;
		else if (m->has_rot && s->entry > 0 && v <= s->entry) a = a * v / s->entry + m->rot * (s->entry - v) / s->entry;
		else if (!isnan(s->end_rot) && v > 1 - s->exit) a = a * (1 - v) / s->exit + s->end_rot * (v - (1 - s->exit)) / s->exit;
		else if (!isnan(s->end_rot) && v == 1) a = s->end_rot;
		if (s->ax || s->ay) { // the item turns around its own origin: keep the anchor on the path
			double cx = item_w(it) / 2, cy = item_h(it) / 2, r = a * M_PI / 180, dx = s->ax - cx, dy = s->ay - cy;
			x += dx - (dx * cos(r) - dy * sin(r)), y += dy - (dx * sin(r) + dy * cos(r));
		}
	}
	item_set_pos(it, x - s->ax, y - s->ay);
	if (s->orient && obj_alive(&it->o)) set_real(&it->o, IT_ROTATION, a);
}

// ---- PathInterpolator -------------------------------------------------------------------------------------
enum { PI_PATH, PI_PROGRESS, PI_X, PI_Y, PI_ANGLE, PI_NSLOTS };
typedef struct { QObj o; Track t; } Interpolator;
static void interp_update(void* ud) {
	Interpolator* p = ud;
	QObj* o = &p->o;
	if (!slot_obj(o, PI_PATH)) return;
	double x, y, a;
	track_walk(&p->t, o->v[PI_PROGRESS].d, &x, &y, &a);
	a = a > 0 ? 360 - a : 0;
	set_real(o, PI_X, x);
	if (obj_alive(o)) set_real(o, PI_Y, y);
	if (obj_alive(o)) set_real(o, PI_ANGLE, a);
}
static void interp_path(QObj* o, int slot) {
	track_set(&((Interpolator*) o)->t, slot_obj(o, slot), interp_update, o);
	interp_update(o);
}
static bool interp_progress(QObj* o, int slot, const Val* v) {
	double p = CLAMP(v->d, 0, 1);
	if (p == o->v[slot].d) return true;
	o->v[slot].d = p;
	slot_notify(o, slot);
	if (obj_alive(o)) interp_update(o);
	return true;
}
static void interp_destroy(QObj* o) { track_set(&((Interpolator*) o)->t, NULL, NULL, NULL); }
static const PropDef interp_props[] = {{PI_PATH, "path", T_OBJ, .changed = interp_path}, {PI_PROGRESS, "progress", T_REAL, .set = interp_progress}, {PI_X, "x", T_REAL, PF_RO}, {PI_Y, "y", T_REAL, PF_RO}, {PI_ANGLE, "angle", T_REAL, PF_RO}};
static TypeDef t_interp = {.name = "PathInterpolator", .module = "QtQuick", .size = sizeof(Interpolator), .nslots = PI_NSLOTS, PROPS(interp_props), .destroy = interp_destroy};

// ---- PathView ------------------------------------------------------------------------------------------------
enum { PV_MODEL = ITEM_NSLOTS, PV_DELEGATE, PV_PATH, PV_ITEMS, PV_OFFSET, PV_INDEX, PV_CURRENT, PV_COUNT, PV_BEGIN, PV_END, PV_MODE, PV_MOVEMS, PV_SNAP, PV_INTERACTIVE, PV_MOVING, PV_FLICKING, PV_DRAGGING, PV_MARGIN, PV_DECEL, PV_MAXV, PV_CACHE, PV_NSLOTS };
enum { NO_RANGE, APPLY_RANGE, STRICT_RANGE };
enum { NO_SNAP, SNAP_ITEM, SNAP_ONE };
enum { BY_OTHER, BY_INDEX };
enum { SHORTEST, NEGATIVE, POSITIVE };
enum { EASE_IN = 1, EASE_OUT, EASE_INOUT }; // quadratic
#define DRAG_DIST 10
typedef struct { QObj* o; QObj* vars; int idx; double pc; bool on; } Cell; // on: on the path or cached next to it
typedef struct PathView {
	Item it;
	Rows r;
	Track t;
	Vec(Cell*) all, on;
	Cell* cur;
	int n;                 // rows, as far as the view has been told
	double range, cache;   // length of all rows and of the cached part, in paths
	bool ready, filling, rebuild, pending;
	double making;         // position of the delegate being created, or NaN
	int reason, dir;
	// Movement of the offset
	struct { double a, b, ms; int ease; } seg[3];
	int nseg, iseg;
	double t0, adj;        // adj: rows inserted or removed meanwhile
	bool gliding;          // a flick
	AnimTick tick;
	// Pointer
	bool down, steal;
	double start_pc, start_x, start_y, last_t, press_t, vel[3];
	int nvel;
} PathView;
static TypeDef t_pathview;
static void refill(PathView* p);
static void ended(PathView* p);

static int shown(const PathView* p) { int k = p->it.o.v[PV_ITEMS].i; return k < 0 ? p->n : MIN(k, p->n); }
static bool ranged(const PathView* p) { const Val* v = p->it.o.v; return v[PV_MODE].i != NO_RANGE && v[PV_BEGIN].d <= v[PV_END].d; }
static bool strict(const PathView* p) { return ranged(p) && p->it.o.v[PV_MODE].i == STRICT_RANGE; }
static bool valid(const PathView* p) { return p->ready && p->n > 0 && obj_alive(p->t.path); }
static double wrap(double v, double n) {
	v = n > 0 ? fmod(v, n) : 0;
	return v < 0 ? v + n : v;
}
static double pos_of(const PathView* p, double idx) {
	const Val* v = p->it.o.v;
	if (idx < 0 || idx >= p->n) return -1;
	double start = ranged(p) ? v[PV_BEGIN].d : 0, g = fmod(idx + v[PV_OFFSET].d, p->n) / p->n;
	if (p->range != 1) return fmod(g + start / p->range, 1) * p->range;
	return fmod(g + start, 1);
}
static bool between(const PathView* p, double pos, double lo, double hi) { // along the ring of rows
	if (fabs(lo - hi) * 1e12 <= MIN(fabs(lo), fabs(hi))) return true;
	if (lo > hi) {
		if (pos > lo) pos -= p->range;
		lo -= p->range;
	}
	return pos >= lo && pos < hi;
}
static void set_range(PathView* p) {
	const Val* v = p->it.o.v;
	bool part = v[PV_ITEMS].i > 0 && v[PV_ITEMS].i < p->n;
	p->range = part ? (double) p->n / v[PV_ITEMS].i : 1;
	p->cache = part ? (double) v[PV_CACHE].i / v[PV_ITEMS].i / 2 : 0;
}
static void put(QObj* o, int slot, Val v) { // past the `set` hook
	if (!obj_alive(o) || val_eq(&o->v[slot], &v)) return;
	slot_store(o, slot, v);
	slot_notify(o, slot);
}
static void flag(PathView* p, int slot, bool on, const char* start, const char* end) {
	QObj* o = &p->it.o;
	if (!obj_alive(o) || o->v[slot].b == on) return;
	put(o, slot, v_bool(on));
	if (obj_alive(o)) emit_name(o, on ? start : end, 0, NULL);
}

// Attached object: the path's attributes become properties of it when they are first needed
enum { PA_VIEW, PA_CURRENT, PA_ONPATH, PA_NSLOTS };
static const PropDef attr_def = {.t = T_REAL};
static const Shape* shape_with(const Shape* super, JSAtom a) {
	static struct With { const Shape* super; JSAtom a; const Shape* s; struct With* next; }* made; // shapes are never freed
	for (struct With* w = made; w; w = w->next)
		if (w->super == super && w->a == a) return w->s;
	Shape* s = shape_new(super, NULL);
	shape_add_prop(s, atom_str(a), T_REAL, 0)->def = &attr_def;
	struct With* w = xcalloc(1, sizeof *w);
	*w = (struct With) {super, a, s, made};
	made = w;
	return s;
}
static void att_attrs(PathView* p, QObj* a, double pc) {
	const Shape* s = a->shape;
	for (int i = 0; i < p->t.names.n; i++)
		if (!shape_find(s, p->t.names.d[i])) s = shape_with(s, p->t.names.d[i]);
	if (s != a->shape) obj_extend(a, s, NULL);
	for (int i = 0; i < p->t.names.n && obj_alive(a); i++) {
		int slot = slot_find(a, atom_str(p->t.names.d[i]));
		if (slot >= PA_NSLOTS) set_real(a, slot, track_attr(&p->t, i, pc));
	}
}
static void att_complete(QObj* a) {
	Item* it = as_item(a->parent);
	if (!it || !it->par || !obj_isa(&it->par->o, &t_pathview)) return;
	PathView* p = (PathView*) it->par;
	double pc = p->making;
	for (int i = 0; i < p->all.n; i++)
		if (p->all.d[i]->o == a->parent) {
			pc = p->all.d[i]->pc;
			slot_store(a, PA_CURRENT, v_bool(p->all.d[i] == p->cur));
		}
	if (isnan(pc)) return;
	slot_store(a, PA_VIEW, v_obj(&p->it.o));
	slot_store(a, PA_ONPATH, v_bool(pc < 1));
	att_attrs(p, a, pc);
}
static const PropDef att_props[] = {{PA_VIEW, "view", T_OBJ, PF_RO}, {PA_CURRENT, "isCurrentItem", T_BOOL, PF_RO}, {PA_ONPATH, "onPath", T_BOOL, PF_RO, .def = 1}};
static TypeDef t_pathatt = {.name = "PathViewAttached", .size = sizeof(QObj), .nslots = PA_NSLOTS, PROPS(att_props), .complete = att_complete, .fl = TF_ATTACHED_ONLY};
static QObj* att_of(const Cell* c) { return c && obj_alive(c->o) ? attached_get(c->o, &t_pathview, false) : NULL; }
static void att_bool(const Cell* c, int slot, bool v) {
	QObj* a = att_of(c);
	if (a) set_bool(a, slot, v);
}

// Cells
static void cell_drop(PathView* p, Cell* c) {
	for (int i = p->all.n - 1; i >= 0; i--)
		if (p->all.d[i] == c) vec_del(&p->all, i);
	for (int i = p->on.n - 1; i >= 0; i--)
		if (p->on.d[i] == c) vec_del(&p->on, i);
	if (p->cur == c) p->cur = NULL;
	if (obj_alive(c->o) && !(c->o->fl & OF_DESTROYING)) {
		if (c->vars) item_set_parent((Item*) c->o, NULL, -1);
		else att_bool(c, PA_ONPATH, false); // the model's own item stays where it is
		if (obj_alive(c->o)) rows_release(c->o, c->vars);
	}
	obj_unref(c->o);
	free(c);
}
static void sweep(PathView* p) {
	if (p->filling || p->pending) return;
	for (int i = p->all.n - 1; i >= 0; i--)
		if (i < p->all.n && p->all.d[i] != p->cur && !p->all.d[i]->on) cell_drop(p, p->all.d[i]);
}
static void cells_clear(PathView* p) {
	while (p->all.n) cell_drop(p, p->all.d[p->all.n - 1]);
}
static Cell* cell_get(PathView* p, int idx, int z, double pc) {
	for (int i = 0; i < p->all.n; i++)
		if (p->all.d[i]->idx == idx) return p->all.d[i];
	QObj *self = &p->it.o, *vars = NULL, *d = rows_delegate(&p->r, slot_obj(self, PV_DELEGATE));
	if (!d) return NULL;
	double outer = p->making;
	p->making = pc;
	QObj* o = rows_create(&p->r, idx, d, self, &p->it, &vars);
	p->making = outer;
	if (!o || !obj_alive(self)) return NULL;
	if (!as_item(o)) {
		warn("PathView: the delegate must be an Item");
		rows_release(o, vars);
		return NULL;
	}
	Cell* c = xcalloc(1, sizeof *c);
	*c = (Cell) {obj_ref(o), vars, idx, NAN, false};
	vec_push(&p->all, c);
	if (pc < 1 && o->v[IT_Z].d == 0 && !slot_has_binding(o, IT_Z)) set_real(o, IT_Z, z);
	return c;
}
static void cell_place(PathView* p, Cell* c, double pc) {
	if (c->pc == pc || !obj_alive(c->o)) return;
	c->pc = pc;
	Item* it = (Item*) c->o;
	QObj *o = obj_ref(c->o), *a = att_of(c);
	if (a) att_attrs(p, a, pc);
	if (a && obj_alive(a)) set_bool(a, PA_ONPATH, pc < 1);
	double x, y;
	track_point(&p->t, MIN(pc, 1), &x, &y);
	if (obj_alive(o)) item_set_pos(it, x - item_w(it) / 2, y - item_h(it) / 2);
	obj_unref(o);
}
static void cell_add(PathView* p, Cell* c, int at, double pc) {
	c->on = true;
	vec_ins(&p->on, at, c);
	cell_place(p, c, pc);
}
static bool add_row(PathView* p, int idx, double pos, int at) { // false: nothing could be created
	Cell* c = cell_get(p, idx, idx + 1, pos);
	if (!c || !obj_alive(&p->it.o)) return false;
	if (c->on) return false;
	cell_add(p, c, at, pos);
	return obj_alive(&p->it.o);
}
static int index_at_offset(const PathView* p) {
	if (!p->n) return 0;
	return (int) lround(fabs(fmod(p->n - wrap(p->it.o.v[PV_OFFSET].d, p->n), p->n))) % p->n;
}
static void take_current(PathView* p) { // the caller notifies
	QObj* o = &p->it.o;
	int idx = o->v[PV_INDEX].i;
	Cell* c = valid(p) && idx >= 0 && idx < p->n ? cell_get(p, idx, idx, pos_of(p, idx)) : NULL;
	if (!obj_alive(o)) return;
	p->cur = c;
	slot_store(o, PV_CURRENT, v_obj(c ? c->o : NULL));
	if (!c) return;
	if (!c->on) cell_place(p, c, MAX(1, pos_of(p, idx)));
	att_bool(c, PA_CURRENT, true);
}
static void fill_gaps(PathView* p, int want) {
	QObj* o = &p->it.o;
	int first = 0, last = 0, max = want + o->v[PV_CACHE].i;
	double lo = 2, hi = -1, past = 1 + p->cache, before = p->range - p->cache;
	if (p->on.n >= max) return;
	bool empty = !p->on.n;
	for (int i = 0; i < p->on.n; i++) {
		double q = pos_of(p, p->on.d[i]->idx);
		if (q > hi) hi = q, last = p->on.d[i]->idx;
		if (q < lo) lo = q, first = p->on.d[i]->idx;
	}
	if (empty) {
		lo = ranged(p) ? o->v[PV_BEGIN].d : 0;
		last = ((int) lround(p->n - o->v[PV_OFFSET].d) - 1 + p->n) % p->n;
		hi = pos_of(p, last);
		first = index_at_offset(p);
	}
	int i = (last + 1) % p->n;
	double q = pos_of(p, i);
	while ((between(p, q, hi, past) || !p->on.n) && p->on.n < max) {
		if (!add_row(p, i, q, p->on.n)) break;
		last = i, hi = q;
		i = (i + 1) % p->n, q = pos_of(p, i);
	}
	i = (first + p->n - 1) % p->n, q = pos_of(p, i);
	while (obj_alive(o) && between(p, q, before, lo) && p->on.n < max) {
		if (!add_row(p, i, q, 0)) break;
		first = i, lo = q;
		i = (i + p->n - 1) % p->n, q = pos_of(p, i);
	}
	if (!obj_alive(o) || !p->on.n) return;
	for (i = first; i != last && p->on.n < max; i = (i + 1) % p->n) { // after a jump rows may be missing in the middle
		bool have = false;
		for (int k = 0; k < p->on.n; k++) have |= p->on.d[k]->idx == i;
		q = pos_of(p, i);
		if (!have && between(p, q, before, past) && !add_row(p, i, q, p->on.n)) return;
	}
}
static void refill(PathView* p) {
	QObj* o = &p->it.o;
	if (!valid(p)) return;
	if (p->filling) {
		item_polish(&p->it);
		return;
	}
	obj_ref(o);
	p->filling = true;
	p->pending = false;
	track_build(&p->t);
	for (int i = 0; i < p->on.n && obj_alive(o); i++) {
		Cell* c = p->on.d[i];
		double pos = pos_of(p, c->idx);
		cell_place(p, c, pos);
		if (pos < 1 || between(p, pos, p->range - p->cache, 1 + p->cache)) continue;
		c->on = false;
		vec_del(&p->on, i);
		i--;
	}
	if (obj_alive(o)) fill_gaps(p, shown(p));
	bool got = false;
	if (obj_alive(o)) {
		if (p->cur && !p->cur->on) cell_place(p, p->cur, MAX(1, pos_of(p, p->cur->idx)));
		else if (!p->cur) take_current(p), got = p->cur;
	}
	p->filling = false;
	if (obj_alive(o)) sweep(p);
	if (obj_alive(o) && got) slot_notify(o, PV_CURRENT);
	obj_unref(o);
}
static void regenerate(PathView* p) {
	if (p->filling) {
		p->rebuild = true;
		item_polish(&p->it);
		return;
	}
	p->rebuild = p->pending = false;
	bool had = p->cur;
	cells_clear(p);
	if (had) slot_store(&p->it.o, PV_CURRENT, v_obj(NULL));
	set_range(p);
	refill(p);
	if (had && obj_alive(&p->it.o) && !p->cur) slot_notify(&p->it.o, PV_CURRENT);
}
static void pv_polish(Item* it) {
	PathView* p = (PathView*) it;
	if (p->rebuild) regenerate(p);
	else refill(p);
}

// Offset and current row
static void move_to(PathView* p, double v) {
	QObj* o = &p->it.o;
	if (valid(p)) v = wrap(v, p->n);
	if (o->v[PV_OFFSET].d == v) return;
	o->v[PV_OFFSET].d = v;
	refill(p);
	if (obj_alive(o)) slot_notify(o, PV_OFFSET);
}
static void go_to_index(PathView* p, int idx, int reason);
static void switch_current(PathView* p, int idx, bool go) {
	QObj* o = &p->it.o;
	int was = o->v[PV_INDEX].i;
	QObj* old = p->cur ? p->cur->o : NULL;
	att_bool(p->cur, PA_CURRENT, false);
	if (!obj_alive(o)) return;
	p->cur = NULL;
	slot_store(o, PV_INDEX, v_int(idx));
	take_current(p);
	if (!obj_alive(o)) return;
	bool changed = old != (p->cur ? p->cur->o : NULL);
	if (go) go_to_index(p, idx, BY_INDEX);
	if (obj_alive(o)) sweep(p);
	if (was != idx && obj_alive(o)) slot_notify(o, PV_INDEX);
	if (changed && obj_alive(o)) slot_notify(o, PV_CURRENT);
}
static void follow_offset(PathView* p) { // the current row is the one at the highlight
	if (p->reason == BY_INDEX || !valid(p) || !strict(p)) return;
	int idx = index_at_offset(p);
	if (idx != p->it.o.v[PV_INDEX].i || !p->cur) switch_current(p, idx, false);
}
static void still(PathView* p) {
	p->nseg = 0;
	p->gliding = false;
	if (!p->down) anim_tick_stop(&p->tick);
}
static void add_seg(PathView* p, double a, double b, double ms, int ease) { p->seg[p->nseg].a = a, p->seg[p->nseg].b = b, p->seg[p->nseg].ms = MAX(ms, 0), p->seg[p->nseg++].ease = ease; }
static void go_to_index(PathView* p, int idx, int reason) {
	QObj* o = &p->it.o;
	if (!valid(p)) return;
	double n = p->n, to = fmod(n - idx, n), off = o->v[PV_OFFSET].d, half = p->t.len > 0 ? .5 * shown(p) / p->t.len : 0, ms = o->v[PV_MOVEMS].i;
	int dir = p->dir;
	bool flick = p->gliding;
	still(p);
	p->gliding = flick; // `flicking` lasts until the row is reached
	p->reason = reason;
	p->adj = 0;
	p->dir = SHORTEST;
	if (ms <= 0 || fabs(off - to) < half || (to == 0 && fabs(n - off) < half)) {
		p->gliding = false;
		obj_ref(o);
		move_to(p, to);
		if (obj_alive(o) && !p->nseg) ended(p);
		obj_unref(o);
		return;
	}
	p->t0 = now_ms();
	if (dir == POSITIVE || (dir == SHORTEST && to - off > n / 2)) {
		double way = n - to + off;
		if (to > off) add_seg(p, off, 0, ms * off / way, EASE_IN), add_seg(p, n, to, ms * (n - to) / way, off == 0 ? EASE_INOUT : EASE_OUT);
		else add_seg(p, off, to, ms, EASE_INOUT);
	} else if (dir == NEGATIVE || to - off <= -n / 2) {
		double way = n - off + to;
		if (to < off) add_seg(p, off, n, ms * (n - off) / way, to == 0 ? EASE_INOUT : EASE_IN), add_seg(p, 0, to, ms * to / way, EASE_OUT);
		else add_seg(p, off, to, ms, EASE_INOUT);
	} else add_seg(p, off, to, ms, EASE_INOUT);
	p->iseg = 0;
	anim_tick_start(&p->tick);
}
static void set_index(PathView* p, int idx) {
	idx = p->n ? (idx % p->n + p->n) % p->n : 0;
	if (!p->n || (idx == p->it.o.v[PV_INDEX].i && p->cur)) return;
	QObj* o = obj_ref(&p->it.o);
	p->reason = BY_INDEX;
	switch_current(p, idx, strict(p));
	obj_unref(o);
}
static void settle(PathView* p) { // after a drag or a flick
	if (!valid(p) || !p->on.n || !ranged(p) || (!strict(p) && p->it.o.v[PV_SNAP].i == NO_SNAP)) return;
	int idx = index_at_offset(p);
	if (strict(p) && idx != p->it.o.v[PV_INDEX].i) set_index(p, idx);
	else go_to_index(p, idx, BY_OTHER);
}
static void ended(PathView* p) {
	flag(p, PV_FLICKING, false, "flickStarted", "flickEnded");
	if (!p->steal) flag(p, PV_MOVING, false, "movementStarted", "movementEnded");
	p->dir = SHORTEST;
}
static void release(PathView* p, const PtrEvent* e);
static void on_tick(void* ud, double now) {
	PathView* p = ud;
	QObj* o = &p->it.o;
	if (p->down && item_win(&p->it) && !item_grabber(item_win(&p->it))) { // a click inside a delegate stopped the movement
		release(p, NULL);
		return;
	}
	if (!p->nseg) return;
	obj_ref(o);
	double t = now - p->t0;
	while (p->iseg < p->nseg && t >= p->seg[p->iseg].ms) t -= p->seg[p->iseg].ms, p->t0 += p->seg[p->iseg++].ms;
	bool done = p->iseg >= p->nseg;
	double v = p->seg[p->nseg - 1].b;
	if (!done) {
		double u = MAX(t, 0) / p->seg[p->iseg].ms, a = p->seg[p->iseg].a, b = p->seg[p->iseg].b;
		int ease = p->seg[p->iseg].ease;
		u = ease == EASE_IN ? u * u : ease == EASE_OUT ? u * (2 - u) : u < .5 ? 2 * u * u : 1 - 2 * (1 - u) * (1 - u);
		v = a + (b - a) * u;
	}
	v += p->adj;
	bool glide = p->gliding;
	if (done) still(p);
	move_to(p, v);
	if (obj_alive(o)) follow_offset(p);
	if (done && glide && obj_alive(o) && !p->nseg) settle(p);
	if (done && obj_alive(o) && !p->nseg) ended(p);
	obj_unref(o);
}

// Pointer
static double nearest(PathView* p, double x, double y, double* px, double* py) {
	track_build(&p->t);
	double n = MIN(p->t.len / 5, 500), best = 1e10, at = 0, fine = n > 0 ? n / (2 * p->t.len) : 1;
	track_point(&p->t, 0, px, py);
	for (int pass = 0; pass < 2; pass++) {
		double from = pass ? at - 1 : 1, to = pass ? at + 1 : n;
		for (double i = from; i < to; i += pass ? fine : 1) {
			double qx, qy;
			track_point(&p->t, CLAMP(i / n, 0, 1), &qx, &qy);
			double d = (qx - x) * (qx - x) + (qy - y) * (qy - y);
			if (d < best) best = d, at = i, *px = qx, *py = qy;
		}
	}
	return n > 0 ? CLAMP(at / n, 0, 1) : 0;
}
static Cell* cell_at(PathView* p, double x, double y) {
	for (int i = 0; i < p->on.n; i++) {
		double cx = x, cy = y;
		Item* it = (Item*) p->on.d[i]->o;
		if (!obj_alive(&it->o)) continue;
		item_map(&p->it, it, &cx, &cy);
		if (item_contains(it, cx, cy)) return p->on.d[i];
	}
	return NULL;
}
static void press(PathView* p, const PtrEvent* e) {
	if (p->down && p->press_t == e->time) return; // already seen on its way to a delegate
	p->down = p->steal = false;
	if (!valid(p) || !p->on.n || e->button != 1) return;
	p->start_pc = nearest(p, e->x, e->y, &p->start_x, &p->start_y);
	if (!cell_at(p, e->x, e->y)) {
		double m = p->it.o.v[PV_MARGIN].d;
		if (m <= 0 || fabs(e->x - p->start_x) + fabs(e->y - p->start_y) > m) return;
	}
	double all = 0;
	for (int i = 0; i < p->nseg; i++) all += p->seg[i].ms;
	bool moving = p->nseg;
	p->steal = moving && p->it.o.v[PV_FLICKING].b && all > 0 && (now_ms() - p->t0) / all < .8;
	p->down = true;
	p->nvel = 0;
	p->last_t = p->press_t = e->time;
	still(p);
	if (!moving) anim_tick_stop(&p->tick); // otherwise it watches for the end of the click
}
static bool closed(const PathView* p) {
	if (!p->t.seg.n) return false;
	const double *a = p->t.seg.d[0].p, *b = p->t.seg.d[p->t.seg.n - 1].p;
	return hypot(a[0] - b[6], a[1] - b[7]) < .5;
}
static void drag(PathView* p, const PtrEvent* e) {
	if (!p->down || !valid(p) || !p->it.o.v[PV_INTERACTIVE].b) return;
	QObj* o = obj_ref(&p->it.o);
	double x, y, pc = nearest(p, e->x, e->y, &x, &y);
	if (!p->steal) {
		if (fabs(x - p->start_x) <= DRAG_DIST && fabs(y - p->start_y) <= DRAG_DIST) goto out;
		p->steal = true;
	} else {
		double d = pc - p->start_pc;
		if (closed(p)) d -= round(d); // across the point where the path starts
		d *= shown(p);
		if (d) {
			p->reason = BY_OTHER;
			double dt = e->time - p->last_t;
			if (dt > 0) {
				if (p->nvel == 3) memmove(p->vel, p->vel + 1, sizeof(double) * 2), p->nvel--;
				p->vel[p->nvel++] = d / dt * 1000;
			}
			move_to(p, o->v[PV_OFFSET].d + d);
			if (obj_alive(o)) follow_offset(p);
		}
		flag(p, PV_MOVING, true, "movementStarted", "movementEnded");
		flag(p, PV_DRAGGING, true, "dragStarted", "dragEnded");
	}
	p->start_pc = pc;
	p->last_t = e->time;
out:
	obj_unref(o);
}
static void flick(PathView* p, double vel, double per_row) { // vel: rows per second
	const Val* v = p->it.o.v;
	double off = v[PV_OFFSET].d, acc = v[PV_DECEL].d / 10, dist, maxv = v[PV_MAXV].d, sign = vel < 0 ? -1 : 1;
	int snap = v[PV_SNAP].i;
	if (fabs(vel * per_row) > maxv || snap == SNAP_ONE) vel = sign * maxv / per_row;
	dist = MIN(p->n - 1, vel * vel / (acc * 2) + (ranged(p) && (strict(p) || snap) ? .25 : 0));
	if (ranged(p) && (strict(p) || snap)) {
		if (snap == SNAP_ONE) dist = sign > 0 ? round(.5 + off) - off : round(.5 - off) + off;
		else dist = sign > 0 ? round(dist + off) - off : round(dist - off) + off;
	}
	dist = MAX(dist, 0);
	p->adj = 0;
	p->iseg = p->nseg = 0;
	p->t0 = now_ms();
	add_seg(p, off, off + sign * dist, 2000 * dist / fabs(vel), EASE_OUT);
	p->gliding = true;
	anim_tick_start(&p->tick);
	flag(p, PV_FLICKING, true, "flickStarted", "flickEnded");
}
static void release(PathView* p, const PtrEvent* e) { // e NULL: cancelled
	if (!p->down) return;
	QObj* o = obj_ref(&p->it.o);
	p->down = p->steal = false;
	still(p);
	flag(p, PV_DRAGGING, false, "dragStarted", "dragEnded");
	if (obj_alive(o) && valid(p)) {
		double vel = 0, late = e ? e->time - p->last_t : 100, per_row = p->t.len / shown(p);
		for (int i = 0; i < p->nvel - 1; i++) vel += p->vel[i] / (p->nvel - 1);
		vel = late >= 100 || !o->v[PV_INTERACTIVE].b ? 0 : vel * (100 - late) / 100;
		if (fabs(vel * per_row) > 75) flick(p, vel, per_row);
		else settle(p);
	}
	if (obj_alive(o) && !p->nseg) ended(p);
	obj_unref(o);
}
static bool pv_press(Item* it, PtrEvent* e) {
	PathView* p = (PathView*) it;
	if (!it->o.v[PV_INTERACTIVE].b || e->button != 1) return false;
	press(p, e);
	return true;
}
static void pv_move(Item* it, PtrEvent* e) { drag((PathView*) it, e); }
static void pv_release(Item* it, PtrEvent* e) { release((PathView*) it, e); }
static void pv_cancel(Item* it) { release((PathView*) it, NULL); }
static bool pv_filter(Item* it, Item* target, PtrEvent* e) {
	PathView* p = (PathView*) it;
	if (!it->o.v[PV_INTERACTIVE].b) return false;
	if (e->kind == 0) press(p, e);
	if (e->kind != 1 || !(e->buttons & 1) || !p->down) return false;
	if (p->steal) return true;
	drag(p, e);
	return obj_alive(&it->o) && p->steal;
}

// Model
static void rows_moved(PathView* p, int from) { // positions changed: the next layout takes the delegates back
	for (int i = 0; i < p->all.n; i++) {
		p->all.d[i]->on = false;
		if (p->all.d[i]->idx >= from && p->all.d[i]->vars) rows_refresh(&p->r, p->all.d[i]->idx, p->all.d[i]->vars);
	}
	p->on.n = 0;
	p->pending = true;
	item_polish(&p->it);
}
static void model_done(PathView* p, int from, int idx, double off) {
	QObj* o = obj_ref(&p->it.o);
	int was_idx = o->v[PV_INDEX].i;
	double was_off = o->v[PV_OFFSET].d;
	if (!p->n) off = 0, still(p);
	else if (!o->v[PV_MOVING].b && !o->v[PV_FLICKING].b && strict(p)) off = fmod(p->n - idx, p->n);
	slot_store(o, PV_INDEX, v_int(idx));
	slot_store(o, PV_OFFSET, v_real(wrap(off, p->n)));
	set_range(p);
	rows_moved(p, from);
	if (!p->n) {
		p->pending = false;
		cells_clear(p);
		if (obj_alive(o)) slot_notify(o, PV_CURRENT);
	}
	if (obj_alive(o)) set_int(o, PV_COUNT, p->n);
	if (was_idx != idx && obj_alive(o)) slot_notify(o, PV_INDEX);
	if (obj_alive(o) && was_off != o->v[PV_OFFSET].d) slot_notify(o, PV_OFFSET);
	obj_unref(o);
}
static void lose_current(PathView* p) {
	if (!p->cur) return;
	att_bool(p->cur, PA_CURRENT, false);
	p->cur = NULL;
	slot_store(&p->it.o, PV_CURRENT, v_obj(NULL));
}
static void on_ins(void* ud, int at, int n) {
	PathView* p = ud;
	if (!p->ready) return;
	int idx = p->it.o.v[PV_INDEX].i;
	double off = p->it.o.v[PV_OFFSET].d;
	for (int i = 0; i < p->all.n; i++)
		if (p->all.d[i]->idx >= at) p->all.d[i]->idx += n;
	if (p->n && at <= idx) idx += n;
	else if (p->n && at > idx) off += n, p->adj += n;
	p->n += n;
	model_done(p, at, idx, off);
}
static void on_rem(void* ud, int at, int n) {
	PathView* p = ud;
	if (!p->ready) return;
	int idx = p->it.o.v[PV_INDEX].i;
	double off = p->it.o.v[PV_OFFSET].d;
	for (int i = 0; i < p->all.n; i++) {
		Cell* c = p->all.d[i];
		if (c->idx >= at + n) c->idx -= n;
		else if (c->idx >= at) c->idx = -1;
	}
	if (idx >= at + n) idx -= n;
	else if (idx >= at) idx = MAX(0, MIN(at, p->n - n - 1)), lose_current(p);
	if (at > idx) off -= n, p->adj -= n;
	p->n -= n;
	model_done(p, at, idx, off);
}
static void on_mov(void* ud, int from, int to) {
	PathView* p = ud;
	if (!p->ready) return;
	int idx = p->it.o.v[PV_INDEX].i, lo = MIN(from, to), hi = MAX(from, to), step = from < to ? -1 : 1;
	for (int i = -1; i < p->all.n; i++) {
		int* k = i < 0 ? &idx : &p->all.d[i]->idx;
		if (*k == from) *k = to;
		else if (*k >= lo && *k <= hi) *k += step;
	}
	model_done(p, lo, idx, p->it.o.v[PV_OFFSET].d);
}
static void on_rst(void* ud) {
	PathView* p = ud;
	if (!p->ready) return;
	p->n = rows_count(&p->r);
	regenerate(p);
	if (obj_alive(&p->it.o)) set_int(&p->it.o, PV_COUNT, p->n);
}
static void on_chg(void* ud, int at, int n) {
	PathView* p = ud;
	for (int i = 0; i < p->all.n; i++) {
		Cell* c = p->all.d[i];
		if (c->vars && c->idx >= at && c->idx < at + n) rows_refresh(&p->r, c->idx, c->vars);
	}
}
static void model_changed(QObj* o, int slot) {
	PathView* p = (PathView*) o;
	JSValue v = val_to_js(&o->v[slot]);
	obj_ref(o);
	if (rows_set(&p->r, v)) {
		p->n = rows_count(&p->r);
		if (p->ready) {
			still(p);
			put(o, PV_INDEX, v_int(0));
			put(o, PV_OFFSET, v_real(0));
			if (obj_alive(o)) regenerate(p);
		}
		if (obj_alive(o)) set_int(o, PV_COUNT, p->n);
	}
	JS_FreeValue(js, v);
	obj_unref(o);
}

// Properties
static void delegate_changed(QObj* o, int slot) {
	PathView* p = (PathView*) o;
	if (!p->ready) return;
	if (p->all.n) { // like new rows: back to the first
		still(p);
		put(o, PV_INDEX, v_int(0));
		put(o, PV_OFFSET, v_real(0));
	}
	if (obj_alive(o)) regenerate(p);
}
static void path_edited(void* ud) {
	PathView* p = ud;
	for (int i = 0; i < p->all.n; i++) p->all.d[i]->pc = NAN;
	if (p->ready) item_polish(&p->it);
}
static void path_changed(QObj* o, int slot) {
	PathView* p = (PathView*) o;
	track_set(&p->t, slot_obj(o, slot), path_edited, p);
	if (p->ready) regenerate(p);
}
static void range_changed(QObj* o, int slot) { refill((PathView*) o); }
static void cache_changed(QObj* o, int slot) {
	set_range((PathView*) o);
	refill((PathView*) o);
}
static bool items_set(QObj* o, int slot, const Val* v) {
	int k = v ? MAX(v->i, 1) : -1;
	if (k == o->v[slot].i) return true;
	slot_store(o, slot, v_int(k));
	if (((PathView*) o)->ready) regenerate((PathView*) o);
	if (obj_alive(o)) slot_notify(o, slot);
	return true;
}
static bool offset_set(QObj* o, int slot, const Val* v) {
	PathView* p = (PathView*) o;
	p->reason = BY_OTHER;
	move_to(p, v->d);
	if (obj_alive(o)) follow_offset(p);
	return true;
}
static bool index_set(QObj* o, int slot, const Val* v) {
	if (((PathView*) o)->ready) set_index((PathView*) o, v->i);
	else put(o, slot, v_int(v->i));
	return true;
}
static void pv_child_geom(Item* it, Item* child) { // delegates are centred on their point
	PathView* p = (PathView*) it;
	for (int i = 0; i < p->all.n; i++)
		if (p->all.d[i]->o == &child->o) {
			p->all.d[i]->pc = NAN;
			item_polish(it);
		}
}
static void pv_init(QObj* o) {
	static const ItemVt vt = {.child_geom = pv_child_geom, .polish = pv_polish, .press = pv_press, .move = pv_move, .release = pv_release, .cancel = pv_cancel, .filter = pv_filter};
	PathView* p = (PathView*) o;
	p->it.vt = &vt;
	p->range = 1;
	p->making = NAN;
	p->tick.fn = on_tick, p->tick.ud = p;
	rows_init(&p->r, &(ModelWatch) {on_ins, on_rem, on_mov, on_rst, p, on_chg});
}
static void pv_complete(QObj* o) {
	PathView* p = (PathView*) o;
	p->ready = true;
	p->n = rows_count(&p->r);
	if (p->n && o->v[PV_INDEX].i) slot_store(o, PV_OFFSET, v_real(wrap(p->n - o->v[PV_INDEX].i, p->n)));
	obj_ref(o);
	regenerate(p);
	if (obj_alive(o)) follow_offset(p);
	if (obj_alive(o)) set_int(o, PV_COUNT, p->n);
	obj_unref(o);
}
static void pv_destroy(QObj* o) {
	PathView* p = (PathView*) o;
	p->ready = false;
	anim_tick_stop(&p->tick);
	cells_clear(p);
	vec_free(&p->all);
	vec_free(&p->on);
	rows_clear(&p->r);
	track_set(&p->t, NULL, NULL, NULL);
}
static JSValue m_inc(QObj* o, int argc, JSValueConst* argv) {
	((PathView*) o)->dir = POSITIVE;
	return set_index((PathView*) o, o->v[PV_INDEX].i + 1), JS_UNDEFINED;
}
static JSValue m_dec(QObj* o, int argc, JSValueConst* argv) {
	((PathView*) o)->dir = NEGATIVE;
	return set_index((PathView*) o, o->v[PV_INDEX].i - 1), JS_UNDEFINED;
}
JSValue path_point_at(QObj* o, int argc, JSValueConst* argv) {
	Track t = {0};
	double x = 0, y = 0;
	track_set(&t, o, NULL, NULL);
	track_build(&t);
	track_point(&t, CLAMP(js_num(ARG(0)), 0, 1), &x, &y);
	track_set(&t, NULL, NULL, NULL);
	return js_make_point(x, y);
}
static JSValue m_item_index(QObj* o, int argc, JSValueConst* argv) {
	const PathView* p = (PathView*) o;
	for (int i = 0; i < p->all.n; i++)
		if (p->all.d[i]->idx == js_int(ARG(0))) return obj_js(p->all.d[i]->o);
	return JS_NULL;
}
static JSValue m_item_at(QObj* o, int argc, JSValueConst* argv) {
	Cell* c = cell_at((PathView*) o, js_num(ARG(0)), js_num(ARG(1)));
	return obj_js(c ? c->o : NULL);
}
static JSValue m_index_at(QObj* o, int argc, JSValueConst* argv) {
	Cell* c = cell_at((PathView*) o, js_num(ARG(0)), js_num(ARG(1)));
	return JS_NewInt32(js, c ? c->idx : -1);
}
static JSValue m_position(QObj* o, int argc, JSValueConst* argv) {
	PathView* p = (PathView*) o;
	int mode = js_int(ARG(1)), items = o->v[PV_ITEMS].i, n = p->n, count = shown(p);
	if (!valid(p) || mode < 0 || mode > 5 || mode == 3 || (mode == 4 && (items < 0 || n <= items))) return JS_UNDEFINED;
	int idx = ((js_int(ARG(0)) + n) % n + n) % n;
	bool snap = ranged(p);
	double off = o->v[PV_OFFSET].d, first = n - idx - (snap ? floor(count * o->v[PV_BEGIN].d) : 0);
	double last = snap ? first + count - 1 : fmod(first + count, n) - 1e-12;
	switch (mode) {
	case 0: off = first; break;
	case 1:
		off = first < last ? (first + last) / 2 : (first + last + n) / 2;
		if (snap) off = round(off);
		break;
	case 2: off = last; break;
	case 4:
		if ((first < last && (off < first || off > last)) || (off < first && off > last)) off = fmod(first - off + n, n) < fmod(off - last + n, n) ? first : last;
		break;
	case 5: off = n - idx; break;
	}
	still(p);
	return offset_set(o, PV_OFFSET, &(Val) {.d = off, .t = T_REAL}), JS_UNDEFINED;
}
static const PropDef pv_props[] = {{PV_MODEL, "model", T_VAR, .changed = model_changed}, {PV_DELEGATE, "delegate", T_OBJ, PF_COMP, .changed = delegate_changed}, {PV_PATH, "path", T_OBJ, .changed = path_changed},
    {PV_ITEMS, "pathItemCount", T_INT, PF_RESET, .def = -1, .set = items_set}, {PV_OFFSET, "offset", T_REAL, .set = offset_set}, {PV_INDEX, "currentIndex", T_INT, .set = index_set}, {PV_CURRENT, "currentItem", T_OBJ, PF_RO}, {PV_COUNT, "count", T_INT, PF_RO},
    {PV_BEGIN, "preferredHighlightBegin", T_REAL, .changed = range_changed}, {PV_END, "preferredHighlightEnd", T_REAL, .changed = range_changed}, {PV_MODE, "highlightRangeMode", T_INT, .def = STRICT_RANGE, .changed = range_changed},
    {PV_MOVEMS, "highlightMoveDuration", T_INT, .def = 300}, {PV_SNAP, "snapMode", T_INT}, {PV_INTERACTIVE, "interactive", T_BOOL, .def = 1}, {PV_MOVING, "moving", T_BOOL, PF_RO}, {PV_FLICKING, "flicking", T_BOOL, PF_RO}, {PV_DRAGGING, "dragging", T_BOOL, PF_RO},
    {PV_MARGIN, "dragMargin", T_REAL}, {PV_DECEL, "flickDeceleration", T_REAL, .def = 100}, {PV_MAXV, "maximumFlickVelocity", T_REAL, .def = 2500}, {PV_CACHE, "cacheItemCount", T_INT, .changed = cache_changed}};
static const SigDef pv_sigs[] = {{"movementStarted"}, {"movementEnded"}, {"flickStarted"}, {"flickEnded"}, {"dragStarted"}, {"dragEnded"}};
static const MethodDef pv_methods[] = {{"incrementCurrentIndex", m_inc, 0}, {"decrementCurrentIndex", m_dec, 0}, {"itemAt", m_item_at, 2}, {"itemAtIndex", m_item_index, 1}, {"indexAt", m_index_at, 2}, {"positionViewAtIndex", m_position, 2}};
static const EnumDef pv_enums[] = {{"NoHighlightRange", NO_RANGE}, {"ApplyRange", APPLY_RANGE}, {"StrictlyEnforceRange", STRICT_RANGE}, {"NoSnap", NO_SNAP}, {"SnapToItem", SNAP_ITEM}, {"SnapOneItem", SNAP_ONE},
    {"Beginning", 0}, {"Center", 1}, {"End", 2}, {"Contain", 4}, {"SnapPosition", 5}};
static TypeDef t_pathview = {.name = "PathView", .module = "QtQuick", .super = &t_item, .size = sizeof(PathView), .nslots = PV_NSLOTS, PROPS(pv_props), SIGS(pv_sigs), METHODS(pv_methods), ENUMS(pv_enums),
    .init = pv_init, .complete = pv_complete, .destroy = pv_destroy, .attached = &t_pathatt};

void reg_pathview(void) {
	type_register(&t_pathview);
	type_register(&t_interp);
}
