// tablemodel: TableModel and TreeModel of Qt.labs.qmlmodels.
#include "table.h"
#define MAX_DEPTH 256
#define MAX_NODES (1 << 20)

static void put(QObj* o, int slot, Val v) { // past the `set` hook; takes v
	if (!obj_alive(o) || val_eq(&o->v[slot], &v)) {
		val_free(&v);
		return;
	}
	slot_store(o, slot, v);
	slot_notify(o, slot);
}

// ---- Columns ---------------------------------------------------------------------------------------------
const char* const role_names[NROLES] = {"display", "decoration", "edit", "toolTip", "statusTip", "whatsThis", "font", "textAlignment", "background", "foreground", "checkState", "accessibleText", "accessibleDescription", "sizeHint"}; // in the order of Qt::ItemDataRole
#define V(s, n) {s, n, T_VAR}
static const PropDef col_props[] = {V(0, "display"), V(1, "decoration"), V(2, "edit"), V(3, "toolTip"), V(4, "statusTip"), V(5, "whatsThis"), V(6, "font"), V(7, "textAlignment"), V(8, "background"), V(9, "foreground"), V(10, "checkState"), V(11, "accessibleText"), V(12, "accessibleDescription"), V(13, "sizeHint"),
    V(14, "setDisplay"), V(15, "setDecoration"), V(16, "setEdit"), V(17, "setToolTip"), V(18, "setStatusTip"), V(19, "setWhatsThis"), V(20, "setFont"), V(21, "setTextAlignment"), V(22, "setBackground"), V(23, "setForeground"), V(24, "setCheckState"), V(25, "setAccessibleText"), V(26, "setAccessibleDescription"), V(27, "setSizeHint")};
#undef V
static TypeDef t_column = {.name = "TableModelColumn", .module = "Qt.labs.qmlmodels", .size = sizeof(QObj), .nslots = 2 * NROLES, PROPS(col_props)};

static int role_of(JSValueConst v) {
	if (JS_IsUndefined(v)) return 0;
	if (JS_IsNumber(v)) return js_int(v) >= 0 && js_int(v) < NROLES ? js_int(v) : -1;
	char* s = js_cstr(v);
	int r = NROLES - 1;
	while (r >= 0 && strcmp(role_names[r], s)) r--;
	free(s);
	return r;
}

// ---- Models: rows are JS objects, those of a tree have more of them in `rows` ----------------------------
static QObj* column_at(QObj* g, int c) {
	ObjList* l = g->v[GM_COLUMNS].l;
	return l && c >= 0 && c < l->n && obj_alive(l->d[c]) ? l->d[c] : NULL;
}

JSValue tree_index(QObj* model, int row, int col, JSValue parent) {
	JSValue v = JS_NewObject(js);
	js_set(v, "row", JS_NewInt32(js, row));
	js_set(v, "column", JS_NewInt32(js, col));
	js_set(v, "valid", JS_NewBool(js, row >= 0));
	if (row >= 0) {
		js_set(v, "model", obj_js(model));
		js_set(v, "parent", parent);
	} else JS_FreeValue(js, parent);
	return v;
}
JSValue no_index(void) { return index_new(NULL, -1, -1); }
int index_row(JSValueConst v) { return JS_IsObject(v) ? (int) js_prop_num(v, "row", -1) : -1; }
int index_col(JSValueConst v) { return JS_IsObject(v) ? (int) js_prop_num(v, "column", -1) : -1; }

static JSValue row_copy(JSValueConst v, void** up, int depth, int* left) { // up: the objects around this one
	for (int i = 0; i < depth; i++)
		if (up[i] == JS_VALUE_GET_PTR(v)) return JS_UNDEFINED;
	if (depth >= MAX_DEPTH || --*left < 0) return JS_UNDEFINED;
	JSValue o = JS_NewObject(js);
	JSPropertyEnum* tab;
	uint32_t n;
	up[depth] = JS_VALUE_GET_PTR(v);
	if (JS_GetOwnPropertyNames(js, &tab, &n, v, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY)) return js_report("TableModel"), o;
	for (uint32_t i = 0; i < n; i++) {
		JSValue p = JS_GetProperty(js, v, tab[i].atom);
		if (JS_IsArray(p) && !strcmp(atom_str(tab[i].atom), "rows")) {
			JSValue a = js_array();
			for (int k = 0, len = js_len(p); k < len && *left > 0; k++) {
				JSValue e = js_at(p, k), c = JS_IsObject(e) ? row_copy(e, up, depth + 1, left) : JS_UNDEFINED;
				JS_FreeValue(js, e);
				if (!JS_IsUndefined(c)) js_push(a, c);
			}
			JS_FreeValue(js, p);
			p = a;
		}
		JS_SetProperty(js, o, tab[i].atom, p);
	}
	JS_FreePropertyEnum(js, tab, n);
	return o;
}
static JSValue row_take(JSValueConst v) {
	void* up[MAX_DEPTH];
	int left = MAX_NODES;
	return row_copy(v, up, 0, &left);
}
static bool row_ok(QObj* o, JSValueConst v) {
	if (JS_IsObject(v) && !JS_IsArray(v)) return true;
	warn("%s: a row must be an object", o->type->name);
	return false;
}

JSValue grid_get(QObj* g, JSValueConst row, int r, int c, int role, JSValue (*idx)(void*, int, int), void* ud) { // idx makes the argument of a function role
	QObj* col = column_at(g, c);
	if (!col || role < 0) return JS_UNDEFINED;
	JSValue k = val_to_js(&col->v[role]), v = JS_UNDEFINED;
	if (JS_IsFunction(js, k)) {
		JSValue i = idx(ud, r, c);
		v = js_callv(k, JS_UNDEFINED, 1, (JSValueConst*) &i);
		JS_FreeValue(js, i);
	} else if (JS_IsString(k)) {
		char* s = js_cstr(k);
		v = js_prop(row, s);
		free(s);
	}
	JS_FreeValue(js, k);
	return v;
}
static bool fits(JSValueConst old, JSValue* v) { // converted like a QVariant
	if (JS_IsUndefined(old) || JS_IsNull(old)) return true;
	if (JS_IsNumber(old)) {
		double d = js_num(*v);
		if (JS_IsObject(*v) || JS_IsUndefined(*v) || JS_IsNull(*v)) return false;
		if (JS_IsString(*v)) {
			char *s = js_cstr(*v), *end;
			d = strtod(s, &end);
			bool ok = end != s && !*end;
			free(s);
			if (!ok) return false;
		}
		JS_FreeValue(js, *v);
		*v = JS_NewFloat64(js, d);
		return true;
	}
	if (JS_IsString(old)) {
		if (JS_IsObject(*v) || JS_IsUndefined(*v) || JS_IsNull(*v)) return false;
		if (!JS_IsString(*v)) {
			char* s = js_cstr(*v);
			JS_FreeValue(js, *v);
			*v = js_str(s);
			free(s);
		}
		return true;
	}
	if (JS_IsBool(old)) return JS_IsBool(*v);
	return JS_IsObject(*v);
}
static void tell(Grid* g, int at) { // a changed row of a table, or anything in a tree (at < 0)
	QObj* o = obj_ref(&g->m.o);
	if (at >= 0) row_changed(&g->m, at);
	else {
		bool edit = g->edit;
		g->edit = true;
		row_note(&g->m, MC_RESET, 0, 0);
		mwatch_tell(&g->m.w);
		g->edit = edit;
	}
	obj_unref(o);
}
bool grid_set(QObj* g, JSValueConst row, int top, JSValueConst index, int c, int role, JSValueConst val) { // top: the row in a table, -1 in a tree
	QObj* col = column_at(g, c);
	if (!col || role < 0) return false;
	JSValue set = val_to_js(&col->v[NROLES + role]), k = val_to_js(&col->v[role]), v = JS_DupValue(js, val);
	bool ok = false;
	if (JS_IsFunction(js, set)) {
		JSValueConst a[2] = {index, val};
		JS_FreeValue(js, js_callv(set, JS_UNDEFINED, 2, a));
		ok = true;
	} else if (JS_IsString(k)) {
		char* s = js_cstr(k);
		JSValue old = js_prop(row, s);
		if ((ok = fits(old, &v))) js_set(row, s, JS_DupValue(js, v));
		else warn("%s: the value does not have the type of the role \"%s\"", g->type->name, s);
		JS_FreeValue(js, old);
		free(s);
	}
	JS_FreeValue(js, v);
	JS_FreeValue(js, k);
	JS_FreeValue(js, set);
	if (ok && obj_alive(g)) tell((Grid*) g, top);
	return ok;
}

static void gm_changed(QObj* o, bool count) { // after any change of the rows; count: and of their number
	if (!((Grid*) o)->ready) return;
	obj_ref(o);
	if (count) slot_notify(o, GM_ROWCOUNT);
	if (obj_alive(o)) slot_notify(o, GM_ROWS);
	obj_unref(o);
}
static bool gm_rows_set(QObj* o, int slot, const Val* v) {
	JSValue a = val_to_js(v);
	if (!JS_IsArray(a)) {
		if (!JS_IsUndefined(a) && !JS_IsNull(a)) warn("%s: rows must be an array", o->type->name);
		JS_FreeValue(js, a);
		return false;
	}
	int n = 0, len = js_len(a), left = MAX_NODES;
	JSValue* d = xmalloc(sizeof(JSValue) * (size_t) (len + 1));
	void* up[MAX_DEPTH];
	for (int i = 0; i < len; i++) {
		JSValue e = js_at(a, i);
		JSValue c = row_ok(o, e) ? row_copy(e, up, 0, &left) : JS_UNDEFINED;
		if (!JS_IsUndefined(c)) d[n++] = c;
		JS_FreeValue(js, e);
	}
	JS_FreeValue(js, a);
	obj_ref(o);
	bool count = ((Grid*) o)->m.rows.n != n;
	row_reset(&((Grid*) o)->m, d, n);
	free(d);
	if (obj_alive(o) && ((Grid*) o)->ready) {
		slot_notify(o, GM_ROWS);
		if (count && obj_alive(o)) slot_notify(o, GM_ROWCOUNT);
	}
	obj_unref(o);
	return true;
}
static JSValue gm_rows_get(QObj* o, int slot) {
	JSValue a = js_array();
	const RowModel* m = (RowModel*) o;
	for (int i = 0; i < m->rows.n; i++) js_push(a, JS_DupValue(js, m->rows.d[i]));
	return a;
}
static void gm_init(QObj* o) { ((Grid*) o)->m.roles = false; }
static void gm_complete(QObj* o) {
	Grid* g = (Grid*) o;
	g->ready = true;
	g->m.count2 = GM_ROWCOUNT;
	ObjList* l = o->v[GM_COLUMNS].l;
	obj_ref(o);
	put(o, GM_COLCOUNT, v_int(l ? l->n : 0));
	if (obj_alive(o) && g->m.rows.n) slot_notify(o, GM_ROWS);
	put(o, GM_ROWCOUNT, v_int(g->m.rows.n));
	if (obj_alive(o)) { // the columns are known now
		row_note(&g->m, MC_RESET, 0, 0);
		mwatch_tell(&g->m.w);
	}
	obj_unref(o);
}

JSValue plain_index(void* ud, int r, int c) { return index_new(ud, r, c); }
static bool in_rows(const QObj* o, int r, int n) { return r >= 0 && n >= 0 && r <= ((RowModel*) o)->rows.n - n; }
static JSValue bad_row(QObj* o, const char* what) { return warn("%s: %s: no such row", o->type->name, what), JS_UNDEFINED; }
static JSValue tm_insert(QObj* o, int argc, JSValueConst* argv) {
	int at = js_int(ARG(0));
	if (!in_rows(o, at, 0)) return bad_row(o, "insertRow");
	if (!row_ok(o, ARG(1))) return JS_UNDEFINED;
	obj_ref(o);
	row_insert((RowModel*) o, at, row_take(ARG(1)));
	if (obj_alive(o)) gm_changed(o, true);
	obj_unref(o);
	return JS_UNDEFINED;
}
static JSValue tm_append(QObj* o, int argc, JSValueConst* argv) {
	JSValue a[2] = {JS_NewInt32(js, ((RowModel*) o)->rows.n), ARG(0)};
	return tm_insert(o, 2, (JSValueConst*) a);
}
static JSValue tm_remove(QObj* o, int argc, JSValueConst* argv) {
	int at = js_int(ARG(0)), n = argc > 1 ? js_int(argv[1]) : 1;
	if (n <= 0 || !in_rows(o, at, n)) return bad_row(o, "removeRow");
	obj_ref(o);
	row_remove((RowModel*) o, at, n);
	if (obj_alive(o)) gm_changed(o, true);
	obj_unref(o);
	return JS_UNDEFINED;
}
static JSValue tm_clear(QObj* o, int argc, JSValueConst* argv) {
	obj_ref(o);
	bool count = ((RowModel*) o)->rows.n > 0;
	row_reset((RowModel*) o, NULL, 0);
	if (obj_alive(o)) gm_changed(o, count);
	obj_unref(o);
	return JS_UNDEFINED;
}
static JSValue tm_move(QObj* o, int argc, JSValueConst* argv) {
	int from = js_int(ARG(0)), to = js_int(ARG(1)), n = argc > 2 ? js_int(argv[2]) : 1;
	if (n <= 0 || !in_rows(o, from, n) || !in_rows(o, to, n)) return bad_row(o, "moveRow");
	obj_ref(o);
	row_move((RowModel*) o, from, to, n);
	if (obj_alive(o)) gm_changed(o, false);
	obj_unref(o);
	return JS_UNDEFINED;
}
static JSValue tm_set_row(QObj* o, int argc, JSValueConst* argv) {
	int at = js_int(ARG(0));
	RowModel* m = (RowModel*) o;
	if (in_rows(o, at, 0) && at == m->rows.n) return tm_insert(o, argc, argv);
	if (!in_rows(o, at, 1)) return bad_row(o, "setRow");
	if (!row_ok(o, ARG(1))) return JS_UNDEFINED;
	JSValue old = m->rows.d[at];
	m->rows.d[at] = row_take(ARG(1));
	JS_FreeValue(js, old);
	obj_ref(o);
	tell((Grid*) o, at);
	if (obj_alive(o)) gm_changed(o, false);
	obj_unref(o);
	return JS_UNDEFINED;
}
static JSValue tm_get_row(QObj* o, int argc, JSValueConst* argv) {
	int at = js_int(ARG(0));
	return in_rows(o, at, 1) ? row_take(((RowModel*) o)->rows.d[at]) : bad_row(o, "getRow");
}
static JSValue tm_index(QObj* o, int argc, JSValueConst* argv) {
	int r = js_int(ARG(0)), c = js_int(ARG(1));
	return in_rows(o, r, 1) && c >= 0 && c < o->v[GM_COLCOUNT].i ? plain_index(o, r, c) : no_index();
}
static JSValue tm_data(QObj* o, int argc, JSValueConst* argv) {
	int r = index_row(ARG(0)), c = index_col(ARG(0));
	return in_rows(o, r, 1) ? grid_get(o, ((RowModel*) o)->rows.d[r], r, c, role_of(ARG(1)), plain_index, o) : JS_UNDEFINED;
}
static JSValue tm_set_data(QObj* o, int argc, JSValueConst* argv) {
	int r = index_row(ARG(0)), c = index_col(ARG(0));
	if (!in_rows(o, r, 1)) return JS_FALSE;
	JSValue row = JS_DupValue(js, ((RowModel*) o)->rows.d[r]);
	bool ok = grid_set(o, row, r, ARG(0), c, argc > 2 ? role_of(argv[2]) : 2, ARG(1));
	JS_FreeValue(js, row);
	return JS_NewBool(js, ok);
}
static const PropDef tm_props[] = {{GM_COLUMNS, "columns", T_LIST, PF_SILENT}, {GM_ROWS, "rows", T_VAR, .set = gm_rows_set, .js_get = gm_rows_get}, {GM_ROWCOUNT, "rowCount", T_INT, PF_RO}, {GM_COLCOUNT, "columnCount", T_INT, PF_RO}};
static const MethodDef tm_methods[] = {{"appendRow", tm_append, 1}, {"insertRow", tm_insert, 2}, {"removeRow", tm_remove, 2}, {"setRow", tm_set_row, 2}, {"moveRow", tm_move, 3}, {"clear", tm_clear, 0}, {"getRow", tm_get_row, 1}, {"index", tm_index, 2}, {"data", tm_data, 2}, {"setData", tm_set_data, 3}};
TypeDef t_tablemodel = {.name = "TableModel", .module = "Qt.labs.qmlmodels", .super = &t_rowmodel, .size = sizeof(Grid), .nslots = GM_NSLOTS, PROPS(tm_props), METHODS(tm_methods), .default_prop = "columns", .init = gm_init, .complete = gm_complete};

// TreeModel
JSValue kids_of(JSValueConst row) { // undefined without any
	JSValue k = js_prop(row, "rows");
	if (JS_IsArray(k) && js_len(k) > 0) return k;
	JS_FreeValue(js, k);
	return JS_UNDEFINED;
}
static JSValue node_at(QObj* o, JSValueConst idx, JSValue* list, int* at) { // the row, and optionally the array holding it (undefined at the top)
	int path[MAX_DEPTH], n = 0;
	JSValue i = JS_DupValue(js, idx), row = JS_UNDEFINED, in = JS_UNDEFINED;
	for (int r; n < MAX_DEPTH && (r = index_row(i)) >= 0; n++) {
		path[n] = r;
		JSValue up = js_prop(i, "parent");
		JS_FreeValue(js, i);
		i = up;
	}
	JS_FreeValue(js, i);
	const RowModel* m = (RowModel*) o;
	if (n && path[n - 1] < m->rows.n) row = JS_DupValue(js, m->rows.d[path[n - 1]]);
	for (int k = n - 2; k >= 0 && !JS_IsUndefined(row); k--) {
		JS_FreeValue(js, in);
		in = kids_of(row);
		JS_FreeValue(js, row);
		row = JS_IsArray(in) && path[k] < js_len(in) ? js_at(in, path[k]) : JS_UNDEFINED;
	}
	if (at) *at = n ? path[0] : -1;
	if (list) *list = in;
	else JS_FreeValue(js, in);
	return row;
}
static void tree_edited(QObj* o) {
	obj_ref(o);
	bool count = o->v[GM_ROWCOUNT].i != ((RowModel*) o)->rows.n;
	tell((Grid*) o, -1);
	if (obj_alive(o)) gm_changed(o, count);
	obj_unref(o);
}
static JSValue tr_append(QObj* o, int argc, JSValueConst* argv) {
	JSValueConst v = argc > 1 ? argv[1] : ARG(0);
	if (!row_ok(o, v)) return JS_UNDEFINED;
	RowModel* m = (RowModel*) o;
	if (argc < 2 || index_row(argv[0]) < 0) vec_push(&m->rows, row_take(v));
	else {
		JSValue p = node_at(o, argv[0], NULL, NULL);
		if (JS_IsUndefined(p)) return bad_row(o, "appendRow");
		JSValue k = js_prop(p, "rows");
		if (!JS_IsArray(k)) {
			JS_FreeValue(js, k);
			k = js_array();
			js_set(p, "rows", JS_DupValue(js, k));
		}
		js_push(k, row_take(v));
		JS_FreeValue(js, k);
		JS_FreeValue(js, p);
	}
	return tree_edited(o), JS_UNDEFINED;
}
static JSValue tr_replace(QObj* o, JSValueConst idx, JSValueConst v) { // v undefined: removes the row
	RowModel* m = (RowModel*) o;
	JSValue list, row = node_at(o, idx, &list, NULL);
	int at = index_row(idx);
	bool del = JS_IsUndefined(v), ok = !JS_IsUndefined(row);
	JS_FreeValue(js, row);
	if (!ok) return JS_FreeValue(js, list), bad_row(o, del ? "removeRow" : "setRow");
	if (JS_IsArray(list)) {
		if (del) {
			JSValue f = js_prop(list, "splice"), a[2] = {JS_NewInt32(js, at), JS_NewInt32(js, 1)};
			JS_FreeValue(js, js_callv(f, list, 2, (JSValueConst*) a));
			JS_FreeValue(js, f);
		} else JS_SetPropertyUint32(js, list, (uint32_t) at, row_take(v));
	} else {
		JSValue old = m->rows.d[at];
		if (del) vec_del(&m->rows, at);
		else m->rows.d[at] = row_take(v);
		JS_FreeValue(js, old);
	}
	JS_FreeValue(js, list);
	return tree_edited(o), JS_UNDEFINED;
}
static JSValue tr_set_row(QObj* o, int argc, JSValueConst* argv) { return row_ok(o, ARG(1)) ? tr_replace(o, ARG(0), argv[1]) : JS_UNDEFINED; }
static JSValue tr_remove(QObj* o, int argc, JSValueConst* argv) { return tr_replace(o, ARG(0), JS_UNDEFINED); }
static JSValue tr_get_row(QObj* o, int argc, JSValueConst* argv) {
	JSValue row = node_at(o, ARG(0), NULL, NULL), c = JS_IsUndefined(row) ? JS_UNDEFINED : row_take(row);
	JS_FreeValue(js, row);
	return c;
}
static JSValue tr_index(QObj* o, int argc, JSValueConst* argv) {
	int c = js_int(ARG(1)), n = JS_IsArray(ARG(0)) ? js_len(ARG(0)) : 0;
	if (!n || n > MAX_DEPTH || c < 0 || c >= o->v[GM_COLCOUNT].i) return no_index();
	JSValue i = no_index();
	for (int k = 0; k < n; k++) {
		JSValue r = js_at(ARG(0), k);
		i = tree_index(o, MAX(js_int(r), 0), k == n - 1 ? c : 0, i);
		JS_FreeValue(js, r);
	}
	JSValue row = node_at(o, i, NULL, NULL);
	bool ok = !JS_IsUndefined(row);
	JS_FreeValue(js, row);
	if (ok) return i;
	JS_FreeValue(js, i);
	return no_index();
}
JSValue same_index(void* ud, int r, int c) { return JS_DupValue(js, *(JSValueConst*) ud); }
static JSValue tr_data(QObj* o, int argc, JSValueConst* argv) {
	JSValue i = ARG(0), row = node_at(o, i, NULL, NULL), v = JS_UNDEFINED;
	if (!JS_IsUndefined(row)) v = grid_get(o, row, index_row(i), index_col(i), role_of(ARG(1)), same_index, &i);
	JS_FreeValue(js, row);
	return v;
}
static JSValue tr_set_data(QObj* o, int argc, JSValueConst* argv) {
	JSValue row = node_at(o, ARG(0), NULL, NULL);
	bool ok = !JS_IsUndefined(row) && grid_set(o, row, -1, ARG(0), index_col(ARG(0)), argc > 2 ? role_of(argv[2]) : 2, ARG(1));
	JS_FreeValue(js, row);
	return JS_NewBool(js, ok);
}
static const MethodDef tr_methods[] = {{"appendRow", tr_append, 2}, {"removeRow", tr_remove, 1}, {"setRow", tr_set_row, 2}, {"clear", tm_clear, 0}, {"getRow", tr_get_row, 1}, {"index", tr_index, 2}, {"data", tr_data, 2}, {"setData", tr_set_data, 3}};
TypeDef t_treemodel = {.name = "TreeModel", .module = "Qt.labs.qmlmodels", .super = &t_rowmodel, .size = sizeof(Grid), .nslots = GM_NSLOTS, PROPS(tm_props), METHODS(tr_methods), .default_prop = "columns", .init = gm_init, .complete = gm_complete};
void reg_tablemodel(void) { type_register(&t_column), type_register(&t_tablemodel), type_register(&t_treemodel); }
