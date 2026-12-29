// model: row models, ListModel, and the adapter views use to read any kind of model.
#include "objmodel.h"
#include "modules.h"

// models_extra.c: selections hear of a change first, with the old rows still in place, and follow it before the views do.
void (*row_hook)(RowModel* m, int what, int at, int n);
enum { RH_INSERTING, RH_REMOVING, RH_INSERTED, RH_REMOVED, RH_MOVED /* at: from, n: to */, RH_RESET };
#define HOOK(m, what, at, n) (row_hook && !(m)->quiet ? row_hook(m, what, at, n) : (void) 0)
bool (*row_write)(RowModel* m, JSValueConst row); // true: the row belongs to the source of a proxy, which has been told
extern JSValue ix_index(QObj*, int, JSValueConst*), ix_data(QObj*, int, JSValueConst*), ix_set_data(QObj*, int, JSValueConst*), ix_match(QObj*, int, JSValueConst*), ix_rows(QObj*, int, JSValueConst*), ix_columns(QObj*, int, JSValueConst*), ix_has(QObj*, int, JSValueConst*);
extern void models_extra_shutdown(void);

// ---- Row models ------------------------------------------------------------------------
// The count is right as soon as the rows are; its signal comes once the views have followed.
void row_note(RowModel* m, int what, int at, int n) {
	m->o.v[RM_COUNT].i = m->rows.n;
	if (m->count2) m->o.v[m->count2].i = m->rows.n;
	mwatch_note(&m->w, what, at, n);
}
void row_counted(RowModel* m) {
	if (obj_alive(&m->o)) slot_notify(&m->o, RM_COUNT);
}
static void row_tell(RowModel* m, bool count) {
	mwatch_tell(&m->w);
	if (count) row_counted(m);
}
void row_role(RowModel* m, const char* name) {
	JSAtom a = atom_of(name);
	for (int i = 0; i < m->names.n; i++)
		if (m->names.d[i] == a) return;
	vec_push(&m->names, a);
	m->shape = NULL;
}
static void learn(RowModel* m, JSValueConst v) {
	if (!m->roles || !JS_IsObject(v)) return;
	JSPropertyEnum* p;
	uint32_t n;
	if (JS_GetOwnPropertyNames(js, &p, &n, v, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY)) return;
	for (uint32_t i = 0; i < n; i++) {
		const char* s = JS_AtomToCString(js, p[i].atom);
		if (s) row_role(m, s);
		JS_FreeCString(js, s);
	}
	JS_FreePropertyEnum(js, p, n);
}
static void rows_insert(RowModel* m, int at, JSValue* v, int n) { // takes the values
	QObj* o = obj_ref(&m->o);
	mwatch_tell(&m->w);
	if (at < 0 || at > m->rows.n) at = m->rows.n;
	if (obj_alive(o)) HOOK(m, RH_INSERTING, at, n);
	if (!obj_alive(o)) {
		for (int i = 0; i < n; i++) JS_FreeValue(js, v[i]);
		return obj_unref(o);
	}
	at = MIN(at, m->rows.n);
	for (int i = 0; i < n; i++) {
		learn(m, v[i]);
		vec_push(&m->rows, JS_UNDEFINED);
	}
	memmove(&m->rows.d[at + n], &m->rows.d[at], sizeof(JSValue) * (size_t) (m->rows.n - n - at));
	memcpy(&m->rows.d[at], v, sizeof(JSValue) * (size_t) n);
	row_note(m, MC_INSERTED, at, n);
	HOOK(m, RH_INSERTED, at, n);
	row_tell(m, true);
	obj_unref(o);
}
void row_insert(RowModel* m, int at, JSValue v) { rows_insert(m, at, &v, 1); }
void row_remove(RowModel* m, int at, int n) {
	if (at < 0 || n <= 0 || at + n > m->rows.n) return;
	QObj* o = obj_ref(&m->o);
	mwatch_tell(&m->w);
	n = MIN(n, m->rows.n - at);
	if (n > 0) HOOK(m, RH_REMOVING, at, n);
	n = MIN(n, m->rows.n - at); // a handler may have been there
	if (n <= 0) return obj_unref(o);
	JSValue* gone = xmalloc(sizeof(JSValue) * (size_t) n);
	memcpy(gone, &m->rows.d[at], sizeof(JSValue) * (size_t) n);
	memmove(&m->rows.d[at], &m->rows.d[at + n], sizeof(JSValue) * (size_t) (m->rows.n - at - n));
	m->rows.n -= n;
	row_note(m, MC_REMOVED, at, n);
	HOOK(m, RH_REMOVED, at, n);
	row_tell(m, true);
	for (int i = 0; i < n; i++) JS_FreeValue(js, gone[i]);
	free(gone);
	obj_unref(o);
}
void row_move(RowModel* m, int from, int to, int n) {
	if (from == to || n <= 0 || from < 0 || to < 0 || from + n > m->rows.n || to + n > m->rows.n) return;
	QObj* o = obj_ref(&m->o);
	mwatch_tell(&m->w);
	for (int k = 0; k < n; k++) { // one row at a time, keeping their order
		int f = from < to ? from : from + k, t = from < to ? to + n - 1 : to + k;
		if (f >= m->rows.n || t >= m->rows.n) break; // a handler may have been there
		JSValue v = m->rows.d[f];
		if (f < t) memmove(&m->rows.d[f], &m->rows.d[f + 1], sizeof(JSValue) * (size_t) (t - f));
		else memmove(&m->rows.d[t + 1], &m->rows.d[t], sizeof(JSValue) * (size_t) (f - t));
		m->rows.d[t] = v;
		row_note(m, MC_MOVED, f, t);
		HOOK(m, RH_MOVED, f, t);
		row_tell(m, false);
	}
	obj_unref(o);
}
void row_changed(RowModel* m, int at) {
	if (at < 0 || at >= m->rows.n) return;
	learn(m, m->rows.d[at]);
	QObj* o = obj_ref(&m->o);
	mwatch_tell(&m->w);
	if (at < m->rows.n) {
		row_note(m, MC_CHANGED, at, 1);
		row_tell(m, false);
	}
	obj_unref(o);
}
void row_reset(RowModel* m, JSValue* v, int n) {
	QObj* o = obj_ref(&m->o);
	mwatch_tell(&m->w);
	if (!obj_alive(o)) {
		for (int i = 0; i < n; i++) JS_FreeValue(js, v[i]);
		return obj_unref(o);
	}
	bool count = m->rows.n != n;
	for (int i = 0; i < m->rows.n; i++) JS_FreeValue(js, m->rows.d[i]);
	m->rows.n = 0;
	for (int i = 0; i < n; i++) {
		learn(m, v[i]);
		vec_push(&m->rows, v[i]);
	}
	row_note(m, MC_RESET, 0, 0);
	HOOK(m, RH_RESET, 0, 0);
	row_tell(m, count);
	obj_unref(o);
}
static bool same_deep(JSValueConst a, JSValueConst b, int depth) { // plain arrays and objects by content, the rest by identity
	if (JS_IsStrictEqual(js, a, b)) return true;
	if (depth > 16 || !JS_IsObject(a) || !JS_IsObject(b) || JS_IsArray(a) != JS_IsArray(b) || js_obj(a) || js_obj(b) || JS_IsFunction(js, a) || JS_IsFunction(js, b)) return false;
	JSPropertyEnum *x = NULL, *y = NULL;
	uint32_t n = 0, m = 0;
	bool same = !JS_GetOwnPropertyNames(js, &x, &n, a, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) && !JS_GetOwnPropertyNames(js, &y, &m, b, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) && n == m;
	for (uint32_t i = 0; i < n && same; i++) {
		JSValue p = JS_GetProperty(js, a, x[i].atom), q = JS_GetProperty(js, b, x[i].atom);
		same = same_deep(p, q, depth + 1);
		JS_FreeValue(js, p);
		JS_FreeValue(js, q);
	}
	JS_FreePropertyEnum(js, x, n);
	JS_FreePropertyEnum(js, y, m);
	return same;
}
static bool same_row(JSValueConst a, JSValueConst b, const char* key, bool deep) {
	if (JS_IsStrictEqual(js, a, b)) return true;
	if (!key) return deep && same_deep(a, b, 0);
	if (!JS_IsObject(a) || !JS_IsObject(b)) return JS_IsStrictEqual(js, a, b);
	JSValue x = js_prop(a, key), y = js_prop(b, key);
	bool r = !JS_IsUndefined(x) && (JS_IsStrictEqual(js, x, y) || (deep && same_deep(x, y, 0)));
	JS_FreeValue(js, x);
	JS_FreeValue(js, y);
	return r;
}
void row_diff(RowModel* m, JSValue* v, int n, const char* key) {
	QObj* o = obj_ref(&m->o);
	// Drop what is gone, then walk the target order pulling rows into place.
	for (int i = m->rows.n - 1; i >= 0 && obj_alive(o); i--) {
		bool keep = false;
		for (int k = 0; k < n && !keep; k++) keep = same_row(m->rows.d[i], v[k], key, m->deep);
		if (!keep) row_remove(m, i, 1);
	}
	for (int k = 0; k < n; k++) {
		int at = -1;
		for (int i = k; i < m->rows.n && at < 0 && obj_alive(o); i++)
			if (same_row(m->rows.d[i], v[k], key, m->deep)) at = i;
		if (!obj_alive(o)) JS_FreeValue(js, v[k]);
		else if (at < 0) row_insert(m, k, v[k]);
		else {
			if (at != k) row_move(m, at, k, 1);
			if (k < m->rows.n && !JS_IsStrictEqual(js, m->rows.d[k], v[k])) {
				JSValue old = m->rows.d[k];
				m->rows.d[k] = v[k];
				row_changed(m, k);
				JS_FreeValue(js, old);
			} else JS_FreeValue(js, v[k]);
		}
	}
	while (obj_alive(o) && m->rows.n > n) row_remove(m, m->rows.n - 1, 1); // duplicates that went away
	obj_unref(o);
}
static void rm_destroy(QObj* o) {
	RowModel* m = (RowModel*) o;
	for (int i = 0; i < m->rows.n; i++) JS_FreeValue(js, m->rows.d[i]);
	vec_free(&m->rows);
	vec_free(&m->w);
	vec_free(&m->names);
}
static JSValue rm_get_count(QObj* o, int argc, JSValueConst* argv) { return JS_NewInt32(js, ((RowModel*) o)->rows.n); }
static const PropDef rm_props[] = {{RM_COUNT, "count", T_INT, PF_RO}};
static const MethodDef rm_methods[] = {{"rowCount", rm_get_count, 0}};
TypeDef t_rowmodel = {.name = "AbstractListModel", .module = "QtQml", .size = sizeof(RowModel), .nslots = RM_NSLOTS, PROPS(rm_props), METHODS(rm_methods), .fl = TF_UNCREATABLE, .destroy = rm_destroy};

// ---- ListModel -----------------------------------------------------------------------------
enum { LM_ELEMENTS = RM_NSLOTS, LM_DYNAMIC, LM_NSLOTS };
static TypeDef t_listmodel;
static TypeDef t_listelement = {.name = "ListElement", .module = "QtQml", .size = sizeof(QObj), .fl = TF_ANYPROP};
static JSValue proxy_maker = JS_UNDEFINED;
static JSValue row_view(RowModel* m, int i) { // a live view: assignments reach the delegates
	if (i < 0 || i >= m->rows.n) return JS_UNDEFINED;
	if (JS_IsUndefined(proxy_maker)) {
		static const char src[] = "(m, t) => new Proxy(t, {set(t, k, v) { t[k] = v; m.__touch(t); return true; }})";
		proxy_maker = JS_Eval(js, src, sizeof src - 1, "<model>", JS_EVAL_TYPE_GLOBAL);
	}
	JSValue a[2] = {obj_js(&m->o), JS_DupValue(js, m->rows.d[i])};
	JSValue r = js_callv(proxy_maker, JS_UNDEFINED, 2, (JSValueConst*) a);
	JS_FreeValue(js, a[0]);
	JS_FreeValue(js, a[1]);
	return r;
}
static JSValue own_copy(RowModel* m, JSValueConst v);
static QObj* nested(RowModel* m, JSValueConst arr) {
	RowModel* k = (RowModel*) obj_new(&t_listmodel, &m->o);
	for (int i = 0, n = js_len(arr); i < n; i++) {
		JSValue x = js_at(arr, i);
		if (JS_IsObject(x)) row_insert(k, -1, own_copy(k, x));
		JS_FreeValue(js, x);
	}
	return &k->o;
}
static JSValue own_copy(RowModel* m, JSValueConst v) { // the caller's object must not alias the row
	JSValue r = JS_NewObject(js);
	QObj* e = js_obj(v);
	if (e) { // a ListElement
		for (int i = 0; i < e->shape->slots.n; i++) {
			const SlotInfo* si = e->shape->slots.d[i];
			JSValue x = val_to_js(&e->v[i]);
			if (js_len(x) && JS_IsArray(x)) {
				QObj* k = nested(m, x);
				JS_FreeValue(js, x);
				x = obj_js(k);
			}
			js_set(r, si->cname, x);
		}
		return r;
	}
	JSPropertyEnum* p;
	uint32_t n;
	if (JS_GetOwnPropertyNames(js, &p, &n, v, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY)) return r;
	for (uint32_t i = 0; i < n; i++) {
		JSValue x = JS_GetProperty(js, v, p[i].atom);
		if (JS_IsArray(x)) {
			QObj* k = nested(m, x);
			JS_FreeValue(js, x);
			x = obj_js(k);
		}
		JS_SetProperty(js, r, p[i].atom, x);
	}
	JS_FreePropertyEnum(js, p, n);
	return r;
}
static JSValue lm_insert_at(RowModel* m, int at, JSValueConst v) {
	if (JS_IsArray(v)) {
		Vec(JSValue) all = {0};
		for (int i = 0, n = js_len(v); i < n; i++) {
			JSValue x = js_at(v, i);
			if (JS_IsObject(x)) {
				JSValue c = own_copy(m, x);
				vec_push(&all, c);
			}
			JS_FreeValue(js, x);
		}
		if (all.n) rows_insert(m, at, all.d, all.n);
		vec_free(&all);
	} else if (JS_IsObject(v)) row_insert(m, at, own_copy(m, v));
	else return js_throw("ListModel: value is not an object");
	return JS_UNDEFINED;
}
static JSValue lm_append(QObj* o, int argc, JSValueConst* argv) { return lm_insert_at((RowModel*) o, -1, ARG(0)); }
static JSValue lm_insert(QObj* o, int argc, JSValueConst* argv) {
	int at = js_int(ARG(0));
	if (at < 0 || at > ((RowModel*) o)->rows.n) return js_throw("ListModel.insert: index %d out of range", at);
	return lm_insert_at((RowModel*) o, at, ARG(1));
}
static JSValue lm_get(QObj* o, int argc, JSValueConst* argv) { return row_view((RowModel*) o, js_int(ARG(0))); }
static JSValue lm_set(QObj* o, int argc, JSValueConst* argv) {
	RowModel* m = (RowModel*) o;
	int i = js_int(ARG(0));
	if (i == m->rows.n) return lm_insert_at(m, -1, ARG(1));
	if (i < 0 || i > m->rows.n || !JS_IsObject(ARG(1))) return js_throw("ListModel.set: index %d out of range", i);
	JSValue c = own_copy(m, argv[1]);
	JSPropertyEnum* p;
	uint32_t n;
	if (!JS_GetOwnPropertyNames(js, &p, &n, c, JS_GPN_STRING_MASK)) {
		for (uint32_t k = 0; k < n; k++) JS_SetProperty(js, m->rows.d[i], p[k].atom, JS_GetProperty(js, c, p[k].atom));
		JS_FreePropertyEnum(js, p, n);
	}
	JS_FreeValue(js, c);
	row_changed(m, i);
	return JS_UNDEFINED;
}
static JSValue lm_set_prop(QObj* o, int argc, JSValueConst* argv) {
	RowModel* m = (RowModel*) o;
	int i = js_int(ARG(0));
	if (i < 0 || i >= m->rows.n) return js_throw("ListModel.setProperty: index %d out of range", i);
	char* k = js_cstr(ARG(1));
	js_set(m->rows.d[i], k, JS_DupValue(js, ARG(2)));
	free(k);
	row_changed(m, i);
	return JS_UNDEFINED;
}
static JSValue lm_remove(QObj* o, int argc, JSValueConst* argv) {
	RowModel* m = (RowModel*) o;
	int i = js_int(ARG(0)), n = argc > 1 ? js_int(argv[1]) : 1;
	if (i < 0 || n < 0 || i + n > m->rows.n) return js_throw("ListModel.remove: indices [%d - %d] out of range [0 - %d]", i, i + n, m->rows.n);
	row_remove(m, i, n);
	return JS_UNDEFINED;
}
static JSValue lm_move(QObj* o, int argc, JSValueConst* argv) { return row_move((RowModel*) o, js_int(ARG(0)), js_int(ARG(1)), argc > 2 ? js_int(argv[2]) : 1), JS_UNDEFINED; }
static JSValue lm_clear(QObj* o, int argc, JSValueConst* argv) { return row_remove((RowModel*) o, 0, ((RowModel*) o)->rows.n), JS_UNDEFINED; }
static JSValue lm_sync(QObj* o, int argc, JSValueConst* argv) { return JS_UNDEFINED; }
static JSValue lm_touch(QObj* o, int argc, JSValueConst* argv) {
	RowModel* m = (RowModel*) o;
	for (int i = 0; i < m->rows.n; i++)
		if (JS_IsStrictEqual(js, m->rows.d[i], ARG(0))) {
			row_changed(m, i);
			break;
		}
	return JS_UNDEFINED;
}
static void lm_init(QObj* o) { ((RowModel*) o)->roles = true; }
static void lm_complete(QObj* o) {
	ObjList* l = o->v[LM_ELEMENTS].l;
	for (int i = 0; l && i < l->n; i++) {
		if (!obj_alive(l->d[i])) continue;
		JSValue e = obj_js(l->d[i]);
		row_insert((RowModel*) o, -1, own_copy((RowModel*) o, e));
		JS_FreeValue(js, e);
	}
	while (l && (l = o->v[LM_ELEMENTS].l) && l->n) {
		QObj* e = l->d[l->n - 1];
		list_remove(o, LM_ELEMENTS, e);
		if (obj_alive(e)) obj_delete_later(e);
	}
}
static const PropDef lm_props[] = {{LM_ELEMENTS, "__elements", T_LIST, PF_SILENT}, {LM_DYNAMIC, "dynamicRoles", T_BOOL}};
static const MethodDef lm_methods[] = {{"append", lm_append, 1}, {"insert", lm_insert, 2}, {"get", lm_get, 1}, {"set", lm_set, 2}, {"setProperty", lm_set_prop, 3}, {"remove", lm_remove, 2}, {"move", lm_move, 3}, {"clear", lm_clear, 0}, {"sync", lm_sync, 0}, {"__touch", lm_touch, 1},
    {"index", ix_index, 2}, {"data", ix_data, 2}, {"setData", ix_set_data, 3}, {"match", ix_match, 5}, {"rowCount", ix_rows, 1}, {"columnCount", ix_columns, 1}, {"hasIndex", ix_has, 2}};
static TypeDef t_listmodel = {.name = "ListModel", .module = "QtQml", .super = &t_rowmodel, .size = sizeof(RowModel), .nslots = LM_NSLOTS, PROPS(lm_props), METHODS(lm_methods), .default_prop = "__elements", .init = lm_init, .complete = lm_complete};

// ---- Delegate context -------------------------------------------------------------------------
enum { RV_INDEX, RV_DATA, RV_MODEL, RV_ROW, RV_COLUMN, RV_NSLOTS };
typedef struct { QObj o; RowModel* m; JSValue row; bool filling; } Vars;
static void rv_self(QObj* o, int slot) { slot_store(o, slot, v_obj(o)); }
static void rv_index(QObj* o, int slot) { set_int(o, RV_ROW, o->v[RV_INDEX].i); }
static void rv_destroy(QObj* o) {
	Vars* v = (Vars*) o;
	JS_FreeValue(js, v->row);
	if (v->m) obj_unref(&v->m->o);
}
static const PropDef rv_props[] = {{RV_INDEX, "index", T_INT, .changed = rv_index}, {RV_DATA, "modelData", T_VAR}, {RV_MODEL, "model", T_OBJ, PF_RO, .refresh = rv_self}, {RV_ROW, "row", T_INT, PF_RO}, {RV_COLUMN, "column", T_INT, PF_RO}};
static TypeDef t_vars = {.name = "DelegateContext", .size = sizeof(Vars), .nslots = RV_NSLOTS, PROPS(rv_props), .destroy = rv_destroy};
static void role_written(QObj* o, int slot) { // `model.checked = true` in a delegate
	Vars* v = (Vars*) o;
	if (v->filling || !v->m || !obj_alive(&v->m->o)) return;
	js_set(v->row, slot_info(o, slot)->cname, val_to_js(&o->v[slot]));
	if (row_write && row_write(v->m, v->row)) return;
	for (int i = 0; i < v->m->rows.n; i++)
		if (JS_IsStrictEqual(js, v->m->rows.d[i], v->row)) {
			row_changed(v->m, i);
			return;
		}
}
static const PropDef role_def = {.t = T_VAR, .changed = role_written};
static const Shape* role_shape(RowModel* m) {
	if (m->shape) return m->shape;
	// Shapes live as long as the process, so models with the same roles share one.
	static struct RoleShape { Vec(JSAtom) names; const Shape* shape; struct RoleShape* next; }* cache;
	for (struct RoleShape* c = cache; c; c = c->next)
		if (c->names.n == m->names.n && (!c->names.n || !memcmp(c->names.d, m->names.d, sizeof(JSAtom) * (size_t) c->names.n))) return m->shape = c->shape;
	struct RoleShape* c = xcalloc(1, sizeof *c);
	for (int i = 0; i < m->names.n; i++) vec_push(&c->names, m->names.d[i]); // atom_of() atoms are never freed
	Shape* s = shape_new(type_shape(&t_vars), NULL);
	for (int i = 0; i < m->names.n; i++) {
		const char* n = atom_str(m->names.d[i]);
		if (!strcmp(n, "index") || !strcmp(n, "model") || !strcmp(n, "modelData")) continue;
		SlotInfo* si = shape_add_prop(s, n, T_VAR, 0);
		si->def = &role_def;
	}
	c->shape = s;
	c->next = cache;
	cache = c;
	return m->shape = s;
}

// ---- Rows ----------------------------------------------------------------------------------------
const RowHooks* row_hooks;
QObj* (*row_choose)(QObj* delegate, QObj* vars);
static RowModel* hooked(const Rows* r) { return row_hooks && r->attached && obj_alive(r->m) && obj_isa(r->m, &t_rowmodel) ? (RowModel*) r->m : NULL; }
static const Rows* via(const Rows* r, int* i) {
	RowModel* m = hooked(r);
	const Rows* in = m ? row_hooks->via(m, i) : NULL;
	return in ? in : r;
}
QObj* rows_delegate(const Rows* r, QObj* own) {
	RowModel* m = hooked(r);
	return m ? row_hooks->delegate(m, own) : own;
}
void rows_release(QObj* o, QObj* vars) {
	if (vars && obj_alive(o) && !(row_hooks && row_hooks->keep(o))) obj_delete_later(o);
}
static QObj no_pick;
static struct Telling { const Rows* r; struct Telling* up; }* telling; // cleared when the view goes away or changes model
static void picks_ins(Rows* r, int at, int n) {
	for (int k = 0; k < n && at <= r->picks.n; k++) {
		vec_push(&r->picks, NULL);
		memmove(&r->picks.d[at + 1], &r->picks.d[at], sizeof(QObj*) * (size_t) (r->picks.n - 1 - at));
		r->picks.d[at] = NULL;
	}
}
static void picks_del(Rows* r, int at, int n) {
	for (; n > 0 && at < r->picks.n; n--) vec_del(&r->picks, at);
}
static bool torn(Rows* r) { return r->hide && (r->torn = true); }
static void w_ins(void* ud, int at, int n) {
	Rows* r = ud;
	picks_ins(r, at, n);
	if (!torn(r) && r->out.inserted) r->out.inserted(r->out.ud, at, n);
}
static void w_rem(void* ud, int at, int n) {
	Rows* r = ud;
	picks_del(r, at, n);
	if (!torn(r) && r->out.removed) r->out.removed(r->out.ud, at, n);
}
static void w_mov(void* ud, int from, int to) {
	Rows* r = ud;
	picks_ins(r, MAX(from, to) + 1, 1); // so that both ends exist, or neither matters
	if (from < r->picks.n && to < r->picks.n) {
		QObj* p = r->picks.d[from];
		picks_del(r, from, 1);
		picks_ins(r, to, 1);
		r->picks.d[to] = p;
	} else r->picks.n = MIN(r->picks.n, MIN(from, to));
	picks_del(r, MAX(from, to) + 1, 1);
	if (!torn(r) && r->out.moved) r->out.moved(r->out.ud, from, to);
}
static void w_rst(void* ud) {
	Rows* r = ud;
	r->picks.n = 0;
	if (!torn(r) && r->out.reset) r->out.reset(r->out.ud);
}
static QObj* vars_at(const Rows* r, int i);
static void w_chg(void* ud, int at, int n) {
	Rows* r = ud;
	if (torn(r)) return;
	struct Telling me = {r, telling};
	telling = &me;
	if (r->out.changed) r->out.changed(r->out.ud, at, n);
	for (int i = at; me.r && i < at + n && i < r->picks.n; i++) {
		if (!r->picks.d[i]) continue;
		QObj *vars = vars_at(r, i), *now = row_choose(r->chooser, vars);
		obj_destroy(vars);
		if (!me.r || i >= r->picks.n || (now ? now : &no_pick) == r->picks.d[i]) continue;
		r->picks.d[i] = NULL;
		r->hide = i + 1, r->torn = false;
		r->out.removed(r->out.ud, i, 1);
		if (!me.r) break;
		r->hide = 0;
		if (!r->torn) r->out.inserted(r->out.ud, i, 1);
		else {
			r->picks.n = 0;
			r->out.reset(r->out.ud);
			break;
		}
	}
	telling = me.up;
}
static void picks_drop(Rows* r) {
	vec_free(&r->picks);
	obj_unref(r->chooser);
	r->chooser = NULL;
}
static void picked(Rows* r, int i, QObj* chooser, QObj* pick) {
	if (r->w.ud != r || !r->out.removed || !r->out.inserted || !r->out.reset) return;
	if (r->chooser != chooser) {
		picks_drop(r);
		if (chooser) r->chooser = obj_ref(chooser);
	}
	if (!chooser) return;
	while (r->picks.n <= i) vec_push(&r->picks, NULL);
	r->picks.d[i] = pick ? pick : &no_pick;
}
void rows_init(Rows* r, const ModelWatch* cb) {
	*r = (Rows) {.v = JS_UNDEFINED, .w = {w_ins, w_rem, w_mov, w_rst, r, w_chg}, .out = *cb};
}
static void detach(Rows* r) {
	if (!r->m) return;
	if (r->attached && obj_alive(r->m)) {
		if (obj_isa(r->m, &t_objmodel)) model_unwatch(r->m, &r->w);
		else mwatch_del(&((RowModel*) r->m)->w, &r->w);
	}
	r->attached = false;
	obj_unref(r->m);
	r->m = NULL;
}
void rows_clear(Rows* r) {
	for (struct Telling* t = telling; t; t = t->up)
		if (t->r == r) t->r = NULL;
	r->hide = 0;
	picks_drop(r);
	detach(r);
	JS_FreeValue(js, r->v);
	r->v = JS_UNDEFINED;
	r->n = 0;
}
static bool plain_equal(JSValueConst a, JSValueConst b) { // arrays of primitives: re-evaluation often yields the same
	int n = js_len(a);
	if (!JS_IsArray(a) || !JS_IsArray(b) || n != js_len(b) || n > 256) return false;
	bool same = true;
	for (int i = 0; i < n && same; i++) {
		JSValue x = js_at(a, i), y = js_at(b, i);
		same = !JS_IsObject(x) && JS_IsStrictEqual(js, x, y);
		JS_FreeValue(js, x);
		JS_FreeValue(js, y);
	}
	return same;
}
bool rows_set(Rows* r, JSValueConst v) {
	QObj* o = js_obj(v);
	if (JS_IsNumber(v) && JS_IsNumber(r->v) && js_num(v) == js_num(r->v)) return false;
	if (o && r->m == o) return false;
	if (plain_equal(v, r->v)) return false;
	JSValue keep = JS_DupValue(js, v);
	rows_clear(r);
	if (o) {
		r->m = obj_ref(o);
		r->n = 1;
		if (obj_isa(o, &t_objmodel)) model_watch(o, &r->w), r->attached = true;
		else if (obj_isa(o, &t_rowmodel)) {
			mwatch_add(&((RowModel*) o)->w, &r->w);
			r->attached = true;
		}
		JS_FreeValue(js, keep);
		return true;
	}
	r->v = keep;
	if (JS_IsNumber(v)) r->n = (int) CLAMP(js_num(v), 0, 1e6);
	else if (JS_IsArray(v)) { // a copy: the array may be changed in place later without telling us
		r->n = js_len(v);
		JSValue c = JS_NewArray(js);
		for (int i = 0; i < r->n; i++) js_push(c, js_at(v, i));
		JS_FreeValue(js, r->v);
		r->v = c;
	} else r->n = JS_IsObject(v) || JS_IsString(v) ? MAX(js_prop_num(v, "length", 1), 0) : 0;
	return true;
}
int rows_count(const Rows* r) {
	if (!r->m) return r->n;
	if (!obj_alive(r->m)) return 0;
	return !r->attached ? 1 : obj_isa(r->m, &t_objmodel) ? model_count(r->m) : ((RowModel*) r->m)->rows.n - (r->hide > 0);
}
static int real(const Rows* r, int i) { return r->hide && i >= r->hide - 1 ? i + 1 : i; } // position in the model of the view's row
static JSValue data_at(const Rows* r, int i) {
	r = via(r, &i);
	if (r->m) {
		if (!r->attached) return obj_js(r->m);
		if (obj_isa(r->m, &t_objmodel)) return obj_js(model_at(r->m, i));
		RowModel* m = (RowModel*) r->m;
		if (i < 0 || i >= m->rows.n) return JS_UNDEFINED;
		if (!m->roles) return JS_DupValue(js, m->rows.d[i]);
		return m->names.n == 1 ? JS_GetProperty(js, m->rows.d[i], m->names.d[0]) : js_prop(m->rows.d[i], "modelData"); // a role may have that name
	}
	if (JS_IsNumber(r->v)) return JS_NewInt32(js, i);
	return JS_IsArray(r->v) || js_prop_num(r->v, "length", -1) >= 0 ? js_at(r->v, i) : JS_DupValue(js, r->v);
}
JSValue rows_data(const Rows* r, int i) { return data_at(r, real(r, i)); }
JSValue rows_role(const Rows* r, int i, const char* role) {
	i = real(r, i);
	r = via(r, &i);
	if (r->attached && obj_isa(r->m, &t_rowmodel) && ((RowModel*) r->m)->roles) return i < ((RowModel*) r->m)->rows.n ? js_prop(((RowModel*) r->m)->rows.d[i], role) : JS_UNDEFINED;
	JSValue d = data_at(r, i);
	if (!strcmp(role, "modelData")) return d;
	QObj* o = js_obj(d);
	JSValue v = o ? obj_get(o, role) : JS_IsObject(d) ? js_prop(d, role) : JS_UNDEFINED;
	JS_FreeValue(js, d);
	return v;
}
static void refresh_at(const Rows* r, int i, QObj* o) {
	if (!obj_alive(o)) return;
	r = via(r, &i);
	Vars* v = (Vars*) o;
	QObj* keep = obj_ref(o);
	set_int(o, RV_INDEX, i);
	if (obj_alive(o)) set_js(o, RV_DATA, data_at(r, i));
	if (obj_alive(o) && v->m && i < v->m->rows.n) {
		JS_FreeValue(js, v->row);
		v->row = JS_DupValue(js, v->m->rows.d[i]);
		bool was = v->filling;
		v->filling = true;
		for (int s = RV_NSLOTS; s < o->shape->slots.n && obj_alive(o); s++) set_js(o, s, js_prop(v->row, slot_info(o, s)->cname));
		v->filling = was;
	}
	obj_unref(keep);
}
void rows_refresh(const Rows* r, int i, QObj* o) { refresh_at(r, real(r, i), o); }
static QObj* vars_at(const Rows* r, int i) {
	r = via(r, &i);
	RowModel* m = r->attached && obj_isa(r->m, &t_rowmodel) && ((RowModel*) r->m)->roles ? (RowModel*) r->m : NULL;
	QObj* o = obj_alloc(m ? role_shape(m) : type_shape(&t_vars), NULL);
	Vars* v = (Vars*) o;
	v->row = JS_UNDEFINED;
	if (m) v->m = (RowModel*) obj_ref(&m->o);
	obj_complete(o);
	refresh_at(r, i, o);
	return o;
}
QObj* rows_vars(const Rows* r, int i) { return vars_at(r, real(r, i)); }
QObj* rows_create(const Rows* r, int i, QObj* delegate, QObj* parent, Item* visual, QObj** out) {
	*out = NULL;
	i = real(r, i);
	RowModel* m = hooked(r);
	QObj* o = m ? row_hooks->take(m, i, out) : NULL;
	if (o) {
		if (visual && as_item(o)) item_set_parent((Item*) o, visual, -1);
		return o;
	}
	QObj* vars = vars_at(r, i);
	if (row_choose) {
		QObj* c = row_choose(delegate, vars);
		picked((Rows*) r, i, c == delegate ? NULL : delegate, c);
		delegate = c;
	}
	Creation* c = component_begin(delegate, parent, vars, JS_UNDEFINED, &o);
	if (!c || !o) {
		if (c) comp_finish(c);
		obj_destroy(vars);
		return NULL;
	}
	obj_ref(o);
	obj_set_parent(vars, o);
	o->fl |= OF_DELEGATE;
	Item* it = as_item(o);
	if (it && visual) item_set_parent(it, visual, -1);
	if (m) row_hooks->made(m, i, o, vars);
	comp_finish(c);
	bool ok = obj_alive(o);
	obj_unref(o);
	*out = ok ? vars : NULL;
	return ok ? o : NULL;
}

void reg_model(void) {
	TypeDef* t[] = {&t_rowmodel, &t_listmodel, &t_listelement, &t_vars};
	for (int i = 0; i < LEN(t); i++) type_register(t[i]);
}
void model_shutdown(void) {
	models_extra_shutdown();
	JS_FreeValue(js, proxy_maker);
	proxy_maker = JS_UNDEFINED;
}
