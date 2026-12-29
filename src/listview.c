// listview: ListView and GridView. Delegates exist only for the visible range plus a margin.
//
// Positions run along the view's axis from 0 (the first row). Sizes of rows without a delegate are estimated
// from the average; whenever the estimate of the start changes, everything is shifted so that row 0 stays at
// 0 and what is on screen does not move.
#include "flick.h"
#include "loop.h"
#include "objmodel.h"
#include <math.h>

enum { LV_MODEL = FL_NSLOTS, LV_DELEGATE, LV_COUNT, LV_CUR, LV_CURITEM, LV_LAYDIR, LV_VDIR, LV_CACHE, LV_HEADER, LV_HEADERITEM, LV_FOOTER, LV_FOOTERITEM, LV_HL, LV_HLITEM, LV_HLFOLLOW, LV_HLRANGE, LV_PBEGIN, LV_PEND, LV_NAV, LV_WRAP, LV_SNAP, LV_ADD, LV_REMOVE, LV_DISPLACED, LV_ADDD, LV_REMOVED, LV_MOVE, LV_MOVED, LV_POPULATE, LV_REUSE, LV_HLMOVE, LV_DMBEGIN, LV_DMEND, LV_DMACCESS, LV_ELAYDIR, IV_NSLOTS };
typedef struct { double from, to, t0, tf, vi, acc; bool set, up; } Glide; // a value on its way, moved as by SmoothedAnimation; seconds, but t0
enum { LV_HLRESIZE = IV_NSLOTS, LV_HLRESIZEV, LV_HLMOVEV, LV_ORIENT, LV_SPACING, LV_HEADERPOS, LV_FOOTERPOS, LV_SPROP, LV_SCRIT, LV_SDEL, LV_SLABEL, LV_CURSECT, LV_NSLOTS }; // ListView only
enum { LV_CELLW = IV_NSLOTS, LV_CELLH, LV_FLOW, GV_NSLOTS }; // GridView only
struct ItemTrans;
__attribute__((weak)) struct ItemTrans* trans_run(QObj* transition, Item* it, int index, double x0, double y0, double x1, double y1, void (*done)(void* ud, Item* it), void* ud);
__attribute__((weak)) void trans_stop(struct ItemTrans*);
typedef struct Row { int index; Item* it; QObj* vars; double pos, size, sect_size; Item* sect; struct ItemTrans* tr; double tx, ty; bool placed, fresh; } Row;
typedef struct List {
	Flick f;
	Rows r;
	Vec(Row) live;       // consecutive indices
	Row cur;             // the current row when it lies outside `live`; index -1: none
	Vec(Row) leaving;    // removed rows still playing a transition
	double avg;
	bool ready, busy, grid, cur_cleared, model_moved, first, navigating;
	bool follow; // the current item was changed: the view goes there with the highlight
	int making;          // index of the delegate being created
	double seen;         // scroll position at the last look: another one means somebody else moved the view
	int laid;            // rows when last laid out
	Glide hl, hl_size, hl_cross; // cross: a grid's other axis
	AnimTick hl_tick;
} List;
static TypeDef t_itemview, t_listview, t_gridview, t_lv_att;
enum { SV_SECTION, SV_NSLOTS };
static const PropDef sv_props[] = {{SV_SECTION, "section", T_STR}};
static TypeDef t_sectvars = {.name = "SectionContext", .size = sizeof(QObj), .nslots = SV_NSLOTS, PROPS(sv_props)};

static List* as_list(QObj* o) { return o && obj_isa(o, &t_itemview) ? (List*) o : NULL; }
#define V(l) ((l)->f.it.o.v)
static int axis(const List* l) { return l->grid ? V(l)[LV_FLOW].i == 0 : V(l)[LV_ORIENT].i == 2; } // 1: vertical
static bool reversed(const List* l) { return axis(l) ? V(l)[LV_VDIR].i == 1 : V(l)[LV_LAYDIR].i == 1; }
static double extent_of(const Item* it, int a) { return !it ? 0 : a ? item_h(it) : item_w(it); }
static double view_size(const List* l) { return extent_of(&l->f.it, axis(l)); }
static double head(const List* l) { return extent_of((Item*) slot_obj((QObj*) l, LV_HEADERITEM), axis(l)); }
static double foot(const List* l) { return extent_of((Item*) slot_obj((QObj*) l, LV_FOOTERITEM), axis(l)); }
static double scroll_get(const List* l) {
	double c = V(l)[FL_CX + axis(l)].d;
	return reversed(l) ? -c - view_size(l) : c;
}
static double to_content(const List* l, double s) { return reversed(l) ? -s - view_size(l) : s; }
static const char* section_prop(const List* l) { return l->grid ? "" : str_c(V(l)[LV_SPROP].s); }
static double spacing(const List* l) { return l->grid ? 0 : V(l)[LV_SPACING].d; }
static int columns(const List* l) {
	if (!l->grid) return 1;
	bool v = axis(l);
	double cell = V(l)[v ? LV_CELLW : LV_CELLH].d;
	return cell > 0 ? MAX(1, (int) floor((v ? item_w(&l->f.it) : item_h(&l->f.it)) / cell + 1e-6)) : 1;
}
static double line_size(const List* l) { return l->grid ? MAX(V(l)[axis(l) ? LV_CELLH : LV_CELLW].d, 1) : l->avg + spacing(l); }
static double total(const List* l) { // end of the last row
	int n = rows_count(&l->r);
	if (!n) return 0;
	if (l->grid) return (n + columns(l) - 1) / columns(l) * line_size(l);
	if (!l->live.n) return n * line_size(l) - spacing(l);
	const Row* e = &l->live.d[l->live.n - 1];
	return e->pos + e->sect_size + e->size + (n - 1 - e->index) * line_size(l);
}
static void list_extent(Flick* f, int a, double* lo, double* hi) {
	List* l = (List*) f;
	if (a != axis(l)) return;
	const Val* v = V(l);
	double b = -head(l) - v[a ? FL_TM : FL_LM].d, e = total(l) + foot(l) + v[a ? FL_BM : FL_RM].d, s = view_size(l);
	if (v[LV_HLRANGE].i == 2 && rows_count(&l->r)) { // the first and last rows can reach the highlight range
		b = MIN(b, -v[LV_PBEGIN].d);
		e = MAX(e, total(l) - (l->live.n ? l->live.d[l->live.n - 1].size : l->avg) - v[LV_PBEGIN].d + s);
	}
	double end = MAX(b, e - s);
	*lo = reversed(l) ? -end - s : b;
	*hi = reversed(l) ? -b - s : end;
}

// ---- Delegates ------------------------------------------------------------------------------
static QObj* att_of(Item* it) { return it && obj_alive(&it->o) ? attached_get(&it->o, &t_listview, false) : NULL; }
static QObj* delegate_of(List* l) { return rows_delegate(&l->r, slot_obj((QObj*) l, LV_DELEGATE)); }
static void notify_current(Item* it) {
	QObj* a = att_of(it);
	if (a) slot_notify(a, slot_find(a, "isCurrentItem"));
}
static void row_free(List* l, Row* r) {
	if (r->tr && trans_stop) trans_stop(r->tr);
	if (r->it) {
		if (obj_alive(&r->it->o)) item_set_parent(r->it, NULL, -1);
		if (obj_alive(&r->it->o)) rows_release(&r->it->o, r->vars);
		obj_unref(&r->it->o);
	}
	if (r->sect) {
		if (obj_alive(&r->sect->o)) item_set_parent(r->sect, NULL, -1);
		if (obj_alive(&r->sect->o)) obj_delete_later(&r->sect->o);
		obj_unref(&r->sect->o);
	}
	*r = (Row) {.index = -1};
}
static char* section_of(List* l, int i) {
	const char* p = section_prop(l);
	if (i < 0 || !*p) return NULL;
	JSValue v = rows_role(&l->r, i, p);
	char* s = JS_IsUndefined(v) || JS_IsNull(v) ? xstrdup("") : js_cstr(v);
	JS_FreeValue(js, v);
	if (V(l)[LV_SCRIT].i == 1) { // first character
		size_t n = 1;
		while ((s[n] & 0xc0) == 0x80) n++;
		if (*s) s[n] = 0;
	}
	return s;
}
static void row_section(List* l, Row* r) { // the label above the first row of a section
	char *me = section_of(l, r->index), *before = section_of(l, r->index - 1);
	bool want = me && slot_obj((QObj*) l, LV_SDEL) && (!before || strcmp(me, before));
	QObj* a = att_of(r->it);
	if (a && me) set_str(a, slot_find(a, "section"), me);
	if (a && obj_alive(a)) set_str(a, slot_find(a, "previousSection"), before ? before : "");
	if (!want && r->sect) {
		item_set_parent(r->sect, NULL, -1);
		obj_delete_later(&r->sect->o);
		obj_unref(&r->sect->o);
		r->sect = NULL;
	} else if (want && r->sect) {
		for (int i = 0; i < r->sect->o.nkids; i++)
			if (r->sect->o.kids[i]->type == &t_sectvars) {
				set_str(r->sect->o.kids[i], SV_SECTION, me);
				break;
			}
	} else if (want) {
		QObj *v = obj_new(&t_sectvars, NULL), *o = NULL;
		set_str(v, SV_SECTION, me);
		Creation* c = component_begin(slot_obj((QObj*) l, LV_SDEL), &l->f.body->o, v, JS_UNDEFINED, &o);
		Item* it = o ? as_item(o) : NULL;
		if (o) obj_ref(o), obj_set_parent(v, o);
		if (it) item_set_parent(it, l->f.body, -1);
		if (c) comp_finish(c);
		if (it && obj_alive(o)) r->sect = it; // keeps the reference
		else if (o) obj_unref(o);
		if (!o) obj_destroy(v);
	}
	r->sect_size = extent_of(r->sect, 1);
	free(me);
	free(before);
}
static Row row_make(List* l, int i) {
	Row r = {.index = -1};
	QObj* d = delegate_of(l);
	if (!d) return r;
	int was = l->making;
	l->making = i;
	QObj* o = rows_create(&l->r, i, d, &l->f.body->o, l->f.body, &r.vars);
	l->making = was;
	Item* it = o ? as_item(o) : NULL;
	if (!it) {
		if (o) warn("ListView: the delegate must be an Item"), obj_delete_later(o);
		return r;
	}
	obj_ref(o);
	r.index = i;
	r.it = it;
	r.fresh = true;
	row_section(l, &r);
	return r;
}
static Row* row_at(List* l, int i) {
	if (l->live.n && i >= l->live.d[0].index && i <= l->live.d[l->live.n - 1].index) return &l->live.d[i - l->live.d[0].index];
	return l->cur.it && l->cur.index == i ? &l->cur : NULL;
}

// ---- Layout --------------------------------------------------------------------------------------
typedef Vec(Row) RowVec;
static Row fetch(List* l, RowVec* pool, int i) {
	for (int k = 0; k < pool->n; k++)
		if (pool->d[k].it && pool->d[k].index == i) {
			Row r = pool->d[k];
			pool->d[k].it = NULL;
			pool->d[k].index = -1;
			if (obj_alive(&r.it->o)) return r;
			row_free(l, &r);
		}
	if (l->cur.it && l->cur.index == i) {
		Row r = l->cur;
		l->cur = (Row) {.index = -1};
		if (obj_alive(&r.it->o)) return r;
		row_free(l, &r);
	}
	return row_make(l, i);
}
static void row_measure(List* l, Row* r) {
	if (l->grid) {
		r->size = line_size(l);
		return;
	}
	r->size = extent_of(r->it, axis(l));
	r->sect_size = axis(l) ? extent_of(r->sect, 1) : 0;
}
static double far_pos(const List* l, const Row* r) { // where a row outside `live` should be: exact next to it, else by the average
	if (l->grid || !l->live.n) return r->index / columns(l) * line_size(l);
	const Row *b = &l->live.d[0], *e = &l->live.d[l->live.n - 1];
	if (r->index < b->index) return r->index ? b->pos - (b->index - r->index - 1) * line_size(l) - spacing(l) - r->sect_size - r->size : 0;
	return e->pos + e->sect_size + e->size + spacing(l) + (r->index - e->index - 1) * line_size(l);
}
static void trans_done(void* ud, Item* it) {
	List* l = ud;
	for (int i = 0; i < l->live.n; i++)
		if (l->live.d[i].it == it) {
			l->live.d[i].tr = NULL;
			item_set_pos(it, l->live.d[i].tx, l->live.d[i].ty);
			return;
		}
	if (l->cur.it == it) l->cur.tr = NULL;
	for (int i = 0; i < l->leaving.n; i++)
		if (l->leaving.d[i].it == it) {
			Row r = l->leaving.d[i];
			vec_del(&l->leaving, i);
			r.tr = NULL;
			row_free(l, &r);
			return;
		}
}
static void put_item(List* l, Row* r, double x, double y, int trans) { // trans: transition slot or 0
	Item* it = r->it;
	bool along_x = l->grid || !axis(l), along_y = l->grid || axis(l);
	if (!along_x) x = it->o.v[IT_X].d;
	if (!along_y) y = it->o.v[IT_Y].d;
	if (r->placed && r->tx == x && r->ty == y) {
		if (!r->tr && ((along_x && it->o.v[IT_X].d != x) || (along_y && it->o.v[IT_Y].d != y))) item_set_pos(it, x, y);
		return;
	}
	QObj* t = trans && trans_run ? slot_obj((QObj*) l, trans) : NULL;
	if (!t && r->tr && trans_run) t = slot_obj((QObj*) l, LV_DISPLACED); // retarget
	if (r->tr) trans_stop(r->tr), r->tr = NULL;
	double ox = r->placed ? it->o.v[IT_X].d : x, oy = r->placed ? it->o.v[IT_Y].d : y;
	r->tx = x, r->ty = y, r->placed = true;
	if (t) {
		if (!r->fresh) item_set_pos(it, ox, oy);
		else item_set_pos(it, x, y);
		r->tr = trans_run(t, it, r->index, ox, oy, x, y, trans_done, l);
		if (r->tr) return;
	}
	item_set_pos(it, x, y);
}
static void place_row(List* l, Row* r) {
	if (!r->it || !obj_alive(&r->it->o)) return;
	int a = axis(l), trans = 0;
	double p = r->pos + r->sect_size, c = 0;
	if (l->grid) {
		int n = columns(l), k = r->index % n;
		c = k * V(l)[a ? LV_CELLW : LV_CELLH].d;
		if (a && V(l)[LV_LAYDIR].i == 1) c = item_w(&l->f.it) - c - V(l)[LV_CELLW].d;
	}
	if (reversed(l)) p = -p - r->size;
	if (r->fresh) trans = l->first ? LV_POPULATE : l->model_moved ? LV_ADD : 0;
	else if (l->model_moved && r->placed) trans = slot_obj((QObj*) l, LV_ADDD) ? LV_ADDD : LV_DISPLACED;
	put_item(l, r, a ? c : p, a ? p : c, trans);
	r->fresh = false;
	if (r->sect && obj_alive(&r->sect->o)) item_set_pos(r->sect, r->sect->o.v[IT_X].d, r->pos);
}
static void shift(List* l, double d) { // renumber positions without moving anything on screen
	if (fabs(d) < .001) return;
	for (int i = 0; i < l->live.n; i++) {
		Row* r = &l->live.d[i];
		r->pos += d;
		if (r->placed) {
			double m = reversed(l) ? -d : d;
			*(axis(l) ? &r->ty : &r->tx) += m;
			if (obj_alive(&r->it->o)) set_real(&r->it->o, axis(l) ? IT_Y : IT_X, r->it->o.v[axis(l) ? IT_Y : IT_X].d + m);
		}
	}
	double m = reversed(l) ? -d : d;
	int a = axis(l);
	Axis* x = &l->f.ax[a];
	x->start += m, x->from += m, x->to += m;
	l->hl.from += d, l->hl.to += d;
	QObj* o = &l->f.it.o;
	o->v[FL_CX + a].d += m;
	l->seen = o->v[FL_CX + a].d;
	item_set_pos(l->f.body, -o->v[FL_CX].d, -o->v[FL_CY].d);
	slot_notify(o, FL_CX + a);
}
static void set_current(List* l, int i, bool move);
static void extras(List* l);
static void layout_from(List* l, int anchor, double anchor_pos) { // rebuilds `live` around a row
	RowVec pool = {0};
	for (int i = 0; i < l->live.n; i++) vec_push(&pool, l->live.d[i]);
	l->live.n = 0;
	int n = rows_count(&l->r), cols = columns(l);
	double s = scroll_get(l), vs = view_size(l), cache = MAX(V(l)[LV_CACHE].d, 0), sp = spacing(l);
	double lo = s - cache / 2 - V(l)[LV_DMBEGIN].i, hi = s + vs + cache / 2 + V(l)[LV_DMEND].i;
	QObj* self = &l->f.it.o;
	if (n && (vs > 0 || !l->grid) && delegate_of(l)) { // a list without height still makes a row, so `implicitHeight: contentHeight` can grow
		if (l->grid) {
			double ls = line_size(l);
			int from = CLAMP((int) floor(lo / ls) * cols, 0, MAX(n - 1, 0) / cols * cols), to = (int) MIN((double) n, ceil(hi / ls) * cols);
			for (int i = from; i < to && obj_alive(self); i++) {
				Row r = fetch(l, &pool, i);
				if (!r.it) break;
				r.pos = i / cols * ls;
				row_measure(l, &r);
				vec_push(&l->live, r);
			}
		} else {
			anchor = CLAMP(anchor, 0, n - 1);
			Row r = fetch(l, &pool, anchor);
			if (r.it) {
				row_measure(l, &r);
				r.pos = anchor_pos;
				vec_push(&l->live, r);
				for (int i = anchor + 1; i < n && obj_alive(self); i++) {
					Row* p = &l->live.d[l->live.n - 1];
					double at = p->pos + p->sect_size + p->size + sp;
					if (at > hi) break;
					Row q = fetch(l, &pool, i);
					if (!q.it) break;
					row_measure(l, &q);
					q.pos = at;
					vec_push(&l->live, q);
				}
				for (int i = anchor - 1; i >= 0 && obj_alive(self) && l->live.d[0].pos > lo; i--) {
					Row q = fetch(l, &pool, i);
					if (!q.it) break;
					row_measure(l, &q);
					q.pos = l->live.d[0].pos - sp - q.size - q.sect_size;
					vec_push(&l->live, q);
					memmove(&l->live.d[1], &l->live.d[0], sizeof(Row) * (size_t) (l->live.n - 1));
					l->live.d[0] = q;
				}
				double sum = 0;
				for (int i = 0; i < l->live.n; i++) sum += l->live.d[i].size + l->live.d[i].sect_size;
				l->avg = round(sum / l->live.n); // as Qt does, so estimated content sizes agree
			}
		}
		// Rows that just left the range stay a little longer, so scrolling back and forth does not rebuild them.
		for (int side = 0; side < 2 && l->live.n && !l->grid; side++)
			for (;;) {
				int want = side ? l->live.d[l->live.n - 1].index + 1 : l->live.d[0].index - 1, k = 0;
				while (k < pool.n && !(pool.d[k].it && pool.d[k].index == want)) k++;
				if (k == pool.n || !obj_alive(&pool.d[k].it->o)) break;
				Row q = pool.d[k];
				row_measure(l, &q);
				Row* e = &l->live.d[side ? l->live.n - 1 : 0];
				q.pos = side ? e->pos + e->sect_size + e->size + sp : e->pos - sp - q.size - q.sect_size;
				if (side ? q.pos > hi + cache / 2 : q.pos + q.size + q.sect_size < lo - cache / 2) break;
				pool.d[k].it = NULL;
				pool.d[k].index = -1;
				vec_push(&l->live, q);
				if (!side) {
					memmove(&l->live.d[1], &l->live.d[0], sizeof(Row) * (size_t) (l->live.n - 1));
					l->live.d[0] = q;
				}
			}
	}
	int cur = V(l)[LV_CUR].i;
	for (int i = 0; i < pool.n; i++) {
		if (!pool.d[i].it) continue;
		if (pool.d[i].index == cur && !l->cur.it && cur >= 0) l->cur = pool.d[i];
		else row_free(l, &pool.d[i]);
	}
	vec_free(&pool);
	if (l->live.n && !l->grid) shift(l, -(l->live.d[0].pos - l->live.d[0].index * (l->avg + sp)));
	else if (!l->live.n && !l->avg) l->avg = 0;
	if (l->live.n && !l->grid && l->live.d[0].index == 0) shift(l, -l->live.d[0].pos);
	for (int i = 0; i < l->live.n && obj_alive(self); i++) place_row(l, &l->live.d[i]);
	if (l->cur.it) {
		row_measure(l, &l->cur);
		l->cur.pos = far_pos(l, &l->cur);
		place_row(l, &l->cur);
	}
}
static void relayout(List* l);
static void relayout_n(List* l, int left) {
	QObj* o = &l->f.it.o;
	if (!l->ready || l->busy || !obj_alive(o) || o->fl & OF_DESTROYING) return;
	l->busy = true;
	l->laid = rows_count(&l->r);
	obj_ref(o);
	int a = axis(l);
	double vs = view_size(l);
	for (int pass = 0; pass < 3; pass++) {
		double s = scroll_get(l);
		int anchor = -1;
		double pos = 0;
		for (int i = 0; i < l->live.n && anchor < 0; i++) {
			Row* r = &l->live.d[i];
			if (r->index >= 0 && obj_alive(&r->it->o) && r->pos + r->sect_size + r->size > s) anchor = r->index, pos = r->pos;
		}
		if (s <= 0) anchor = 0, pos = 0;
		else if (anchor < 0) {
			double ls = MAX(line_size(l), 1);
			anchor = CLAMP((int) floor(s / ls), 0, MAX(rows_count(&l->r) - 1, 0));
			pos = anchor * ls;
		}
		layout_from(l, anchor, pos);
		if (!obj_alive(o)) break;
		set_real(o, FL_OX + a, reversed(l) ? -total(l) - foot(l) : -head(l));
		if (obj_alive(o)) set_real(o, FL_CW + a, head(l) + total(l) + foot(l));
		if (!obj_alive(o)) break;
		double lo, hi, c = o->v[FL_CX + a].d;
		flick_bounds(&l->f, a, &lo, &hi);
		if (l->f.ax[a].drag || l->f.ax[a].dur > 0 || (c >= lo - .01 && c <= hi + .01)) break;
		l->seen = o->v[FL_CX + a].d = CLAMP(c, lo, hi); // rows went away while scrolled past the new end, or first layout
		item_set_pos(l->f.body, -o->v[FL_CX].d, -o->v[FL_CY].d);
		slot_notify(o, FL_CX + a);
		if (!obj_alive(o)) break;
	}
	if (obj_alive(o)) {
		l->model_moved = false;
		if (l->live.n || !rows_count(&l->r)) l->first = false; // still populating while nothing could be shown
		int cur = o->v[LV_CUR].i;
		Row* r = row_at(l, cur);
		if (!r && cur >= 0 && cur < rows_count(&l->r) && delegate_of(l)) {
			l->cur = row_make(l, cur);
			if (l->cur.it) {
				row_measure(l, &l->cur);
				l->cur.pos = far_pos(l, &l->cur);
				place_row(l, &l->cur);
				r = &l->cur;
			}
		}
		Item* ci = r ? r->it : NULL;
		QObj* old = slot_obj(o, LV_CURITEM);
		if (old != (ci ? &ci->o : NULL)) {
			set_obj(o, LV_CURITEM, ci ? &ci->o : NULL);
			if (old) notify_current((Item*) old);
			if (ci) notify_current(ci);
		}
		if (obj_alive(o)) extras(l);
		if (obj_alive(o)) flick_metrics(&l->f);
	}
	l->busy = false;
	if (left && obj_alive(o) && view_size(l) != vs) relayout_n(l, left - 1); // the size follows the contents
	obj_unref(o);
}
static void relayout(List* l) { relayout_n(l, 4); }
static bool covered(const List* l) { // is the visible range already populated?
	if (!l->live.n) return rows_count(&l->r) == 0;
	const Row *b = &l->live.d[0], *e = &l->live.d[l->live.n - 1];
	double s = scroll_get(l) - V(l)[LV_DMBEGIN].i, vs = view_size(l) + V(l)[LV_DMBEGIN].i + V(l)[LV_DMEND].i, slack = V(l)[LV_CACHE].d / 4;
	return (b->index == 0 || b->pos <= s - slack) && (e->index >= rows_count(&l->r) - 1 || e->pos + e->size + e->sect_size >= s + vs + slack) && (e->index >= rows_count(&l->r) - 1 || e->pos < s + vs + V(l)[LV_CACHE].d * 1.5) && (b->index == 0 || b->pos + b->size > s - V(l)[LV_CACHE].d * 1.5);
}
static void moved(Flick* f) {
	List* l = (List*) f;
	double now = V(l)[FL_CX + axis(l)].d;
	if (!l->navigating && !l->busy && now != l->seen) l->follow = false; // a script, the wheel or a flick has taken over
	l->seen = now;
	if (l->busy || !l->ready) return;
	if (!covered(l)) relayout(l);
	else extras(l);
	if (V(l)[LV_HLRANGE].i == 2 && !l->navigating && !l->follow && V(l)[LV_CUR].i >= 0 && l->live.n && obj_alive(&f->it.o)) { // scrolling moves the current index
		double at = scroll_get(l) + V(l)[LV_PBEGIN].d;
		for (int i = 0; i < l->live.n; i++) {
			Row* r = &l->live.d[i];
			if (at < r->pos + (r->size + spacing(l)) / 2 || i == l->live.n - 1) {
				if (r->index != V(l)[LV_CUR].i) set_current(l, r->index, false);
				break;
			}
		}
	}
}
static void lv_polish(Item* it) { relayout((List*) it); }
static List* list_of_body(Item* b) { return b->par ? as_list(&b->par->o) : NULL; }
static void body_child_geom(Item* b, Item* c) {
	List* l = list_of_body(b);
	if (l && !l->busy) item_polish(&l->f.it);
}
static const ItemVt body_vt = {.child_geom = body_child_geom};

// ---- Header, footer, highlight, current section --------------------------------------------------------
static void part(List* l, int comp, int slot, int z) { // instantiates header / footer / highlight
	QObj *o = &l->f.it.o, *c = slot_obj(o, comp), *old = slot_obj(o, slot);
	if (old) {
		set_obj(o, slot, NULL);
		item_set_parent((Item*) old, NULL, -1);
		obj_delete_later(old);
	}
	if (!c) return;
	QObj* k = NULL;
	Creation* cr = component_begin(c, &l->f.body->o, NULL, JS_UNDEFINED, &k);
	Item* it = k ? as_item(k) : NULL;
	if (it) item_set_parent(it, l->f.body, slot == LV_HLITEM ? 0 : -1);
	if (cr) comp_finish(cr);
	if (it && obj_alive(k)) set_obj(o, slot, k);
}
// Milliseconds a highlight takes for a way: `vel` pixels per second, at most `ms`; negative ones do not count.
static double hl_time(double way, double vel, double ms) {
	if (vel > 0) return ms >= 0 ? MIN(way / vel * 1000, ms) : way / vel * 1000;
	return MAX(ms, 0);
}
static double glide_at(const Glide* g, double now, double* vel) {
	double t = (now - g->t0) / 1000, x;
	if (t >= g->tf) return *vel = 0, g->to;
	double tp = g->tf / 2 - g->vi / (2 * g->acc); // speeds up until then, slows down afterwards
	if (t < tp) x = .5 * g->acc * t * t + g->vi * t, *vel = g->vi + g->acc * t;
	else {
		double u = t - tp, vp = g->vi + g->acc * tp;
		x = .5 * g->acc * tp * tp + g->vi * tp + vp * u - .5 * g->acc * u * u, *vel = vp - g->acc * u;
	}
	return g->from + (g->up ? x : -x);
}
static double glide(Glide* g, double to, double vel, double max, bool* busy) {
	double now = now_ms(), v = 0, at = g->set ? glide_at(g, now, &v) : to;
	if (!g->set || g->to != to) {
		double way = fabs(to - at), tf = hl_time(way, vel, max) / 1000;
		bool up = to > at;
		if (way <= 0 || tf <= 0) return *g = (Glide) {.from = to, .to = to, .t0 = now, .set = true}, to;
		if (up != g->up) v = -v; // the speed it has is kept
		double a = .25 * tf * tf, b = .5 * v * tf - way, c = -.25 * v * v;
		*g = (Glide) {at, to, now, tf, v, (-b + sqrt(b * b - 4 * a * c)) / (2 * a), true, up};
	}
	*busy |= now < g->t0 + g->tf * 1000;
	return at;
}
static void scroll_to(List* l, double s);
// The view goes along with the highlight, as far as it takes to have it and the current item in sight.
static void track(List* l, double p, double size, const Row* r) {
	const Val* v = V(l);
	double vs = view_size(l), s = scroll_get(l), to = s, cur = r->pos, cur_end = cur + r->sect_size + r->size;
	if (v[LV_HLRANGE].i) {
		double pb = v[LV_PBEGIN].d, pe = v[LV_PEND].d;
		if (p > to + pe - size) to = p - pe + size;
		if (p < to + pb) to = p - pb;
	} else {
		if (p == r->pos + r->sect_size) p = cur, size += r->sect_size; // arrived: its section header as well
		if (p < s && cur < s) to = MAX(p, cur);
		else if (p + size >= s + vs && cur_end >= s + vs) {
			if (p + size <= cur_end) to = size > vs ? p : p + size - vs;
			else to = cur_end - cur > vs ? cur : cur_end - vs;
		}
	}
	if (!v[LV_HLRANGE].i && (p == r->pos || p == r->pos + r->sect_size)) { // arrived at an end: with the header or footer, and the margin
		double lo, hi;
		flick_bounds(&l->f, axis(l), &lo, &hi);
		int n = rows_count(&l->r), cols = columns(l);
		if (r->index / cols == (n - 1) / cols) to = to_content(l, reversed(l) ? lo : hi);
		if (r->index < cols) to = to_content(l, reversed(l) ? hi : lo);
	}
	if (fabs(to - s) < .001) return;
	l->navigating = true;
	scroll_to(l, to);
	l->navigating = false;
}
static bool hl_step_to(List* l, Item* h) { // true while it is on its way
	QObj* o = &l->f.it.o;
	Item* c = (Item*) slot_obj(o, LV_CURITEM);
	if (h) set_bool(&h->o, IT_VISIBLE, c != NULL);
	if (!obj_alive(o)) return false;
	Row* r = c ? row_at(l, o->v[LV_CUR].i) : NULL;
	if (!c) l->hl.set = l->hl_size.set = l->hl_cross.set = false; // the next one appears in its place
	if (!r || !o->v[LV_HLFOLLOW].b) return l->follow = false;
	int a = axis(l);
	if (l->f.ax[a].drag || l->f.ax[a].dur > 0) l->follow = false; // the user is moving the view
	bool busy, going = l->follow && l->ready && !l->navigating;
	double p, size, cross = 0;
	for (int pass = 0;; pass++) {
		busy = false;
		size = l->grid ? line_size(l) : extent_of(c, a);
		double to = r->pos + r->sect_size, was;
		p = glide(&l->hl, to, l->grid ? -1 : o->v[LV_HLMOVEV].d, o->v[LV_HLMOVE].i, &busy);
		if (!l->grid) size = glide(&l->hl_size, size, o->v[LV_HLRESIZEV].d, o->v[LV_HLRESIZE].i, &busy);
		else cross = glide(&l->hl_cross, c->o.v[a ? IT_X : IT_Y].d, -1, o->v[LV_HLMOVE].i, &busy);
		if (!l->follow || !going || pass == 4) break;
		was = scroll_get(l);
		track(l, p, size, r);
		if (!obj_alive(o) || (h && !obj_alive(&h->o))) return false;
		c = (Item*) slot_obj(o, LV_CURITEM);
		if (!c || !(r = row_at(l, o->v[LV_CUR].i))) return false;
		if (scroll_get(l) == was || r->pos + r->sect_size == to) break; // rows seen on the way were not as high as thought: again
	}
	if (!busy && !l->navigating) l->follow = false;
	if (!h) return busy;
	if (reversed(l)) p = -p - size;
	if (l->grid) {
		item_set_pos(h, a ? cross : p, a ? p : cross);
		if (obj_alive(o) && obj_alive(&h->o)) item_set_size(h, V(l)[LV_CELLW].d, V(l)[LV_CELLH].d);
	} else {
		set_real(&h->o, a ? IT_Y : IT_X, p);
		if (obj_alive(&h->o)) set_real(&h->o, a ? IT_H : IT_W, size);
		*(a ? &h->hset : &h->wset) = true;
	}
	return busy;
}
static void hl_place(List* l) {
	QObj *o = obj_ref(&l->f.it.o), *h = slot_obj(o, LV_HLITEM); // handlers on the way may end either
	if (h) obj_ref(h);
	bool on = hl_step_to(l, (Item*) h);
	if (obj_alive(o)) (on ? anim_tick_start : anim_tick_stop)(&l->hl_tick);
	if (h) obj_unref(h);
	obj_unref(o);
}
static void hl_step(void* ud, double now) { hl_place(ud); }
static void extras(List* l) {
	QObj* o = &l->f.it.o;
	int a = axis(l);
	Item *h = (Item*) slot_obj(o, LV_HEADERITEM), *f = (Item*) slot_obj(o, LV_FOOTERITEM);
	double s = scroll_get(l), vs = view_size(l), end = total(l);
	bool rev = reversed(l);
	if (h) {
		double p = (!l->grid && o->v[LV_HEADERPOS].i) ? MAX(s, -extent_of(h, a)) : -extent_of(h, a);
		set_real(&h->o, a ? IT_Y : IT_X, rev ? -p - extent_of(h, a) : p);
		if ((!l->grid && o->v[LV_HEADERPOS].i)) set_real(&h->o, IT_Z, 3);
	}
	if (f && obj_alive(o)) {
		double p = (!l->grid && o->v[LV_FOOTERPOS].i) ? MIN(s + vs - extent_of(f, a), end) : end;
		set_real(&f->o, a ? IT_Y : IT_X, rev ? -p - extent_of(f, a) : p);
	}
	if (obj_alive(o)) hl_place(l);
	if (obj_alive(o) && *section_prop(l)) {
		int i = 0;
		while (i < l->live.n - 1 && l->live.d[i].pos + l->live.d[i].size <= s) i++;
		char* c = l->live.n ? section_of(l, l->live.d[i].index) : NULL;
		set_str(o, LV_CURSECT, c ? c : "");
		free(c);
	}
}

// ---- Current index ---------------------------------------------------------------------------------------------
static double target_for(List* l, const Row* r, int mode) { // scroll position showing the row; NAN: already fine
	double s = scroll_get(l), vs = view_size(l), b = r->pos, e = r->pos + r->sect_size + r->size;
	const Val* v = V(l);
	switch (mode) {
	case 0: return b;
	case 1: return (b + r->sect_size + e - vs) / 2;
	case 2: return e - vs;
	case 3: return e <= s ? e - vs : b >= s + vs ? b : NAN; // any part visible
	case 5: return b - v[LV_PBEGIN].d;
	default: return b < s ? b : e > s + vs ? MIN(e - vs, b) : NAN; // whole row visible
	}
}
static void scroll_to(List* l, double s) {
	if (!l->navigating) l->follow = false; // put somewhere by a script
	double lo, hi, c = to_content(l, s);
	int a = axis(l);
	flick_bounds(&l->f, a, &lo, &hi);
	flick_to(&l->f, a, CLAMP(c, lo, hi), 0);
}
static void show_current(List* l) {
	const Val* v = V(l);
	Row* r = row_at(l, v[LV_CUR].i);
	if (!r || !v[LV_HLFOLLOW].b) return;
	double t = NAN;
	if (v[LV_HLRANGE].i) {
		double b = r->pos + r->sect_size, s = scroll_get(l), pb = v[LV_PBEGIN].d, pe = MAX(v[LV_PEND].d, pb + r->size);
		if (v[LV_HLRANGE].i == 2 && pe - pb < r->size + .01) t = b - pb;
		else if (b < s + pb) t = b - pb;
		else if (b + r->size > s + pe) t = b + r->size - pe;
	} else t = target_for(l, r, 4);
	if (isnan(t)) return;
	l->navigating = true;
	scroll_to(l, t);
	l->navigating = false;
}
static void set_current(List* l, int i, bool move) {
	QObj* o = &l->f.it.o;
	int n = rows_count(&l->r);
	if (l->ready && i >= n) return; // Qt ignores out of range indices
	if (move && l->ready && !l->busy && n != l->laid) { // rows came or went just now
		relayout(l);
		if (!obj_alive(o)) return;
	}
	if (i < 0) i = -1;
	l->cur_cleared = i < 0;
	if (o->v[LV_CUR].i == i) return;
	QObj* old = slot_obj(o, LV_CURITEM);
	o->v[LV_CUR].i = i;
	if (l->cur.it && l->cur.index != i) row_free(l, &l->cur);
	if (l->ready) {
		Row* r = row_at(l, i);
		if (!r && i >= 0 && !l->busy && delegate_of(l)) {
			l->busy = true;
			l->cur = row_make(l, i);
			l->busy = false;
			if (l->cur.it) {
				row_measure(l, &l->cur);
				l->cur.pos = far_pos(l, &l->cur);
				place_row(l, &l->cur);
				r = &l->cur;
			}
		}
		slot_store(o, LV_CURITEM, v_obj(r ? &r->it->o : NULL));
		if (old && obj_alive(old)) notify_current((Item*) old);
		if (r && obj_alive(o)) notify_current(r->it);
	}
	if (obj_alive(o)) slot_notify(o, LV_CUR);
	if (obj_alive(o) && l->ready) slot_notify(o, LV_CURITEM);
	if (obj_alive(o) && l->ready) {
		if (move) {
			if (l->f.ax[axis(l)].dur > 0) flick_stop(&l->f); // the last word counts
			l->follow = true;
		}
		hl_place(l);
	}
}
static bool cur_set(QObj* o, int slot, const Val* v) { return set_current((List*) o, v->i, true), true; }
static bool step(List* l, int d) {
	int n = rows_count(&l->r), i = V(l)[LV_CUR].i;
	if (!n) return false;
	int to = i + d;
	if (to < 0 || to >= n) {
		if (!V(l)[LV_WRAP].b || abs(d) != 1) return false;
		to = to < 0 ? n - 1 : 0;
	}
	set_current(l, to, true);
	return true;
}
static bool lv_key(Item* it, KeyEvent* e) {
	List* l = (List*) it;
	if (!e->down || !V(l)[LV_NAV].b || !V(l)[FL_INTERACTIVE].b || e->mods & ~0x20000000) return false;
	int dx = e->key == 0x01000014 ? 1 : e->key == 0x01000012 ? -1 : 0, dy = e->key == 0x01000015 ? 1 : e->key == 0x01000013 ? -1 : 0;
	if (!dx && !dy) return false;
	if (V(l)[LV_LAYDIR].i == 1) dx = -dx;
	if (V(l)[LV_VDIR].i == 1) dy = -dy;
	if (!l->grid) return (axis(l) ? dy : dx) && step(l, axis(l) ? dy : dx);
	int cols = columns(l);
	return step(l, axis(l) ? dy * cols + dx : dx * cols + dy);
}
static double snap(Flick* f, int a, double target) {
	List* l = (List*) f;
	const Val* v = V(l);
	if (a != axis(l) || (!v[LV_SNAP].i && v[LV_HLRANGE].i != 2) || !l->live.n) return target;
	double s = reversed(l) ? -target - view_size(l) : target, pb = v[LV_HLRANGE].i == 2 ? v[LV_PBEGIN].d : 0;
	if (v[LV_SNAP].i == 2) { // one row at a time, in the direction of the movement
		Row* r = row_at(l, v[LV_CUR].i);
		double from = v[LV_HLRANGE].i == 2 && r ? r->pos : f->ax[a].start, one = line_size(l);
		s = from + (s > from + one * .1 ? one : s < from - one * .1 ? -one : 0) - pb;
	}
	double best = NAN;
	for (int i = 0; i < l->live.n; i++)
		if (isnan(best) || fabs(l->live.d[i].pos - pb - s) < fabs(best - s)) best = l->live.d[i].pos - pb;
	double first = l->live.d[0].pos - pb, last = l->live.d[l->live.n - 1].pos - pb, ls = MAX(line_size(l), 1);
	if (s < first - ls / 2 || s > last + ls / 2) best = round(s / ls) * ls;
	return to_content(l, best);
}

// ---- Model -----------------------------------------------------------------------------------------------------------
static void changed_count(List* l) {
	if (obj_alive(&l->f.it.o)) set_int(&l->f.it.o, LV_COUNT, rows_count(&l->r));
	if (obj_alive(&l->f.it.o)) item_polish(&l->f.it);
}
static void renumber(List* l) {
	for (int i = 0; i < l->live.n; i++) {
		Row* r = &l->live.d[i];
		if (r->index >= 0 && r->vars) rows_refresh(&l->r, r->index, r->vars);
	}
	if (l->cur.it && l->cur.vars) rows_refresh(&l->r, l->cur.index, l->cur.vars);
	for (int i = 0; i < l->live.n && *section_prop(l); i++) {
		Row* r = &l->live.d[i];
		if (!r->it || !obj_alive(&r->it->o)) continue;
		Row x = *r; // handlers may lay the list out again: the label belongs to `x` until the row is found once more
		r->sect = NULL;
		obj_ref(&x.it->o);
		row_section(l, &x);
		r = NULL;
		for (int k = 0; k < l->live.n && !r; k++)
			if (l->live.d[k].it == x.it) r = &l->live.d[k], i = MAX(i, k);
		if (!r && l->cur.it == x.it) r = &l->cur;
		if (r && !r->sect && obj_alive(&x.it->o)) r->sect = x.sect, r->sect_size = x.sect_size;
		else if (x.sect) {
			if (obj_alive(&x.sect->o)) item_set_parent(x.sect, NULL, -1);
			if (obj_alive(&x.sect->o)) obj_delete_later(&x.sect->o);
			obj_unref(&x.sect->o);
		}
		obj_unref(&x.it->o);
	}
}
static void on_ins(void* ud, int at, int n) {
	List* l = ud;
	if (!l->ready) return;
	for (int i = 0; i < l->live.n; i++)
		if (l->live.d[i].index >= at) l->live.d[i].index += n;
	if (l->cur.it && l->cur.index >= at) l->cur.index += n;
	int cur = V(l)[LV_CUR].i;
	bool was_empty = rows_count(&l->r) == n;
	// `live` is no longer consecutive, which only layout_from() cares about: everything goes through its pool.
	l->model_moved = true;
	if (cur >= at && cur >= 0) V(l)[LV_CUR].i = cur + n;
	renumber(l);
	if (obj_alive(&l->f.it.o) && cur >= at && cur >= 0) slot_notify(&l->f.it.o, LV_CUR);
	if (obj_alive(&l->f.it.o) && cur < 0 && was_empty && !l->cur_cleared) set_current(l, 0, false);
	changed_count(l);
}
static void row_leave(List* l, Row* r) { // removed from the model
	QObj* t = trans_run ? slot_obj((QObj*) l, LV_REMOVE) : NULL;
	Item* it = r->it;
	int was = r->index;
	QObj* a = att_of(it);
	if (a) emit_name(a, "remove", 0, NULL);
	if (r->tr) trans_stop(r->tr), r->tr = NULL;
	bool delay = a && obj_alive(a) && a->v[slot_find(a, "delayRemove")].b;
	if (it && obj_alive(&it->o) && (t || delay)) {
		vec_push(&l->leaving, *r);
		Row* k = &l->leaving.d[l->leaving.n - 1];
		k->index = -1;
		k->tr = NULL;
		if (t) {
			struct ItemTrans* tr = trans_run(t, it, was, it->o.v[IT_X].d, it->o.v[IT_Y].d, it->o.v[IT_X].d, it->o.v[IT_Y].d, trans_done, l);
			for (int i = 0; i < l->leaving.n; i++)
				if (l->leaving.d[i].it == it) {
					if (tr) l->leaving.d[i].tr = tr;
					else if (!delay) trans_done(l, it);
					break;
				}
		}
		*r = (Row) {.index = -1};
		return;
	}
	row_free(l, r);
}
static void on_rem(void* ud, int at, int n) {
	List* l = ud;
	if (!l->ready) return;
	QObj* o = &l->f.it.o;
	RowVec gone = {0};
	for (int i = l->live.n - 1; i >= 0; i--) {
		Row* r = &l->live.d[i];
		if (r->index >= at + n) r->index -= n;
		else if (r->index >= at) {
			vec_push(&gone, *r);
			vec_del(&l->live, i);
		}
	}
	Row was = {.index = -1};
	if (l->cur.it && l->cur.index >= at + n) l->cur.index -= n;
	else if (l->cur.it && l->cur.index >= at) was = l->cur, l->cur = (Row) {.index = -1};
	for (int i = 0; i < gone.n; i++) row_leave(l, &gone.d[i]); // tells the delegates: only once the list is in order
	vec_free(&gone);
	row_free(l, &was);
	if (!obj_alive(o)) return;
	l->model_moved = true;
	int cur = V(l)[LV_CUR].i, count = rows_count(&l->r);
	renumber(l);
	if (!obj_alive(o)) return;
	if (cur >= at + n) V(l)[LV_CUR].i = cur - n, slot_notify(o, LV_CUR);
	else if (cur >= at) { // the current row went away: its neighbour takes over
		V(l)[LV_CUR].i = MIN(at, count - 1);
		slot_store(o, LV_CURITEM, v_obj(NULL));
		slot_notify(o, LV_CUR);
	}
	if (obj_alive(o)) changed_count(l);
}
static void on_mov(void* ud, int from, int to) {
	List* l = ud;
	if (!l->ready) return;
#define MOVED(i) ((i) == from ? to : from < to ? ((i) > from && (i) <= to ? (i) - 1 : (i)) : ((i) >= to && (i) < from ? (i) + 1 : (i)))
	for (int i = 0; i < l->live.n; i++) l->live.d[i].index = MOVED(l->live.d[i].index);
	if (l->cur.it) l->cur.index = MOVED(l->cur.index);
	int cur = V(l)[LV_CUR].i;
	l->model_moved = true;
	V(l)[LV_CUR].i = MOVED(cur);
	renumber(l);
	if (obj_alive(&l->f.it.o) && V(l)[LV_CUR].i != cur) slot_notify(&l->f.it.o, LV_CUR);
	if (obj_alive(&l->f.it.o)) item_polish(&l->f.it);
}
static void drop_all(List* l) {
	RowVec v = {0};
	for (int i = 0; i < l->live.n; i++) vec_push(&v, l->live.d[i]);
	l->live.n = 0;
	if (l->cur.it) vec_push(&v, l->cur);
	l->cur = (Row) {.index = -1};
	slot_store((QObj*) l, LV_CURITEM, v_obj(NULL));
	for (int i = 0; i < v.n; i++) row_free(l, &v.d[i]);
	vec_free(&v);
}
static void on_rst(void* ud) {
	List* l = ud;
	if (!l->ready) return;
	QObj* o = &l->f.it.o;
	drop_all(l);
	l->avg = 0;
	l->hl.set = l->hl_size.set = l->hl_cross.set = false;
	int n = rows_count(&l->r), cur = V(l)[LV_CUR].i, want = cur < n && cur >= 0 ? cur : n && !l->cur_cleared ? 0 : -1;
	if (cur != want) V(l)[LV_CUR].i = want, slot_notify(o, LV_CUR);
	if (obj_alive(o)) changed_count(l);
}
static void on_chg(void* ud, int at, int n) {
	List* l = ud;
	for (int i = at; i < at + n; i++) {
		Row* r = row_at(l, i);
		if (r && r->vars) rows_refresh(&l->r, i, r->vars);
	}
	if (*section_prop(l)) renumber(l);
}
static void to_start(List* l) {
	QObj* o = &l->f.it.o;
	int a = axis(l);
	l->seen = o->v[FL_CX + a].d = to_content(l, -head(l) - o->v[a ? FL_TM : FL_LM].d);
	item_set_pos(l->f.body, -o->v[FL_CX].d, -o->v[FL_CY].d);
}
static void model_changed(QObj* o, int slot) {
	List* l = (List*) o;
	JSValue v = val_to_js(&o->v[slot]);
	if (rows_set(&l->r, v)) {
		l->first = true;
		if (l->ready) flick_stop(&l->f);
		on_rst(l);
		if (l->ready && obj_alive(o)) { // a new model starts at the top
			to_start(l);
			slot_notify(o, FL_CX + axis(l));
			int first = rows_count(&l->r) && !l->cur_cleared ? 0 : -1;
			if (obj_alive(o) && V(l)[LV_CUR].i != first) V(l)[LV_CUR].i = first, slot_notify(o, LV_CUR);
		}
	}
	JS_FreeValue(js, v);
}
static void rebuild(QObj* o, int slot) { on_rst(o); }
static void again(QObj* o, int slot) { item_polish((Item*) o); }
static void part_changed(QObj* o, int slot) {
	List* l = (List*) o;
	if (!l->ready) return;
	part(l, slot, slot + 1, 0);
	item_polish(&l->f.it);
}
static void lv_init(QObj* o) {
	List* l = (List*) o;
	static ItemVt vt;
	vt = flick_vt;
	vt.polish = lv_polish;
	vt.key = lv_key;
	l->f.it.vt = &vt;
	l->f.it.focus_scope = true;
	l->f.body->vt = &body_vt;
	l->f.moved = moved;
	l->f.extent = list_extent;
	l->f.snap = snap;
	l->grid = o->type == &t_gridview || obj_isa(o, &t_gridview);
	l->cur.index = -1;
	l->making = -1;
	l->hl.set = l->hl_size.set = l->hl_cross.set = false;
	l->hl_tick.fn = hl_step;
	l->hl_tick.ud = l;
	l->first = true;
	rows_init(&l->r, &(ModelWatch) {on_ins, on_rem, on_mov, on_rst, l, on_chg});
	slot_store(o, FL_DIR, v_int(2));
	slot_store(o, LV_CUR, v_int(-1));
	if (l->grid) slot_store(o, LV_HLMOVE, v_int(150));
}
static void lv_complete(QObj* o) {
	List* l = (List*) o;
	int a = axis(l);
	set_int(o, FL_DIR, a ? 2 : 1);
	l->ready = true;
	part(l, LV_HEADER, LV_HEADERITEM, 0);
	part(l, LV_FOOTER, LV_FOOTERITEM, 0);
	part(l, LV_HL, LV_HLITEM, 0);
	int n = rows_count(&l->r), cur = o->v[LV_CUR].i;
	set_int(o, LV_COUNT, n);
	if (cur >= n) o->v[LV_CUR].i = n - 1, slot_notify(o, LV_CUR);
	else if (cur < 0 && n && !l->cur_cleared) o->v[LV_CUR].i = 0, slot_notify(o, LV_CUR);
	double at = o->v[FL_CX + a].d, margin = o->v[a ? FL_TM : FL_LM].d;
	if (at == 0 || at == -margin || (reversed(l) && at == -view_size(l))) to_start(l); // unless put elsewhere
	l->seen = o->v[FL_CX + a].d;
	relayout(l);
	if (obj_alive(o) && o->v[LV_CUR].i > 0) show_current(l);
}
static void lv_destroy(QObj* o) {
	List* l = (List*) o;
	l->ready = false;
	anim_tick_stop(&l->hl_tick);
	for (int i = 0; i < l->live.n; i++) {
		if (l->live.d[i].tr && trans_stop) trans_stop(l->live.d[i].tr);
		obj_unref(&l->live.d[i].it->o); // destroyed with the content item
		if (l->live.d[i].sect) obj_unref(&l->live.d[i].sect->o);
	}
	if (l->cur.it) obj_unref(&l->cur.it->o);
	if (l->cur.sect) obj_unref(&l->cur.sect->o);
	for (int i = 0; i < l->leaving.n; i++) {
		if (l->leaving.d[i].tr && trans_stop) trans_stop(l->leaving.d[i].tr);
		obj_unref(&l->leaving.d[i].it->o);
		if (l->leaving.d[i].sect) obj_unref(&l->leaving.d[i].sect->o);
	}
	vec_free(&l->live);
	vec_free(&l->leaving);
	rows_clear(&l->r);
}

// ---- Methods, attached properties -----------------------------------------------------------------------------------------
static JSValue m_inc(QObj* o, int argc, JSValueConst* argv) { return step((List*) o, 1), JS_UNDEFINED; }
static JSValue m_dec(QObj* o, int argc, JSValueConst* argv) { return step((List*) o, -1), JS_UNDEFINED; }
static JSValue m_pos_at(QObj* o, int argc, JSValueConst* argv) {
	List* l = (List*) o;
	int i = js_int(ARG(0)), mode = js_int(ARG(1)), n = rows_count(&l->r);
	if (i < 0 || i >= n || !l->ready) return JS_UNDEFINED;
	flick_stop(&l->f);
	if (o->fl & OF_COMPLETE && !l->live.n) relayout(l);
	for (int pass = 0; pass < 3 && obj_alive(o); pass++) { // estimates settle once the rows around it exist
		Row* r = row_at(l, i);
		Row guess = {.pos = i / columns(l) * line_size(l), .size = l->grid ? line_size(l) : l->avg};
		double t = target_for(l, r ? r : &guess, mode);
		if (isnan(t)) break;
		scroll_to(l, t);
		if (obj_alive(o)) relayout(l);
	}
	return JS_UNDEFINED;
}
static JSValue m_begin(QObj* o, int argc, JSValueConst* argv) {
	flick_stop((Flick*) o);
	scroll_to((List*) o, -1e9);
	return JS_UNDEFINED;
}
static JSValue m_end(QObj* o, int argc, JSValueConst* argv) {
	List* l = (List*) o;
	flick_stop(&l->f);
	for (int i = 0; i < 3 && obj_alive(o); i++) {
		scroll_to(l, 1e12);
		if (obj_alive(o)) relayout(l);
	}
	return JS_UNDEFINED;
}
static Row* hit(List* l, double x, double y) {
	for (int i = 0; i < l->live.n; i++) {
		const Val* v = l->live.d[i].it->o.v;
		if (x >= v[IT_X].d && y >= v[IT_Y].d && x < v[IT_X].d + v[IT_W].d && y < v[IT_Y].d + v[IT_H].d) return &l->live.d[i];
	}
	return NULL;
}
static JSValue m_index_at(QObj* o, int argc, JSValueConst* argv) {
	Row* r = hit((List*) o, js_num(ARG(0)), js_num(ARG(1)));
	return JS_NewInt32(js, r ? r->index : -1);
}
static JSValue m_item_at(QObj* o, int argc, JSValueConst* argv) {
	Row* r = hit((List*) o, js_num(ARG(0)), js_num(ARG(1)));
	return obj_js(r ? &r->it->o : NULL);
}
static JSValue m_item_index(QObj* o, int argc, JSValueConst* argv) {
	Row* r = row_at((List*) o, js_int(ARG(0)));
	return obj_js(r ? &r->it->o : NULL);
}
static JSValue m_layout(QObj* o, int argc, JSValueConst* argv) { return relayout((List*) o), JS_UNDEFINED; }

enum { LA_VIEW, LA_CURRENT, LA_SECT, LA_PREV, LA_NEXT, LA_DELAY, LA_NSLOTS };
static List* att_list(QObj* a) {
	Item* it = a->parent ? as_item(a->parent) : NULL;
	return it && it->par ? list_of_body(it->par) : NULL;
}
static void la_view(QObj* a, int slot) {
	List* l = att_list(a);
	if (l) slot_store(a, slot, v_obj(&l->f.it.o));
}
static void la_current(QObj* a, int slot) {
	List* l = att_list(a);
	if (!l) return;
	QObj* c = slot_obj(&l->f.it.o, LV_CURITEM);
	a->v[slot].b = c == a->parent || (l->making >= 0 && l->making == V(l)[LV_CUR].i && !row_at(l, l->making));
}
static void la_delay(QObj* a, int slot) {
	if (a->v[slot].b || !a->parent) return;
	for (Item* p = ((Item*) a->parent)->par; p; p = NULL) {
		List* l = list_of_body(p);
		for (int i = 0; l && i < l->leaving.n; i++)
			if (&l->leaving.d[i].it->o == a->parent && !l->leaving.d[i].tr) {
				trans_done(l, l->leaving.d[i].it);
				return;
			}
	}
}
static const PropDef la_props[] = {{LA_VIEW, "view", T_OBJ, PF_RO, .refresh = la_view}, {LA_CURRENT, "isCurrentItem", T_BOOL, PF_RO, .refresh = la_current}, {LA_SECT, "section", T_STR, PF_RO}, {LA_PREV, "previousSection", T_STR, PF_RO}, {LA_NEXT, "nextSection", T_STR, PF_RO}, {LA_DELAY, "delayRemove", T_BOOL, .changed = la_delay}};
static const SigDef la_sigs[] = {{"add", NULL}, {"remove", NULL}, {"pooled", NULL}, {"reused", NULL}};
static TypeDef t_lv_att = {.name = "ViewAttached", .size = sizeof(QObj), .nslots = LA_NSLOTS, PROPS(la_props), SIGS(la_sigs), .fl = TF_ATTACHED_ONLY};

#define TR(s, n) {s, n, T_OBJ}
static void laydir_changed(QObj* o, int slot) {
	set_int(o, LV_ELAYDIR, o->v[LV_LAYDIR].i);
	if (obj_alive(o)) again(o, slot);
}
static JSValue hl_item(QObj* o, int slot) { return obj_js(slot_obj(o, LV_CURITEM) ? slot_obj(o, slot) : NULL); } // in Qt there is none without a current item
static const PropDef iv_props[] = {{LV_MODEL, "model", T_VAR, .changed = model_changed}, {LV_DELEGATE, "delegate", T_OBJ, PF_COMP, .changed = rebuild}, {LV_COUNT, "count", T_INT, PF_RO}, {LV_CUR, "currentIndex", T_INT, .set = cur_set}, {LV_CURITEM, "currentItem", T_OBJ, PF_RO}, {LV_LAYDIR, "layoutDirection", T_INT, .changed = laydir_changed}, {LV_VDIR, "verticalLayoutDirection", T_INT, .changed = again}, 
	{LV_CACHE, "cacheBuffer", T_INT, .def = 320, .changed = again}, {LV_HEADER, "header", T_OBJ, PF_COMP, .changed = part_changed}, {LV_HEADERITEM, "headerItem", T_OBJ, PF_RO}, {LV_FOOTER, "footer", T_OBJ, PF_COMP, .changed = part_changed}, {LV_FOOTERITEM, "footerItem", T_OBJ, PF_RO}, {LV_HL, "highlight", T_OBJ, PF_COMP, .changed = part_changed}, {LV_HLITEM, "highlightItem", T_OBJ, PF_RO, .js_get = hl_item}, 
	{LV_HLFOLLOW, "highlightFollowsCurrentItem", T_BOOL, .def = 1, .changed = again}, {LV_HLRANGE, "highlightRangeMode", T_INT, .changed = again}, {LV_PBEGIN, "preferredHighlightBegin", T_REAL, .changed = again}, {LV_PEND, "preferredHighlightEnd", T_REAL, .changed = again}, {LV_NAV, "keyNavigationEnabled", T_BOOL, .def = 1}, {LV_WRAP, "keyNavigationWraps", T_BOOL}, {LV_SNAP, "snapMode", T_INT}, 
	TR(LV_ADD, "add"), TR(LV_REMOVE, "remove"), TR(LV_DISPLACED, "displaced"), TR(LV_ADDD, "addDisplaced"), TR(LV_REMOVED, "removeDisplaced"), TR(LV_MOVE, "move"), TR(LV_MOVED, "moveDisplaced"), TR(LV_POPULATE, "populate"), {LV_REUSE, "reuseItems", T_BOOL}, {LV_HLMOVE, "highlightMoveDuration", T_INT, .def = -1},
	{LV_DMBEGIN, "displayMarginBeginning", T_INT, .changed = again}, {LV_DMEND, "displayMarginEnd", T_INT, .changed = again}, {LV_DMACCESS, "delegateModelAccess", T_INT}, {LV_ELAYDIR, "effectiveLayoutDirection", T_INT, PF_RO}};
static const PropDef lv_props[] = {{LV_HLRESIZE, "highlightResizeDuration", T_INT, .def = -1}, {LV_HLRESIZEV, "highlightResizeVelocity", T_REAL, .def = 400}, {LV_HLMOVEV, "highlightMoveVelocity", T_REAL, .def = 400}, {LV_ORIENT, "orientation", T_INT, .def = 2, .changed = again}, {LV_SPACING, "spacing", T_REAL, .changed = again}, {LV_HEADERPOS, "headerPositioning", T_INT, .changed = again}, {LV_FOOTERPOS, "footerPositioning", T_INT, .changed = again},
    {LV_SPROP, "section.property", T_STR, .changed = rebuild}, {LV_SCRIT, "section.criteria", T_INT, .changed = rebuild}, {LV_SDEL, "section.delegate", T_OBJ, PF_COMP, .changed = rebuild}, {LV_SLABEL, "section.labelPositioning", T_INT, .def = 1}, {LV_CURSECT, "currentSection", T_STR, PF_RO}};
static const PropDef gv_props[] = {{LV_CELLW, "cellWidth", T_REAL, .def = 100, .changed = again}, {LV_CELLH, "cellHeight", T_REAL, .def = 100, .changed = again}, {LV_FLOW, "flow", T_INT, .changed = again}};
#define VIEW_METHODS {"positionViewAtIndex", m_pos_at, 2}, {"positionViewAtBeginning", m_begin, 0}, {"positionViewAtEnd", m_end, 0}, {"indexAt", m_index_at, 2}, {"itemAt", m_item_at, 2}, {"itemAtIndex", m_item_index, 1}, {"forceLayout", m_layout, 0}
static JSValue m_left(QObj* o, int argc, JSValueConst* argv) { return step((List*) o, axis((List*) o) ? -1 : -columns((List*) o)), JS_UNDEFINED; }
static JSValue m_right(QObj* o, int argc, JSValueConst* argv) { return step((List*) o, axis((List*) o) ? 1 : columns((List*) o)), JS_UNDEFINED; }
static JSValue m_up(QObj* o, int argc, JSValueConst* argv) { return step((List*) o, axis((List*) o) ? -columns((List*) o) : -1), JS_UNDEFINED; }
static JSValue m_down(QObj* o, int argc, JSValueConst* argv) { return step((List*) o, axis((List*) o) ? columns((List*) o) : 1), JS_UNDEFINED; }
static const MethodDef lv_methods[] = {VIEW_METHODS, {"incrementCurrentIndex", m_inc, 0}, {"decrementCurrentIndex", m_dec, 0}};
static const MethodDef gv_methods[] = {VIEW_METHODS, {"moveCurrentIndexLeft", m_left, 0}, {"moveCurrentIndexRight", m_right, 0}, {"moveCurrentIndexUp", m_up, 0}, {"moveCurrentIndexDown", m_down, 0}};
#define VIEW_ENUMS {"Beginning", 0}, {"Center", 1}, {"End", 2}, {"Visible", 3}, {"Contain", 4}, {"SnapPosition", 5}, {"NoHighlightRange", 0}, {"ApplyRange", 1}, {"StrictlyEnforceRange", 2}, {"NoSnap", 0}, {"TopToBottom", 0}, {"BottomToTop", 1}, {"LeftToRight", 0}, {"RightToLeft", 1}, {"VerticalTopToBottom", 2}, {"VerticalBottomToTop", 3}
static const EnumDef lv_enums[] = {VIEW_ENUMS, {"SnapToItem", 1}, {"SnapOneItem", 2}, {"Horizontal", 1}, {"Vertical", 2}, {"InlineHeader", 0}, {"OverlayHeader", 1}, {"PullBackHeader", 2}, {"InlineFooter", 0}, {"OverlayFooter", 1}, {"PullBackFooter", 2}};
static const EnumDef gv_enums[] = {VIEW_ENUMS, {"SnapToRow", 1}, {"SnapOneRow", 2}, {"FlowLeftToRight", 0}, {"FlowTopToBottom", 1}};
static const EnumDef vs_enums[] = {{"FullString", 0}, {"FirstCharacter", 1}, {"InlineLabels", 1}, {"CurrentLabelAtStart", 2}, {"NextLabelAtEnd", 4}};
static TypeDef t_itemview = {.name = "ItemView", .super = &t_flickable, .size = sizeof(List), .nslots = IV_NSLOTS, PROPS(iv_props)};
static TypeDef t_listview = {.name = "ListView", .module = "QtQuick", .super = &t_itemview, .size = sizeof(List), .nslots = LV_NSLOTS, PROPS(lv_props), METHODS(lv_methods), ENUMS(lv_enums), .init = lv_init, .complete = lv_complete, .destroy = lv_destroy, .attached = &t_lv_att};
static TypeDef t_gridview = {.name = "GridView", .module = "QtQuick", .super = &t_itemview, .size = sizeof(List), .nslots = GV_NSLOTS, PROPS(gv_props), METHODS(gv_methods), ENUMS(gv_enums), .init = lv_init, .complete = lv_complete, .destroy = lv_destroy, .attached = &t_lv_att};
void reg_listview(void);
void reg_listview(void) {
	TypeDef* t[] = {&t_sectvars, &t_itemview, &t_listview, &t_gridview};
	for (int i = 0; i < LEN(t); i++) type_register(t[i]);
	enum_register("QtQuick", "ViewSection", vs_enums, LEN(vs_enums));
}
