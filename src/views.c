// views: Repeater, Loader, Instantiator, Variants.
#include "loop.h"
#include "objmodel.h"
#include "modules.h"

// ---- Repeater, Instantiator ----------------------------------------------------------------
// Both keep one object per row; only the parenting and the names of their signals differ.
// Handlers run while objects come and go and may change the model again: positions do not outlive a call, ids do.
typedef struct { QObj* o; QObj* vars; unsigned id; } Entry;
typedef struct { Rows r; Vec(Entry) e; bool ready, building, clearing, dirty /* rebuild once more */; unsigned ids, changes; QObj* self; } Pool;
static int pool_live(const Pool* p) {
	int n = 0;
	for (int i = 0; i < p->e.n; i++) n += p->e.d[i].o != NULL;
	return n;
}
enum { RP_MODEL = ITEM_NSLOTS, RP_DELEGATE, RP_COUNT, RP_NSLOTS };
enum { IN_MODEL, IN_DELEGATE, IN_COUNT, IN_ACTIVE, IN_ASYNC, IN_OBJECT, IN_NSLOTS };
typedef struct { Item it; Pool p; } Repeater;
typedef struct { QObj o; Pool p; } Inst;
static TypeDef t_repeater;
static bool is_rep(const Pool* p) { return p->self->type == &t_repeater; }
static void pool_signal(Pool* p, const char* sig, int i, QObj* o) {
	JSValue a[2] = {JS_NewInt32(js, i), obj_js(o)};
	emit_name(p->self, sig, 2, (JSValueConst*) a);
	JS_FreeValue(js, a[1]);
}
static QObj* pool_delegate(Pool* p) { return slot_obj(p->self, is_rep(p) ? (int) RP_DELEGATE : (int) IN_DELEGATE); }
static bool pool_on(Pool* p) { return p->ready && obj_alive(p->self) && (is_rep(p) || p->self->v[IN_ACTIVE].b); }
static void pool_place(Pool* p, int i) { // stacking: rows in order, all before the repeater
	if (!is_rep(p) || !p->e.d[i].o) return;
	Item *it = as_item(p->e.d[i].o), *ref = NULL;
	bool after = true;
	for (int k = i - 1; k >= 0 && !ref; k--) ref = p->e.d[k].o ? as_item(p->e.d[k].o) : NULL;
	if (!ref) after = false;
	for (int k = i + 1; k < p->e.n && !ref; k++) ref = p->e.d[k].o ? as_item(p->e.d[k].o) : NULL;
	if (!ref) ref = (Item*) p->self;
	if (it && it->par == ref->par) item_restack(it, ref, after);
}
static int pool_find(const Pool* p, unsigned id, int hint) {
	if (hint >= 0 && hint < p->e.n && p->e.d[hint].id == id) return hint;
	for (int i = 0; i < p->e.n; i++)
		if (p->e.d[i].id == id) return i;
	return -1;
}
static void pool_release(Pool* p, Entry e) {
	if (obj_alive(e.o)) {
		Item* it = as_item(e.o);
		if (it && is_rep(p)) item_set_parent(it, NULL, -1); // out of layouts right away
		rows_release(e.o, e.vars);
	}
	obj_unref(e.o);
}
static void pool_make(Pool* p, int i) {
	QObj* d = rows_delegate(&p->r, pool_delegate(p));
	if (!d) return;
	Item* vis = is_rep(p) ? ((Item*) p->self)->par : NULL;
	Entry e = {.id = p->e.d[i].id};
	unsigned changes = p->changes;
	e.o = rows_create(&p->r, i, d, vis ? &vis->o : p->self, vis, &e.vars);
	if (!e.o) return;
	obj_ref(e.o);
	i = pool_find(p, e.id, i);
	if (i < 0) return pool_release(p, e); // the row went away meanwhile
	p->e.d[i] = e;
	if (changes != p->changes && e.vars) {
		rows_refresh(&p->r, i, e.vars);
		i = pool_find(p, e.id, i);
	}
	if (i < 0) return;
	pool_place(p, i);
	i = pool_find(p, e.id, i);
	if (i >= 0) pool_signal(p, is_rep(p) ? "itemAdded" : "objectAdded", i, e.o);
}
static void pool_drop(Pool* p, Entry e, int i) { // already out of the list
	if (!e.o) return;
	if (obj_alive(e.o) && obj_alive(p->self)) pool_signal(p, is_rep(p) ? "itemRemoved" : "objectRemoved", i, e.o);
	pool_release(p, e);
}
static void pool_count(Pool* p) {
	if (!obj_alive(p->self)) return;
	set_int(p->self, is_rep(p) ? (int) RP_COUNT : (int) IN_COUNT, is_rep(p) ? rows_count(&p->r) : pool_live(p));
	if (!is_rep(p) && obj_alive(p->self)) set_obj(p->self, IN_OBJECT, p->e.n && p->e.d[0].o ? p->e.d[0].o : NULL);
}
static bool pool_deaf(Pool* p) { return p->dirty || p->clearing || !pool_on(p); } // the rows are read again later, or not at all
static void pool_refresh(Pool* p, int from, int to) {
	for (int i = from; i < to && i < p->e.n; i++)
		if (p->e.d[i].vars) rows_refresh(&p->r, i, p->e.d[i].vars);
}
static void pool_open(Pool* p, int at, int n) { // room for n rows
	vec_grow(&p->e, n);
	memmove(&p->e.d[at + n], &p->e.d[at], sizeof(Entry) * (size_t) (p->e.n - at));
	for (int i = 0; i < n; i++) p->e.d[at + i] = (Entry) {.id = ++p->ids};
	p->e.n += n;
}
static void pool_fill(Pool* p, unsigned id, int at, int n) { // the rows `id` and following, once at `at`
	for (int k = 0; k < n && !pool_deaf(p); k++) {
		int i = pool_find(p, id + (unsigned) k, at + k);
		if (i >= 0) at = i - k, pool_make(p, i);
	}
}
static void pool_rebuild(Pool* p) {
	if (!p->ready || !obj_alive(p->self)) return;
	p->dirty = true;
	if (p->building) return;
	p->building = true;
	QObj* self = obj_ref(p->self);
	for (int left = 50; p->dirty && obj_alive(self); left--) {
		if (!left) {
			static bool told;
			if (!told) warn("%s: the model changes each time its delegates are created", self->type->name);
			told = true;
			break;
		}
		p->clearing = true;
		while (p->e.n) {
			Entry e = p->e.d[--p->e.n];
			pool_drop(p, e, p->e.n);
		}
		p->clearing = p->dirty = false;
		int n = pool_on(p) ? rows_count(&p->r) : 0;
		if (!n) continue;
		pool_open(p, 0, n);
		pool_fill(p, p->ids - (unsigned) n + 1, 0, n);
	}
	p->building = p->dirty = false;
	pool_count(p);
	obj_unref(self);
}
static void on_ins(void* ud, int at, int n) {
	Pool* p = ud;
	if (pool_deaf(p)) return;
	if (at > p->e.n) return pool_rebuild(p);
	QObj* self = obj_ref(p->self);
	p->changes++;
	pool_open(p, at, n);
	unsigned id = p->ids - (unsigned) n + 1;
	pool_refresh(p, at + n, p->e.n);
	pool_fill(p, id, at, n);
	if (!p->building) pool_count(p);
	obj_unref(self);
}
static void on_rem(void* ud, int at, int n) {
	Pool* p = ud;
	if (pool_deaf(p)) return;
	if (at + n > p->e.n) return pool_rebuild(p);
	QObj* self = obj_ref(p->self);
	p->changes++;
	Entry one, *gone = n > 1 ? xmalloc(sizeof(Entry) * (size_t) n) : &one; // all out first, so that positions match the model's in the handlers
	memcpy(gone, &p->e.d[at], sizeof(Entry) * (size_t) n);
	memmove(&p->e.d[at], &p->e.d[at + n], sizeof(Entry) * (size_t) (p->e.n - at - n));
	p->e.n -= n;
	for (int i = 0; i < n; i++) pool_drop(p, gone[i], at);
	if (n > 1) free(gone);
	if (!pool_deaf(p)) pool_refresh(p, at, p->e.n);
	if (!p->building) pool_count(p);
	obj_unref(self);
}
static void on_mov(void* ud, int from, int to) {
	Pool* p = ud;
	if (pool_deaf(p)) return;
	if (from >= p->e.n || to >= p->e.n) return pool_rebuild(p);
	QObj* self = obj_ref(p->self);
	p->changes++;
	Entry e = p->e.d[from];
	if (from < to) memmove(&p->e.d[from], &p->e.d[from + 1], sizeof(Entry) * (size_t) (to - from));
	else memmove(&p->e.d[to + 1], &p->e.d[to], sizeof(Entry) * (size_t) (from - to));
	p->e.d[to] = e;
	pool_refresh(p, MIN(from, to), MAX(from, to) + 1);
	int i = pool_find(p, e.id, to);
	if (i >= 0) pool_place(p, i);
	if (to == 0 && !p->building) pool_count(p);
	obj_unref(self);
}
static void on_rst(void* ud) { pool_rebuild(ud); }
static void on_chg(void* ud, int at, int n) {
	Pool* p = ud;
	if (pool_deaf(p)) return;
	QObj* self = obj_ref(p->self);
	p->changes++;
	pool_refresh(p, at, at + n);
	obj_unref(self);
}
static void pool_init(Pool* p, QObj* self) {
	p->self = self;
	rows_init(&p->r, &(ModelWatch) {on_ins, on_rem, on_mov, on_rst, p, on_chg});
}
static Pool* pool_of(QObj* o) { return o->type == &t_repeater ? &((Repeater*) o)->p : &((Inst*) o)->p; }
static void model_changed(QObj* o, int slot) {
	Pool* p = pool_of(o);
	int had = is_rep(p) ? o->v[RP_COUNT].i : -1;
	JSValue v = val_to_js(&o->v[slot]);
	if (rows_set(&p->r, v)) pool_rebuild(p);
	JS_FreeValue(js, v);
	if (!is_rep(p) || !obj_alive(o)) return;
	if (!pool_on(p)) set_int(o, RP_COUNT, rows_count(&p->r));
	if (obj_alive(o) && o->v[RP_COUNT].i == had) slot_notify(o, RP_COUNT); // Qt tells it whenever the model is set
}
static void delegate_changed(QObj* o, int slot) { pool_rebuild(pool_of(o)); }
static void active_changed(QObj* o, int slot) {
	Pool* p = pool_of(o);
	pool_rebuild(p); // empties it when inactive
}
static void pool_complete(QObj* o) {
	pool_of(o)->ready = true;
	pool_rebuild(pool_of(o));
}
static void pool_destroy(QObj* o) {
	Pool* p = pool_of(o);
	p->ready = false;
	for (int i = 0; i < p->e.n; i++) {
		QObj* k = p->e.d[i].o;
		if (k && obj_alive(k) && !(k->fl & OF_DESTROYING)) rows_release(k, p->e.d[i].vars);
		if (k) obj_unref(k);
	}
	vec_free(&p->e);
	rows_clear(&p->r);
}
static JSValue m_at(QObj* o, int argc, JSValueConst* argv) {
	Pool* p = pool_of(o);
	int i = js_int(ARG(0));
	return obj_js(i >= 0 && i < p->e.n ? p->e.d[i].o : NULL);
}
static void rep_init(QObj* o) {
	((Item*) o)->ghost = true;
	pool_init(&((Repeater*) o)->p, o);
}
static void inst_init(QObj* o) {
	pool_init(&((Inst*) o)->p, o);
	set_js(o, IN_MODEL, JS_NewInt32(js, 1));
}
static const PropDef rep_props[] = {{RP_MODEL, "model", T_VAR, .changed = model_changed}, {RP_DELEGATE, "delegate", T_OBJ, PF_COMP, .changed = delegate_changed}, {RP_COUNT, "count", T_INT, PF_RO}};
static const SigDef rep_sigs[] = {{"itemAdded", "index,item"}, {"itemRemoved", "index,item"}};
static const MethodDef rep_methods[] = {{"itemAt", m_at, 1}};
static TypeDef t_repeater = {.name = "Repeater", .module = "QtQuick", .super = &t_item, .size = sizeof(Repeater), .nslots = RP_NSLOTS, PROPS(rep_props), SIGS(rep_sigs), METHODS(rep_methods), .default_prop = "delegate", .init = rep_init, .complete = pool_complete, .destroy = pool_destroy};
static const PropDef inst_props[] = {{IN_MODEL, "model", T_VAR, .changed = model_changed}, {IN_DELEGATE, "delegate", T_OBJ, PF_COMP, .changed = delegate_changed}, {IN_COUNT, "count", T_INT, PF_RO}, {IN_ACTIVE, "active", T_BOOL, .def = 1, .changed = active_changed}, {IN_ASYNC, "asynchronous", T_BOOL}, {IN_OBJECT, "object", T_OBJ, PF_RO}};
static const SigDef inst_sigs[] = {{"objectAdded", "index,object"}, {"objectRemoved", "index,object"}};
static const MethodDef inst_methods[] = {{"objectAt", m_at, 1}};
static TypeDef t_instantiator = {.name = "Instantiator", .module = "QtQml", .size = sizeof(Inst), .nslots = IN_NSLOTS, PROPS(inst_props), SIGS(inst_sigs), METHODS(inst_methods), .default_prop = "delegate", .init = inst_init, .complete = pool_complete, .destroy = pool_destroy};

// ---- Loader ---------------------------------------------------------------------------------------
enum { LD_SOURCE = ITEM_NSLOTS, LD_COMP, LD_ACTIVE, LD_ITEM, LD_STATUS, LD_PROGRESS, LD_ASYNC, LD_NSLOTS };
typedef struct { Item it; QObj* obj; JSValue props; Ctx* ctx; bool ready, busy, by_source; } Loader;
static int s_loaded;
static void ld_fit(Loader* l) { // the loader follows its item unless it has a size of its own
	Item* k = l->obj && obj_alive(l->obj) ? as_item(l->obj) : NULL;
	if (!k || l->busy) return;
	l->busy = true;
	double iw = k->o.v[IT_IW].d, ih = k->o.v[IT_IH].d;
	item_set_implicit(&l->it, iw > 0 || l->it.wset ? iw : item_w(k), ih > 0 || l->it.hset ? ih : item_h(k));
	if (obj_alive(&k->o) && (l->it.wset || l->it.hset)) {
		double w = l->it.wset ? item_w(&l->it) : item_w(k), h = l->it.hset ? item_h(&l->it) : item_h(k);
		if (l->it.wset && l->it.hset) item_set_size(k, w, h);
		else if (l->it.wset) set_real(&k->o, IT_W, w), k->wset = true;
		else set_real(&k->o, IT_H, h), k->hset = true;
	}
	l->busy = false;
}
static void ld_clear(Loader* l) {
	QObj* k = l->obj;
	l->obj = NULL;
	if (!k) return;
	if (obj_alive(k)) {
		Item* it = as_item(k);
		if (it) item_set_parent(it, NULL, -1);
		if (obj_alive(k)) obj_delete_later(k);
	}
	obj_unref(k);
}
static void ld_status(Loader* l, int st) {
	set_real(&l->it.o, LD_PROGRESS, st == 1);
	if (obj_alive(&l->it.o)) set_int(&l->it.o, LD_STATUS, st);
}
static void ld_later(void* ud);
static void ld_load(Loader* l) {
	QObj* o = &l->it.o;
	if (!l->ready || !obj_alive(o)) return;
	loop_defer_cancel(ld_later, l);
	bool had = l->obj != NULL;
	ld_clear(l);
	QObj* comp = NULL;
	if (o->v[LD_ACTIVE].b) {
		if (l->by_source && *str_c(o->v[LD_SOURCE].s)) {
			comp = component_from_url(str_c(o->v[LD_SOURCE].s), NULL, o);
			if (!comp || !((Component*) comp)->comp) {
				set_obj(o, LD_ITEM, NULL);
				ld_status(l, 3);
				return;
			}
		} else if (!l->by_source) comp = slot_obj(o, LD_COMP);
	}
	if (!comp) {
		if (had && obj_alive(o)) set_obj(o, LD_ITEM, NULL);
		if (obj_alive(o)) ld_status(l, 0);
		return;
	}
	// Loaded code sees the loader's own properties unqualified, after those of its creation context.
	Component* c = (Component*) comp;
	Ctx* outer = c->ctx ? c->ctx : obj_ctx(o);
	Ctx* x = ctx_new(outer, outer ? outer->doc : NULL);
	ctx_set_root(x, o);
	QObj* k = NULL;
	obj_ref(o);
	Creation* cr = comp_begin(c->comp, x, o, NULL, l->props, &k);
	Item* it = k ? as_item(k) : NULL;
	if (it) item_set_parent(it, &l->it, -1);
	if (k) l->obj = obj_ref(k);
	if (it && !it->wset && !it->hset) ld_fit(l);
	if (k) k->fl |= OF_DELEGATE;
	if (cr) comp_finish(cr);
	ctx_unref(x);
	if (obj_alive(o) && l->obj == k) {
		if (k && obj_alive(k)) {
			ld_fit(l);
			set_obj(o, LD_ITEM, k);
			if (obj_alive(o)) ld_status(l, 1);
			if (obj_alive(o)) emit0(o, s_loaded);
		} else {
			set_obj(o, LD_ITEM, NULL);
			ld_status(l, 3);
		}
	}
	obj_unref(o);
}
static void ld_later(void* ud) { ld_load(ud); }
static void ld_changed(QObj* o, int slot) {
	Loader* l = (Loader*) o;
	if (slot != LD_ACTIVE) l->by_source = slot == LD_SOURCE;
	if (!l->ready) return;
	if (slot == LD_ACTIVE && o->v[LD_ACTIVE].b == (l->obj != NULL)) return;
	if (o->v[LD_ASYNC].b && o->v[LD_ACTIVE].b) {
		ld_clear(l);
		set_obj(o, LD_ITEM, NULL);
		if (obj_alive(o)) set_int(o, LD_STATUS, 2);
		loop_defer_cancel(ld_later, l);
		loop_defer(ld_later, l);
	} else ld_load(l);
}
static void ld_source(QObj* o, int slot) {
	Loader* l = (Loader*) o;
	JS_FreeValue(js, l->props);
	l->props = JS_UNDEFINED;
	ld_changed(o, slot);
}
static JSValue ld_set_source(QObj* o, int argc, JSValueConst* argv) {
	if (obj_dying(o)) return JS_UNDEFINED;
	Loader* l = (Loader*) o;
	Val u;
	Ctx* c = obj_ctx(o);
	if (!val_from_js(ARG(0), T_URL, c ? c->doc : NULL, &u)) return js_throw("Loader.setSource: invalid url");
	JS_FreeValue(js, l->props);
	l->props = JS_DupValue(js, ARG(1));
	bool same = !strcmp(str_c(u.s), str_c(o->v[LD_SOURCE].s));
	slot_store(o, LD_SOURCE, u);
	if (!same) slot_notify(o, LD_SOURCE);
	if (obj_alive(o)) ld_changed(o, LD_SOURCE);
	return JS_UNDEFINED;
}
static void ld_geom(Item* it, RectF old) {
	if (old.w != (float) item_w(it) || old.h != (float) item_h(it)) ld_fit((Loader*) it);
}
static void ld_child(Item* it, Item* k) {
	if (&k->o == ((Loader*) it)->obj) ld_fit((Loader*) it);
}
static const ItemVt ld_vt = {.geom = ld_geom, .child_geom = ld_child};
static void ld_init(QObj* o) {
	((Item*) o)->vt = &ld_vt;
	((Item*) o)->focus_scope = true;
	((Loader*) o)->props = JS_UNDEFINED;
}
static void ld_complete(QObj* o) {
	Loader* l = (Loader*) o;
	l->ready = true;
	if (o->v[LD_ASYNC].b && o->v[LD_ACTIVE].b && (slot_obj(o, LD_COMP) || *str_c(o->v[LD_SOURCE].s))) {
		set_int(o, LD_STATUS, 2);
		loop_defer(ld_later, l);
	} else ld_load(l);
}
static void ld_destroy(QObj* o) {
	Loader* l = (Loader*) o;
	l->ready = false; // handlers may still set our properties
	loop_defer_cancel(ld_later, l);
	JSValue props = l->props;
	l->props = JS_UNDEFINED;
	JS_FreeValue(js, props);
	QObj* k = l->obj; // our child: destroyed with us
	l->obj = NULL;
	obj_unref(k);
}
static const PropDef ld_props[] = {{LD_SOURCE, "source", T_URL, .changed = ld_source}, {LD_COMP, "sourceComponent", T_OBJ, PF_COMP | PF_RESET, .changed = ld_changed}, {LD_ACTIVE, "active", T_BOOL, .def = 1, .changed = ld_changed}, {LD_ITEM, "item", T_OBJ, PF_RO}, {LD_STATUS, "status", T_INT, PF_RO}, {LD_PROGRESS, "progress", T_REAL, PF_RO}, {LD_ASYNC, "asynchronous", T_BOOL}};
static const SigDef ld_sigs[] = {{"loaded", NULL}};
static const MethodDef ld_methods[] = {{"setSource", ld_set_source, 2}};
static const EnumDef ld_enums[] = {{"Null", 0}, {"Ready", 1}, {"Loading", 2}, {"Error", 3}};
static TypeDef t_loader = {.name = "Loader", .module = "QtQuick", .super = &t_item, .size = sizeof(Loader), .nslots = LD_NSLOTS, PROPS(ld_props), SIGS(ld_sigs), METHODS(ld_methods), ENUMS(ld_enums), .init = ld_init, .complete = ld_complete, .destroy = ld_destroy};

// ---- Variants ----------------------------------------------------------------------------------------
enum { VR_MODEL, VR_DELEGATE, VR_INSTANCES, VR_RELOAD, VR_NSLOTS };
typedef struct { JSValue key; QObj* o; } Variant;
typedef struct { QObj o; Vec(Variant) v; bool ready; } Variants;
static bool js_same(JSValueConst a, JSValueConst b, int depth) { // like comparing QVariants: plain objects by value
	if (JS_IsStrictEqual(js, a, b)) return true;
	if (!JS_IsObject(a) || !JS_IsObject(b) || js_obj(a) || js_obj(b) || depth > 8 || JS_IsArray(a) != JS_IsArray(b)) return false;
	JSPropertyEnum *p, *q;
	uint32_t n, m;
	if (JS_GetOwnPropertyNames(js, &p, &n, a, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY)) return false;
	bool same = !JS_GetOwnPropertyNames(js, &q, &m, b, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY);
	if (same) JS_FreePropertyEnum(js, q, m);
	same = same && n == m;
	for (uint32_t i = 0; i < n && same; i++) {
		JSValue x = JS_GetProperty(js, a, p[i].atom), y = JS_GetProperty(js, b, p[i].atom);
		same = js_same(x, y, depth + 1);
		JS_FreeValue(js, x);
		JS_FreeValue(js, y);
	}
	JS_FreePropertyEnum(js, p, n);
	return same;
}
static void vr_update(Variants* v) {
	QObj* o = &v->o;
	if (!v->ready) return;
	QObj* d = slot_obj(o, VR_DELEGATE);
	if (!d) {
		warn("Variants instance does not have a component specified");
		return;
	}
	JSValue mv = val_to_js(&o->v[VR_MODEL]);
	QObj* mo = js_obj(mv);
	JSValue l = mo && (obj_isa(mo, &t_objmodel) || slot_find(mo, "values") >= 0) ? obj_get(mo, "values") : JS_DupValue(js, mv);
	JS_FreeValue(js, mv);
	if (!JS_IsArray(l)) {
		if (!JS_IsUndefined(l) && !JS_IsNull(l)) warn("Variants: non list data assigned to `model`, ignoring");
		JS_FreeValue(js, l);
		return;
	}
	int n = js_len(l);
	bool ch = false;
	for (int i = v->v.n - 1; i >= 0; i--) {
		bool keep = false;
		for (int k = 0; k < n && !keep; k++) {
			JSValue x = js_at(l, k);
			keep = js_same(v->v.d[i].key, x, 0);
			JS_FreeValue(js, x);
		}
		if (keep) continue;
		Variant g = v->v.d[i];
		vec_del(&v->v, i);
		ch = true;
		if (obj_alive(g.o)) obj_delete_later(g.o);
		obj_unref(g.o);
		JS_FreeValue(js, g.key);
	}
	obj_ref(o);
	for (int k = 0; k < n && obj_alive(o); k++) {
		JSValue x = js_at(l, k);
		bool have = false;
		for (int i = 0; i < v->v.n && !have; i++) have = js_same(v->v.d[i].key, x, 0);
		if (!have) {
			JSValue p = JS_NewObject(js);
			js_set(p, "modelData", JS_DupValue(js, x));
			QObj* i = component_create(d, o, NULL, p);
			JS_FreeValue(js, p);
			if (i) {
				Variant e = {JS_DupValue(js, x), obj_ref(i)};
				vec_push(&v->v, e);
				ch = true;
			}
		}
		JS_FreeValue(js, x);
	}
	JS_FreeValue(js, l);
	if (ch && obj_alive(o)) slot_notify(o, VR_INSTANCES);
	obj_unref(o);
}
static void vr_changed(QObj* o, int slot) { vr_update((Variants*) o); }
static void vr_complete(QObj* o) {
	((Variants*) o)->ready = true;
	vr_update((Variants*) o);
}
static void vr_destroy(QObj* o) {
	Variants* v = (Variants*) o;
	for (int i = 0; i < v->v.n; i++) JS_FreeValue(js, v->v.d[i].key), obj_unref(v->v.d[i].o);
	vec_free(&v->v);
}
static JSValue vr_instances(QObj* o, int slot) {
	Variants* v = (Variants*) o;
	JSValue a = JS_NewArray(js);
	for (int i = 0; i < v->v.n; i++) js_push(a, obj_js(v->v.d[i].o));
	return a;
}
static const PropDef vr_props[] = {{VR_RELOAD, "reloadableId", T_STR}, {VR_MODEL, "model", T_VAR, .changed = vr_changed}, {VR_DELEGATE, "delegate", T_OBJ, PF_COMP}, {VR_INSTANCES, "instances", T_VAR, PF_RO, .js_get = vr_instances}};
static TypeDef t_variants = {.name = "Variants", .module = "Quickshell", .size = sizeof(Variants), .nslots = VR_NSLOTS, PROPS(vr_props), .default_prop = "delegate", .complete = vr_complete, .destroy = vr_destroy};

void reg_model(void);
void reg_flick(void);
void reg_listview(void);
void reg_views(void) {
	TypeDef* t[] = {&t_repeater, &t_instantiator, &t_loader, &t_variants};
	reg_model();
	for (int i = 0; i < LEN(t); i++) type_register(t[i]);
	QObj l = {.shape = t_loader.shape};
	s_loaded = sig_find(&l, "loaded");
	reg_flick();
	reg_listview();
}
