// objmodel: ObjectModel and DelegateModel of QtQml.Models.
#include "objmodel.h"
#include "modules.h"
#include <limits.h>

// ---- ObjectModel ------------------------------------------------------------------------------
// The rows are the objects themselves; views show them without owning them.
enum { OM_CHILDREN = RM_NSLOTS, OM_NSLOTS };
static TypeDef t_itemmodel;
static void om_index(RowModel* m, int row, int i) { // the attached index of the object in `row`
	QObj* o = js_obj(m->rows.d[row]);
	QObj* a = o ? attached_get(o, &t_itemmodel, true) : NULL;
	if (a) set_int(a, 0, i);
}
static void om_changed(QObj* o) {
	if (obj_alive(o)) slot_notify(o, OM_CHILDREN);
}
static void om_put(RowModel* m, int at, QObj* c) {
	for (int i = m->rows.n - 1; i >= at; i--) om_index(m, i, i + 1);
	QObj* a = attached_get(c, &t_itemmodel, true);
	if (a) set_int(a, 0, at);
	row_insert(m, at, obj_js(c));
	om_changed(&m->o);
}
static void om_append(QObj* o, int slot, QObj* c) {
	if (!c->parent) obj_set_parent(c, o);
	om_put((RowModel*) o, ((RowModel*) o)->rows.n, c);
}
static JSValue om_children(QObj* o, int slot) {
	RowModel* m = (RowModel*) o;
	JSValue a = js_array();
	for (int i = 0; i < m->rows.n; i++) js_push(a, JS_DupValue(js, m->rows.d[i]));
	return a;
}
static JSValue om_get(QObj* o, int argc, JSValueConst* argv) {
	RowModel* m = (RowModel*) o;
	int i = js_int(ARG(0));
	return i >= 0 && i < m->rows.n ? obj_js(js_obj(m->rows.d[i])) : JS_NULL;
}
static JSValue om_m_append(QObj* o, int argc, JSValueConst* argv) {
	QObj* c = js_obj(ARG(0));
	if (c) om_put((RowModel*) o, ((RowModel*) o)->rows.n, c);
	return JS_UNDEFINED;
}
static JSValue om_insert(QObj* o, int argc, JSValueConst* argv) {
	int i = js_int(ARG(0));
	QObj* c = js_obj(ARG(1));
	if (i < 0 || i > ((RowModel*) o)->rows.n) warn("ObjectModel: insert: index %d out of range", i);
	else if (c) om_put((RowModel*) o, i, c);
	return JS_UNDEFINED;
}
static JSValue om_move(QObj* o, int argc, JSValueConst* argv) {
	RowModel* m = (RowModel*) o;
	int from = js_int(ARG(0)), to = js_int(ARG(1)), n = argc > 2 ? js_int(argv[2]) : 1;
	if (n <= 0 || from == to) return JS_UNDEFINED;
	if (from < 0 || to < 0 || n > m->rows.n || from > m->rows.n - n || to > m->rows.n - n) return warn("ObjectModel: move: out of range"), JS_UNDEFINED;
	for (int i = MIN(from, to); i < MAX(from, to) + n; i++)
		om_index(m, i, i >= from && i < from + n ? i + to - from : i < from ? i + n : i - n);
	row_move(m, from, to, n);
	om_changed(o);
	return JS_UNDEFINED;
}
static void om_take(RowModel* m, int at, int n) {
	for (int i = at; i < m->rows.n; i++) om_index(m, i, i < at + n ? -1 : i - n);
	row_remove(m, at, n);
	om_changed(&m->o);
}
static JSValue om_remove(QObj* o, int argc, JSValueConst* argv) {
	RowModel* m = (RowModel*) o;
	int i = js_int(ARG(0)), n = argc > 1 ? js_int(argv[1]) : 1;
	if (i < 0 || n < 0 || n > m->rows.n || i > m->rows.n - n) warn("ObjectModel: remove: indices out of range [%d - %d]", i, i + n);
	else if (n) om_take(m, i, n);
	return JS_UNDEFINED;
}
static JSValue om_clear(QObj* o, int argc, JSValueConst* argv) {
	if (((RowModel*) o)->rows.n) om_take((RowModel*) o, 0, ((RowModel*) o)->rows.n);
	return JS_UNDEFINED;
}
static const PropDef oa_props[] = {{0, "index", T_INT, PF_RO, .def = -1}};
static TypeDef t_oa = {.name = "ObjectModelAttached", .size = sizeof(QObj), .nslots = 1, PROPS(oa_props), .fl = TF_ATTACHED_ONLY};
static const PropDef om_props[] = {{OM_CHILDREN, "children", T_LIST, .append = om_append, .js_get = om_children}};
static const MethodDef om_methods[] = {{"get", om_get, 1}, {"append", om_m_append, 1}, {"insert", om_insert, 2}, {"move", om_move, 3}, {"remove", om_remove, 2}, {"clear", om_clear, 0}};
static TypeDef t_itemmodel = {.name = "ObjectModel", .module = "QtQml", .super = &t_rowmodel, .size = sizeof(RowModel), .nslots = OM_NSLOTS, PROPS(om_props), METHODS(om_methods), .default_prop = "children", .attached = &t_oa};

// ---- DelegateModel -------------------------------------------------------------------------------
// `all` lists every row in display order with the groups it belongs to; the rows a view sees are those
// of one group. A RowModel row holds the address of its Ent as a double, which is exact.
enum { MAXG = 11 }; // like Qt
enum { G_ITEMS = 1, G_KEPT = 2 };
typedef struct Ent {
	int refs, src;           // src: row of the source model, -1 for inserted data
	unsigned groups;
	int idx[MAXG], old[MAXG]; // position in each group or -1; old: as last reported by changed()
	int moved;               // id of the move that touched it since then
	bool in_rows, gone;
	QObj *item, *vars, *get; // delegate and its context; result of get()
	RowModel* data;          // inserted data and the Rows over it
	Rows own;
} Ent;
typedef struct DelMod DelMod;
typedef struct { QObj o; DelMod* m; Ent* e; unsigned groups; int idx[MAXG]; QObj* mvars; } Handle; // groups, idx: last notified
typedef struct { QObj o; DelMod* m; int g; } RowGroup;
struct DelMod {
	RowModel rm;
	Rows in;
	Vec(Ent*) all;
	Vec(Handle*) hs;
	RowGroup* g[MAXG]; int ng, view, move_id;
	const Shape* shape;      // of handles, with the properties of extra groups
	bool ready, telling, syncing, again, reset;
};
enum { DM_MODEL = RM_NSLOTS, DM_DELEGATE, DM_FILTER, DM_ITEMS, DM_KEPT, DM_GROUPS, DM_ROOT, DM_NSLOTS };
enum { GR_COUNT, GR_NAME, GR_DEFAULT, GR_NSLOTS };
enum { DH_MODEL, DH_GROUPS, DH_UNRES, DH_IN, DH_IDX, DH_IN1, DH_IDX1, DH_NSLOTS }; // then two more per extra group
static TypeDef t_delmod, t_handle, t_group;
static void commit(DelMod* m);

static Ent* ent(const DelMod* m, int row) { return (Ent*) (uintptr_t) js_num(m->rm.rows.d[row]); }
static JSValue ent_js(Ent* e) { return JS_NewFloat64(js, (double) (uintptr_t) e); }
static Ent* ent_new(int src, unsigned groups) {
	Ent* e = xcalloc(1, sizeof *e);
	*e = (Ent) {.refs = 1, .src = src, .groups = groups, .own.v = JS_UNDEFINED};
	for (int g = 0; g < MAXG; g++) e->idx[g] = e->old[g] = -1;
	return e;
}
static void ent_unref(Ent* e) {
	if (--e->refs) return;
	rows_clear(&e->own);
	if (e->data) {
		if (obj_alive(&e->data->o)) obj_destroy(&e->data->o);
		obj_unref(&e->data->o);
	}
	if (e->item) obj_unref(e->item);
	free(e);
}
static void ent_forget(Ent* e) { // its delegate, if no view shows it
	if (e->item && obj_alive(e->item)) {
		Item* it = as_item(e->item);
		if (it && it->par) return;
		obj_delete_later(e->item);
	}
	if (e->item) obj_unref(e->item);
	e->item = e->vars = NULL;
}
static void regroup(DelMod* m, Ent* e, unsigned groups) {
	unsigned was = e->groups;
	e->groups = groups;
	if (!((was ^ groups) & G_KEPT) || !e->item || !obj_alive(e->item)) return;
	Item* it = as_item(e->item);
	if (groups & G_KEPT) obj_set_parent(e->item, &m->rm.o); // outlives the view
	else if (it && it->par) obj_set_parent(e->item, &it->par->o);
	else ent_forget(e);
}
static void ent_drop(DelMod* m, int i) { // out of `all`
	Ent* e = m->all.d[i];
	vec_del(&m->all, i);
	e->gone = true;
	regroup(m, e, 0);
	if (e->get && obj_alive(e->get)) obj_delete_later(e->get);
	e->get = NULL;
	ent_unref(e);
}
static unsigned defaults(const DelMod* m) {
	unsigned r = 0;
	for (int g = 0; g < m->ng; g++)
		if (m->g[g]->o.v[GR_DEFAULT].b) r |= 1u << g;
	return r;
}
static void renumber(DelMod* m) {
	int n[MAXG] = {0};
	for (int i = 0; i < m->all.n; i++)
		for (int g = 0; g < m->ng; g++) m->all.d[i]->idx[g] = m->all.d[i]->groups >> g & 1 ? n[g]++ : -1;
	QObj* o = obj_ref(&m->rm.o);
	for (int g = 0; g < m->ng && obj_alive(o); g++) set_int(&m->g[g]->o, GR_COUNT, n[g]);
	obj_unref(o);
}

// Reports what happened to group `g` since the last time: changed(removed, inserted).
static void span(JSValue list, int at, int id, int* start, int* n, int* last_id) {
	if (*n && at == *start + *n && id == *last_id) {
		JSValue o = js_at(list, js_len(list) - 1);
		js_set(o, "count", JS_NewInt32(js, ++*n));
		JS_FreeValue(js, o);
		return;
	}
	JSValue o = JS_NewObject(js);
	js_set(o, "index", JS_NewInt32(js, at));
	js_set(o, "count", JS_NewInt32(js, 1));
	if (id) js_set(o, "moveId", JS_NewInt32(js, id - 1));
	js_push(list, o);
	*start = at, *n = 1, *last_id = id;
}
typedef struct { int old; int id; } Gone;
static int by_old(const void* a, const void* b) { return ((const Gone*) a)->old - ((const Gone*) b)->old; }
static void tell(DelMod* m, int g, const Gone* lost, int nlost) {
	QObj* go = &m->g[g]->o;
	Vec(Gone) gone = {0};
	for (int i = 0; i < nlost; i++) vec_push(&gone, lost[i]);
	JSValue a[2] = {js_array(), js_array()};
	int start = 0, n = 0, id = 0;
	for (int i = 0; i < m->all.n; i++) {
		Ent* e = m->all.d[i];
		if (e->old[g] >= 0 && (e->idx[g] < 0 || e->moved)) vec_push(&gone, ((Gone) {e->old[g], e->idx[g] < 0 ? 0 : e->moved}));
		if (e->idx[g] >= 0 && (e->old[g] < 0 || e->moved)) span(a[1], e->idx[g], e->old[g] < 0 ? 0 : e->moved, &start, &n, &id);
	}
	if (gone.n) qsort(gone.d, (size_t) gone.n, sizeof(Gone), by_old);
	start = n = id = 0;
	for (int i = 0, first = 0, len = 0, last = 0; i < gone.n; i++) { // positions as if removed one span after the other
		bool more = len && gone.d[i].old == first + len && gone.d[i].id == last;
		if (more) len++;
		else first = gone.d[i].old, len = 1, last = gone.d[i].id, n = 0;
		span(a[0], more ? start + n : first - i, last, &start, &n, &id);
	}
	bool any = gone.n || js_len(a[1]);
	vec_free(&gone);
	if (any) emit_name(go, "changed", 2, (JSValueConst*) a);
	JS_FreeValue(js, a[0]);
	JS_FreeValue(js, a[1]);
}

// Makes the rows the views see equal to the filtered group.
static bool in_view(const DelMod* m, const Ent* e) { return !e->gone && e->groups >> m->view & 1; }
static void view_sync(DelMod* m) {
	if (m->syncing) {
		m->again = true;
		return;
	}
	m->syncing = true;
	QObj* o = obj_ref(&m->rm.o);
	Vec(Ent*) old = {0};
	do {
		m->again = false;
		if (m->reset) {
			m->reset = false;
			Vec(JSValue) v = {0};
			for (int i = 0; i < m->rm.rows.n; i++) {
				ent(m, i)->in_rows = false;
				vec_push(&old, ent(m, i));
			}
			for (int i = 0; i < m->all.n; i++) {
				Ent* e = m->all.d[i];
				if (!in_view(m, e)) continue;
				e->refs++, e->in_rows = true;
				vec_push(&v, ent_js(e));
			}
			row_reset(&m->rm, v.d, v.n);
			vec_free(&v);
			continue;
		}
		for (int i = m->rm.rows.n - 1; i >= 0 && obj_alive(o); i--) {
			if (in_view(m, ent(m, i))) continue;
			int k = i;
			while (k > 0 && !in_view(m, ent(m, k - 1))) k--;
			for (int j = k; j <= i; j++) {
				ent(m, j)->in_rows = false;
				vec_push(&old, ent(m, j));
			}
			row_remove(&m->rm, k, i - k + 1);
			i = k;
		}
		for (int i = 0, p = 0; obj_alive(o) && !m->again && i < m->all.n; i++) {
			Ent* e = m->all.d[i];
			if (!in_view(m, e)) continue;
			if (!e->in_rows) {
				e->refs++, e->in_rows = true;
				row_insert(&m->rm, p++, ent_js(e));
				continue;
			}
			if (ent(m, p) != e && p + 1 < m->rm.rows.n && ent(m, p + 1) == e) row_move(&m->rm, p, CLAMP(ent(m, p)->idx[m->view], p + 1, m->rm.rows.n - 1), 1);
			int at = p;
			while (at < m->rm.rows.n && ent(m, at) != e) at++;
			if (at != p && at < m->rm.rows.n) row_move(&m->rm, at, p, 1);
			p++;
		}
	} while (m->again && obj_alive(o));
	for (int i = 0; i < old.n; i++) ent_unref(old.d[i]);
	vec_free(&old);
	m->syncing = false;
	obj_unref(o);
}
static void handle_tell(Handle* h) {
	QObj* o = obj_ref(&h->o);
	Ent* e = h->e;
	unsigned was = h->groups, now = h->groups = e->groups;
	for (int g = 0; h->m && g < h->m->ng && DH_IN + 2 * g + 1 < o->shape->slots.n && obj_alive(o); g++) {
		int i = h->idx[g];
		h->idx[g] = e->idx[g];
		if ((was ^ now) >> g & 1) slot_notify(o, DH_IN + 2 * g);
		if (obj_alive(o) && i != h->idx[g]) slot_notify(o, DH_IDX + 2 * g);
	}
	if (obj_alive(o) && was != now) slot_notify(o, DH_GROUPS);
	obj_unref(o);
}
// After any change of `all`: handlers first, then the views, then the attached properties. What the
// handlers change on the way is part of the same step and is not reported again.
static void commit(DelMod* m) {
	if (!m->ready) return;
	QObj* o = obj_ref(&m->rm.o);
	renumber(m);
	if (m->telling || !obj_alive(o)) {
		obj_unref(o);
		return;
	}
	m->telling = true;
	Vec(Gone) lost[MAXG] = {0};
	for (int i = 0; i < m->rm.rows.n; i++) { // left `all` altogether, still known to the views
		Ent* e = ent(m, i);
		for (int g = 0; e->gone && g < m->ng; g++)
			if (e->old[g] >= 0) {
				vec_push(&lost[g], ((Gone) {e->old[g], 0}));
				e->old[g] = -1;
			}
	}
	for (int g = 0; g < m->ng; g++) {
		if (obj_alive(o) && sig_connected(&m->g[g]->o, sig_find(&m->g[g]->o, "changed"))) tell(m, g, lost[g].d, lost[g].n);
		vec_free(&lost[g]);
	}
	m->telling = false;
	if (obj_alive(o)) {
		for (int i = 0; i < m->all.n; i++) {
			memcpy(m->all.d[i]->old, m->all.d[i]->idx, sizeof m->all.d[i]->old);
			m->all.d[i]->moved = 0;
		}
		view_sync(m);
	}
	for (int i = 0; obj_alive(o) && i < m->hs.n; i++) handle_tell(m->hs.d[i]);
	obj_unref(o);
}

// ---- The source model
static void put_ent(DelMod* m, int at, Ent* e) { vec_ins(&m->all, at, e); }
static int place_of(const DelMod* m, int src) { // where a new source row `src` goes: before the next one, else at the end
	for (int i = 0; i < m->all.n; i++)
		if (m->all.d[i]->src == src + 1) return i;
	return m->all.n;
}
static void touch(DelMod* m, int before, int lo, int hi) { // new `index` of the rows [lo, hi] shown above `before`: the views refresh only what follows a change
	QObj* o = obj_ref(&m->rm.o);
	for (int i = 0; obj_alive(o) && i < MIN(before, m->rm.rows.n); i++)
		if (ent(m, i)->src >= lo && ent(m, i)->src <= hi) row_changed(&m->rm, i);
	obj_unref(o);
}
static void in_ins(void* ud, int at, int n) {
	DelMod* m = ud;
	if (!m->ready) return;
	int pos = place_of(m, at - 1);
	for (int i = 0; i < m->all.n; i++)
		if (m->all.d[i]->src >= at) m->all.d[i]->src += n;
	unsigned g = defaults(m);
	int before = 0;
	for (int i = 0; i < pos; i++) before += m->all.d[i]->in_rows;
	if (!(g >> m->view & 1)) before = INT_MAX;
	for (int i = 0; i < n; i++) put_ent(m, pos + i, ent_new(at + i, g));
	QObj* o = obj_ref(&m->rm.o); // a handler may destroy the model
	commit(m);
	touch(m, before, at + n, INT_MAX);
	obj_unref(o);
}
static void in_rem(void* ud, int at, int n) {
	DelMod* m = ud;
	int before = INT_MAX;
	for (int i = m->all.n - 1; i >= 0; i--) {
		Ent* e = m->all.d[i];
		if (e->in_rows && e->src >= at && e->src < at + n) before = MIN(before, e->idx[m->view]);
		if (e->src >= at + n) e->src -= n;
		else if (e->src >= at) ent_drop(m, i);
	}
	QObj* o = obj_ref(&m->rm.o); // a handler may destroy the model
	commit(m);
	touch(m, before, at, INT_MAX);
	obj_unref(o);
}
static void in_mov(void* ud, int from, int to) {
	DelMod* m = ud;
	Ent* moved = NULL;
	for (int i = m->all.n - 1; i >= 0; i--) {
		Ent* e = m->all.d[i];
		if (e->src == from) {
			moved = e;
			vec_del(&m->all, i);
		} else if (e->src > from && e->src <= to) e->src--;
		else if (e->src < from && e->src >= to) e->src++;
	}
	if (!moved) return;
	moved->src = to;
	moved->moved = ++m->move_id;
	int at = m->all.n;
	if (from > to) at = place_of(m, to);
	else for (int i = 0; i < m->all.n; i++) // downwards: after the row it now follows
		if (m->all.d[i]->src == to - 1) at = i + 1;
	put_ent(m, at, moved);
	QObj* o = obj_ref(&m->rm.o); // a handler may destroy the model
	commit(m);
	touch(m, INT_MAX, MIN(from, to), MAX(from, to));
	obj_unref(o);
}
static void in_rst(void* ud) {
	DelMod* m = ud;
	if (!m->ready) return;
	while (m->all.n) ent_drop(m, m->all.n - 1);
	unsigned g = defaults(m);
	int n = rows_count(&m->in);
	for (int i = 0; i < n; i++) vec_push(&m->all, ent_new(i, g));
	m->reset = true;
	commit(m);
}
static void in_chg(void* ud, int at, int n) {
	DelMod* m = ud;
	QObj* o = obj_ref(&m->rm.o);
	for (int i = 0; obj_alive(o) && i < m->rm.rows.n; i++) {
		int s = ent(m, i)->src;
		if (s >= at && s < at + n) row_changed(&m->rm, i);
	}
	for (int i = 0; obj_alive(o) && i < m->hs.n; i++)
		if (m->hs.d[i]->mvars && m->hs.d[i]->e->src >= 0) rows_refresh(&m->in, m->hs.d[i]->e->src, m->hs.d[i]->mvars);
	obj_unref(o);
}

// ---- Hooks for the views
static DelMod* as_dm(RowModel* m) { return m->o.type == &t_delmod ? (DelMod*) m : NULL; }
static const Rows* data_of(DelMod* m, Ent* e, int* i) {
	static Rows none;
	none.v = JS_UNDEFINED;
	*i = e && e->src >= 0 ? e->src : 0;
	return !e || (e->gone && !e->data) ? &none : e->data ? &e->own : &m->in;
}
static const Rows* hk_via(RowModel* rm, int* i) {
	DelMod* m = as_dm(rm);
	return m ? data_of(m, *i >= 0 && *i < rm->rows.n ? ent(m, *i) : NULL, i) : NULL;
}
static QObj* hk_delegate(RowModel* rm, QObj* own) { return as_dm(rm) ? slot_obj(&rm->o, DM_DELEGATE) : rm->o.type == &t_itemmodel ? &rm->o : own; }
static QObj* hk_take(RowModel* rm, int i, QObj** vars) {
	if (i < 0 || i >= rm->rows.n) return NULL;
	if (rm->o.type == &t_itemmodel) return js_obj(rm->rows.d[i]);
	DelMod* m = as_dm(rm);
	Ent* e = m ? ent(m, i) : NULL;
	if (!e || !e->item || !obj_alive(e->item)) return NULL;
	*vars = e->vars;
	return e->item;
}
static void handle_bind(Handle* h, DelMod* m, Ent* e) {
	h->m = m, h->e = e;
	e->refs++;
	h->groups = e->groups;
	memcpy(h->idx, e->idx, sizeof h->idx);
	vec_push(&m->hs, h);
}
static void hk_made(RowModel* rm, int i, QObj* o, QObj* vars) {
	DelMod* m = as_dm(rm);
	if (!m || i >= rm->rows.n) return;
	Ent* e = ent(m, i);
	if (e->item) obj_unref(e->item);
	e->item = obj_ref(o), e->vars = vars;
	QObj* h = obj_alloc(m->shape, NULL); // like attached_get, but with the properties of extra groups
	h->parent = o;
	h->att_next = o->att;
	o->att = h;
	handle_bind((Handle*) h, m, e);
	obj_complete(h);
	if (e->groups & G_KEPT) obj_set_parent(o, &rm->o);
}
static bool hk_keep(QObj* o) {
	Handle* h = (Handle*) attached_get(o, &t_delmod, false);
	if (!h || !h->m || !h->e || h->e->item != o) return false;
	if (h->e->groups & G_KEPT) return true;
	obj_unref(h->e->item);
	h->e->item = h->e->vars = NULL;
	return false;
}
static const RowHooks hooks = {hk_via, hk_delegate, hk_take, hk_made, hk_keep};

// ---- Row handles: attached properties and the results of get()
static void dh_complete(QObj* o) { // attached to something inside a delegate: find the delegate
	Handle* h = (Handle*) o;
	for (QObj* k = o->parent; k && !h->e; k = k->parent) {
		Handle* r = (Handle*) attached_get(k, &t_delmod, false);
		if (r && r->m && r->e) handle_bind(h, r->m, r->e);
	}
}
static void dh_destroy(QObj* o) {
	Handle* h = (Handle*) o;
	for (int i = 0; h->m && i < h->m->hs.n; i++)
		if (h->m->hs.d[i] == h) {
			vec_del(&h->m->hs, i);
			break;
		}
	if (h->e) {
		if (h->e->get == o) h->e->get = NULL;
		ent_unref(h->e);
	}
	if (h->mvars && obj_alive(h->mvars)) obj_destroy(h->mvars);
	if (h->mvars) obj_unref(h->mvars);
}
static JSValue dh_model(QObj* o, int slot) {
	Handle* h = (Handle*) o;
	if (!h->e || !h->m) return JS_UNDEFINED;
	if (h->e->vars && h->e->item && obj_alive(h->e->item)) return obj_js(h->e->vars);
	if (!h->mvars) {
		int i;
		const Rows* r = data_of(h->m, h->e, &i);
		h->mvars = obj_ref(rows_vars(r, i));
	}
	return obj_js(h->mvars);
}
static void dh_read(QObj* o, int slot) {
	Handle* h = (Handle*) o;
	int g = (slot - DH_IN) / 2;
	if (slot == DH_UNRES) slot_store(o, slot, v_bool(h->e && h->e->src < 0 && h->e->data));
	else if ((slot - DH_IN) % 2) slot_store(o, slot, v_int(h->e ? h->e->idx[g] : -1));
	else slot_store(o, slot, v_bool(h->e && h->e->groups >> g & 1));
}
static JSValue dh_groups(QObj* o, int slot) {
	Handle* h = (Handle*) o;
	JSValue a = js_array();
	for (int g = 0; h->e && h->m && g < h->m->ng; g++)
		if (h->e->groups >> g & 1) js_push(a, val_to_js(&h->m->g[g]->o.v[GR_NAME]));
	return a;
}
static unsigned groups_js(const DelMod* m, JSValueConst v) {
	unsigned r = 0;
	bool list = JS_IsArray(v);
	for (int i = 0, n = list ? js_len(v) : 1; i < n; i++) {
		JSValue k = list ? js_at(v, i) : JS_DupValue(js, v);
		char* s = js_cstr(k);
		for (int g = 0; g < m->ng; g++)
			if (!strcmp(s, str_c(m->g[g]->o.v[GR_NAME].s))) r |= 1u << g;
		free(s);
		JS_FreeValue(js, k);
	}
	return r;
}
static bool dh_write(QObj* o, int slot, const Val* v) {
	Handle* h = (Handle*) o;
	if (!h->e || !h->m || h->e->gone) return true;
	unsigned bit = slot == DH_GROUPS ? 0 : 1u << (slot - DH_IN) / 2;
	unsigned now = slot == DH_GROUPS ? groups_js(h->m, val_js(v)) : v->b ? h->e->groups | bit : h->e->groups & ~bit;
	if (now == h->e->groups) return true;
	regroup(h->m, h->e, now);
	commit(h->m);
	return true;
}
#define IN_DEF .t = T_BOOL, .refresh = dh_read, .set = dh_write
#define IDX_DEF .t = T_INT, .fl = PF_RO, .refresh = dh_read
static const PropDef in_def = {IN_DEF}, idx_def = {IDX_DEF};
static const PropDef dh_props[] = {{DH_MODEL, "model", T_VAR, PF_RO, .js_get = dh_model}, {DH_GROUPS, "groups", T_VAR, .js_get = dh_groups, .set = dh_write}, {DH_UNRES, "isUnresolved", T_BOOL, PF_RO, .refresh = dh_read},
	{DH_IN, "inItems", IN_DEF}, {DH_IDX, "itemsIndex", IDX_DEF}, {DH_IN1, "inPersistedItems", IN_DEF}, {DH_IDX1, "persistedItemsIndex", IDX_DEF}};
static TypeDef t_handle = {.name = "DelegateModelItem", .size = sizeof(Handle), .nslots = DH_NSLOTS, PROPS(dh_props), .complete = dh_complete, .destroy = dh_destroy, .fl = TF_ATTACHED_ONLY};

// ---- Groups
static DelMod* gm(QObj* o) { return ((RowGroup*) o)->m; }
static bool range(QObj* o, const char* what, int i, int n) {
	if (i >= 0 && n >= 0 && i <= o->v[GR_COUNT].i - n) return true;
	warn("DelegateModelGroup: %s: index out of range", what);
	return false;
}
static int arg_index(QObj* o, JSValueConst v) { // a position or an object returned by get()
	QObj* h = js_obj(v);
	return h && h->type == &t_handle ? ((Handle*) h)->e ? ((Handle*) h)->e->idx[((RowGroup*) o)->g] : -1 : js_int(v);
}
static Ent* ent_at(QObj* o, int i) {
	DelMod* m = gm(o);
	for (int k = 0; k < m->all.n; k++)
		if (i >= 0 && m->all.d[k]->idx[((RowGroup*) o)->g] == i) return m->all.d[k];
	return NULL;
}
static JSValue regroup_range(QObj* o, const char* what, int argc, JSValueConst* argv, int op) { // 0 set, 1 add, 2 remove, 3 remove from this group
	DelMod* m = gm(o);
	if (!m || !argc) return JS_UNDEFINED;
	int i = arg_index(o, argv[0]), n = op == 3 ? argc > 1 ? js_int(argv[1]) : 1 : argc > 2 ? js_int(argv[1]) : 1, g = ((RowGroup*) o)->g;
	unsigned mask = op == 3 ? 1u << g : groups_js(m, ARG(argc - 1));
	if (!range(o, what, i, n) || !n) return JS_UNDEFINED;
	Vec(Ent*) hit = {0};
	for (int k = 0; k < m->all.n; k++)
		if (m->all.d[k]->idx[g] >= i && m->all.d[k]->idx[g] < i + n) vec_push(&hit, m->all.d[k]);
	for (int k = 0; k < hit.n; k++) regroup(m, hit.d[k], !op ? mask : op == 1 ? hit.d[k]->groups | mask : hit.d[k]->groups & ~mask);
	vec_free(&hit);
	commit(m);
	return JS_UNDEFINED;
}
static JSValue gr_set(QObj* o, int argc, JSValueConst* argv) { return regroup_range(o, "setGroups", argc, argv, 0); }
static JSValue gr_add(QObj* o, int argc, JSValueConst* argv) { return regroup_range(o, "addGroups", argc, argv, 1); }
static JSValue gr_unset(QObj* o, int argc, JSValueConst* argv) { return regroup_range(o, "removeGroups", argc, argv, 2); }
static JSValue gr_remove(QObj* o, int argc, JSValueConst* argv) { return regroup_range(o, "remove", argc, argv, 3); }
static JSValue gr_get(QObj* o, int argc, JSValueConst* argv) {
	DelMod* m = gm(o);
	Ent* e = m ? ent_at(o, js_int(ARG(0))) : NULL;
	if (!e) return warn("DelegateModelGroup: get: index out of range"), JS_UNDEFINED;
	if (!e->get) {
		e->get = obj_alloc(m->shape, &m->rm.o);
		handle_bind((Handle*) e->get, m, e);
		obj_complete(e->get);
	}
	return obj_js(e->get);
}
static JSValue gr_move(QObj* o, int argc, JSValueConst* argv) {
	DelMod* m = gm(o);
	if (!m) return JS_UNDEFINED;
	int from = arg_index(o, ARG(0)), to = arg_index(o, ARG(1)), n = argc > 2 ? js_int(argv[2]) : 1, g = ((RowGroup*) o)->g;
	if (!range(o, "move", from, n) || !range(o, "move", to, n) || !n || from == to) return JS_UNDEFINED;
	Vec(Ent*) hit = {0};
	for (int k = 0; k < m->all.n;) {
		Ent* e = m->all.d[k];
		if (e->idx[g] < from || e->idx[g] >= from + n) {
			k++;
			continue;
		}
		vec_push(&hit, e);
		vec_del(&m->all, k);
	}
	int at = 0, seen = 0;
	while (at < m->all.n && (seen < to || (to == 0 && m->all.d[at]->idx[g] < 0))) seen += m->all.d[at++]->idx[g] >= 0;
	m->move_id++;
	for (int k = 0; k < hit.n; k++) {
		hit.d[k]->moved = m->move_id;
		put_ent(m, at + k, hit.d[k]);
	}
	vec_free(&hit);
	commit(m);
	return JS_UNDEFINED;
}
static Ent* insert(QObj* o, int argc, JSValueConst* argv) { // [index,] data [, groups]
	DelMod* m = gm(o);
	int a = argc && JS_IsNumber(argv[0]) ? 1 : 0, i = a ? js_int(argv[0]) : o->v[GR_COUNT].i, g = ((RowGroup*) o)->g;
	if (!m || !JS_IsObject(ARG(a)) || !range(o, "insert", i, 0)) return NULL;
	Ent* e = ent_new(-1, 1u << g | (argc > a + 1 ? groups_js(m, argv[a + 1]) : 0));
	JSValue copy = JS_NewObject(js); // roles added or changed later do not concern the caller's object
	JSPropertyEnum* p;
	uint32_t np;
	if (!JS_GetOwnPropertyNames(js, &p, &np, argv[a], JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY)) {
		for (uint32_t k = 0; k < np; k++) JS_SetProperty(js, copy, p[k].atom, JS_GetProperty(js, argv[a], p[k].atom));
		JS_FreePropertyEnum(js, p, np);
	}
	e->data = (RowModel*) obj_ref(obj_new(&t_rowmodel, NULL));
	e->data->roles = true;
	row_insert(e->data, 0, copy);
	rows_init(&e->own, &(ModelWatch) {0});
	JSValue v = obj_js(&e->data->o);
	rows_set(&e->own, v);
	JS_FreeValue(js, v);
	int at = 0;
	while (at < m->all.n && m->all.d[at]->idx[g] != i) at++;
	put_ent(m, at, e);
	e->refs++; // for the caller
	commit(m);
	return e;
}
static JSValue gr_insert(QObj* o, int argc, JSValueConst* argv) {
	Ent* e = insert(o, argc, argv);
	if (e) ent_unref(e);
	return JS_UNDEFINED;
}
static JSValue gr_create(QObj* o, int argc, JSValueConst* argv) {
	DelMod* m = gm(o);
	if (!m) return JS_UNDEFINED;
	bool have = argc == 1 && JS_IsNumber(argv[0]);
	Ent* e = have ? ent_at(o, js_int(argv[0])) : insert(o, argc, argv);
	if (!e) return JS_NULL;
	if (have) e->refs++;
	QObj *keep = obj_ref(&m->rm.o), *d = obj_alive(keep) ? slot_obj(keep, DM_DELEGATE) : NULL;
	JSValue r = JS_NULL;
	if (d && e->in_rows) {
		if (!e->item || !obj_alive(e->item)) {
			Rows rows = {.v = JS_UNDEFINED, .m = keep, .attached = true};
			QObj* vars;
			rows_create(&rows, e->idx[m->view], d, keep, NULL, &vars);
		}
		if (obj_alive(keep) && !e->gone) {
			regroup(m, e, e->groups | G_KEPT);
			commit(m);
			r = obj_js(e->item);
		}
	}
	ent_unref(e);
	obj_unref(keep);
	return r;
}
static const PropDef gr_props[] = {{GR_COUNT, "count", T_INT, PF_RO}, {GR_NAME, "name", T_STR}, {GR_DEFAULT, "includeByDefault", T_BOOL}};
static const SigDef gr_sigs[] = {{"changed", "removed,inserted"}};
static const MethodDef gr_methods[] = {{"get", gr_get, 1}, {"insert", gr_insert, 3}, {"create", gr_create, 3}, {"remove", gr_remove, 2}, {"addGroups", gr_add, 3}, {"removeGroups", gr_unset, 3}, {"setGroups", gr_set, 3}, {"move", gr_move, 3}};
static TypeDef t_group = {.name = "DelegateModelGroup", .module = "QtQml", .size = sizeof(RowGroup), .nslots = GR_NSLOTS, PROPS(gr_props), SIGS(gr_sigs), METHODS(gr_methods)};

// ---- The type
static void add_group(DelMod* m, QObj* g) {
	if (m->ng == MAXG || g->type != &t_group || m->ready) return;
	((RowGroup*) g)->m = m, ((RowGroup*) g)->g = m->ng;
	m->g[m->ng++] = (RowGroup*) g;
}
static void dm_append(QObj* o, int slot, QObj* c) {
	if (c->parent != o) obj_set_parent(c, o);
	add_group((DelMod*) o, c);
}
static JSValue dm_groups(QObj* o, int slot) {
	JSValue a = js_array();
	for (int g = 0; g < ((DelMod*) o)->ng; g++) js_push(a, obj_js(&((DelMod*) o)->g[g]->o));
	return a;
}
static void dm_filter(QObj* o, int slot) {
	DelMod* m = (DelMod*) o;
	m->view = 0;
	for (int g = 0; g < m->ng; g++)
		if (!strcmp(str_c(o->v[DM_FILTER].s), str_c(m->g[g]->o.v[GR_NAME].s))) m->view = g;
	if (m->ready) view_sync(m);
}
static void dm_model(QObj* o, int slot) {
	DelMod* m = (DelMod*) o;
	JSValue v = val_to_js(&o->v[slot]);
	if (rows_set(&m->in, v)) in_rst(m);
	JS_FreeValue(js, v);
}
static void dm_delegate(QObj* o, int slot) {
	DelMod* m = (DelMod*) o;
	if (!m->ready) return;
	for (int i = 0; i < m->all.n; i++) ent_forget(m->all.d[i]);
	m->reset = true;
	view_sync(m);
}
static void dm_init(QObj* o) {
	DelMod* m = (DelMod*) o;
	rows_init(&m->in, &(ModelWatch) {in_ins, in_rem, in_mov, in_rst, m, in_chg});
	for (int g = 0; g < 2; g++) {
		QObj* k = obj_new(&t_group, o);
		set_str(k, GR_NAME, g ? "persistedItems" : "items");
		set_bool(k, GR_DEFAULT, !g);
		add_group(m, k);
		slot_store(o, DM_ITEMS + g, v_obj(k));
	}
}
static const Shape* handle_shape(const DelMod* m) { // shapes live as long as the process: models with the same groups share one
	static struct Known { char* names; const Shape* shape; struct Known* next; }* known;
	if (m->ng <= 2) return type_shape(&t_handle);
	size_t len = 1;
	for (int g = 2; g < m->ng; g++) len += strlen(str_c(m->g[g]->o.v[GR_NAME].s)) + 1;
	char *names = xcalloc(1, len), *p = names;
	for (int g = 2; g < m->ng; g++) p += sprintf(p, "%s\n", str_c(m->g[g]->o.v[GR_NAME].s));
	for (struct Known* k = known; k; k = k->next)
		if (!strcmp(k->names, names)) {
			free(names);
			return k->shape;
		}
	Shape* s = shape_new(type_shape(&t_handle), NULL);
	for (int g = 2; g < m->ng; g++) {
		const char* n = str_c(m->g[g]->o.v[GR_NAME].s);
		char *in = NULL, *idx = NULL;
		if (asprintf(&in, "in%c%s", *n >= 'a' && *n <= 'z' ? *n - 32 : *n, *n ? n + 1 : "") < 0 || asprintf(&idx, "%sIndex", n) < 0) abort();
		shape_add_prop(s, in, T_BOOL, 0)->def = &in_def;
		shape_add_prop(s, idx, T_INT, PF_RO)->def = &idx_def;
	}
	struct Known* k = xcalloc(1, sizeof *k);
	*k = (struct Known) {names, s, known};
	known = k;
	return s;
}
static void dm_complete(QObj* o) {
	DelMod* m = (DelMod*) o;
	m->shape = handle_shape(m);
	m->ready = true;
	dm_filter(o, DM_FILTER);
	in_rst(m);
}
static void dm_destroy(QObj* o) {
	DelMod* m = (DelMod*) o;
	m->ready = false;
	for (int i = 0; i < m->hs.n; i++) m->hs.d[i]->m = NULL;
	vec_free(&m->hs);
	for (int i = 0; i < m->rm.rows.n; i++) ent_unref(ent(m, i));
	m->rm.rows.n = 0; // numbers: nothing to release
	for (int i = 0; i < m->all.n; i++) m->all.d[i]->get = NULL, ent_unref(m->all.d[i]);
	vec_free(&m->all);
	rows_clear(&m->in);
}
static JSValue dm_index(QObj* o, int argc, JSValueConst* argv) { return JS_DupValue(js, ARG(0)); }
static const PropDef dm_props[] = {{DM_MODEL, "model", T_VAR, .changed = dm_model}, {DM_DELEGATE, "delegate", T_OBJ, PF_COMP, .changed = dm_delegate}, {DM_FILTER, "filterOnGroup", T_STR, .sdef = "items", .changed = dm_filter},
	{DM_ITEMS, "items", T_OBJ, PF_RO}, {DM_KEPT, "persistedItems", T_OBJ, PF_RO}, {DM_GROUPS, "groups", T_LIST, .append = dm_append, .js_get = dm_groups}, {DM_ROOT, "rootIndex", T_VAR}};
static const MethodDef dm_methods[] = {{"modelIndex", dm_index, 1}};
static TypeDef t_delmod = {.name = "DelegateModel", .module = "QtQml", .super = &t_rowmodel, .size = sizeof(DelMod), .nslots = DM_NSLOTS, PROPS(dm_props), METHODS(dm_methods), .default_prop = "delegate", .init = dm_init, .complete = dm_complete, .destroy = dm_destroy, .attached = &t_handle};

void reg_objmodel(void);
void reg_objmodel(void) {
	TypeDef* t[] = {&t_itemmodel, &t_group, &t_delmod};
	for (int i = 0; i < LEN(t); i++) type_register(t[i]);
	row_hooks = &hooks;
}
