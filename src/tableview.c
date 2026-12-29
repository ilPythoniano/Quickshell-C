// tableview: TableView and TreeView. A grid on Flickable that keeps delegates only for the visible cells.
#include "table.h"
#include "engine_int.h"

enum { TV_MODEL = FL_NSLOTS, TV_DELEGATE, TV_ROWSP, TV_COLSP, TV_ROWS, TV_COLS, TV_LEFT, TV_RIGHT, TV_TOP, TV_BOTTOM, TV_COLW, TV_ROWH, TV_REUSE, TV_ANIMATE, TV_ALTERNATE, TV_KEYNAV, TV_PTRNAV, TV_RESCOL, TV_RESROW,
	TV_SYNC, TV_SYNCDIR, TV_SELMODEL, TV_SELBEH, TV_SELMODE, TV_EDITTRIG, TV_CURROW, TV_CURCOL, TV_HEAD, TV_NSLOTS };
#define DEFAULT_SIZE 50
#define BUCKETS 256
#define MAX_CELLS 20000 // delegates of one view

typedef struct { int i; double pos, size; } Line; // a loaded column or row
typedef struct Cell { struct Cell* next; int r, c; QObj *o, *vars, *st; bool keep; } Cell; // st: what only `required` properties see
typedef struct { JSValue row, index; int depth; bool kids, open; } Node; // a visible row of a tree
typedef Vec(Node) Nodes;
typedef struct Table {
	Flick f;
	Rows rows;
	bool watching;
	Vec(Line) ln[2];     // columns, rows
	Cell* tab[BUCKETS];
	int ncells, n[2];
	Vec(struct { int i; double v; }) ex[2]; // set by setColumnWidth and setRowHeight
	double avg[2], cs[2], tail[2]; // average size; content size written last, end of the last line once it is loaded or -1
	struct { bool on; int i, mode; double off; } goal[2];
	bool ready, busy, dirty, fresh /* start again at the first cell */, resize /* sizes are measured again */, told;
	Vec(struct Table*) slaves; // views whose syncView this is
	struct Table* sync;
	QObj* sel;
	Nodes flat;          // TreeView
	Vec(JSValue) open;   // expanded rows
	double px, py;
} Table;
static TypeDef t_tableview, t_treeview;
static int s_layout, s_expanded, s_collapsed;
#define O(t) (&(t)->f.it.o)
#define SV(t) (O(t)->v)
static bool is_table(QObj* o) { return obj_alive(o) && obj_isa(o, &t_tableview); }
static bool is_tree(const Table* t) { return obj_isa(&t->f.it.o, &t_treeview); }
static QObj* grid_of(const Table* t) { return obj_alive(t->rows.m) && (obj_isa(t->rows.m, &t_tablemodel) || obj_isa(t->rows.m, &t_treemodel)) ? t->rows.m : NULL; }
static void refresh(Table* t) { t->resize = true, item_polish(&t->f.it); }
static bool synced(const Table* t, int a) { return t->sync && O(t)->v[TV_SYNCDIR].i & (a ? 2 : 1); }
static double gap(const Table* t, int a) { return O(t)->v[a ? TV_ROWSP : TV_COLSP].d; }
static double span(const Table* t, int a) { return a ? item_h(&t->f.it) : item_w(&t->f.it); }
static double at(const Table* t, int a) { return O(t)->v[FL_CX + a].d; }

// ---- Counts and data ------------------------------------------------------------------------------------------------
static int count_of(Table* t, int a) {
	int head = SV(t)[TV_HEAD].i;
	QObj* g = grid_of(t);
	if (is_tree(t)) return a ? t->flat.n : g ? g->v[GM_COLCOUNT].i : 0;
	bool none = !t->rows.m && (JS_IsUndefined(t->rows.v) || JS_IsNull(t->rows.v));
	if (head && none) return a == head - 1 ? (t->sync ? t->sync->n[a] : 0) : 1;
	if (head && !g) return a == head - 1 ? rows_count(&t->rows) : 1;
	if (g) return a ? ((RowModel*) g)->rows.n : g->v[GM_COLCOUNT].i;
	int n = rows_count(&t->rows);
	return a ? n : !none;
}
static int index_of(const Table* t, int r, int c) { return r + c * t->n[1]; }

enum { CV_INDEX, CV_ROW, CV_COLUMN, CV_MODEL, CV_DATA, CV_NSLOTS };
typedef struct { QObj o; Table* t; int r, c; bool filling; } CellVars; // t: NULL once the cell is gone
static void cv_self(QObj* o, int slot) { slot_store(o, slot, v_obj(o)); }
static const PropDef cv_props[] = {{CV_INDEX, "index", T_INT, PF_RO}, {CV_ROW, "row", T_INT, PF_RO}, {CV_COLUMN, "column", T_INT, PF_RO}, {CV_MODEL, "model", T_OBJ, PF_RO, .refresh = cv_self}, {CV_DATA, "modelData", T_VAR, PF_RO}};
static TypeDef t_cellvars = {.name = "CellContext", .size = sizeof(CellVars), .nslots = CV_NSLOTS, PROPS(cv_props)};
enum { CS_CURRENT, CS_SELECTED, CS_EDITING, CS_TREE, CS_ISTREE, CS_EXPANDED, CS_KIDS, CS_DEPTH, CS_VIEW, CS_NSLOTS };
static const PropDef cs_props[] = {{CS_VIEW, "tableView", T_OBJ, PF_RO}, {CS_CURRENT, "current", T_BOOL, PF_RO}, {CS_SELECTED, "selected", T_BOOL, PF_RO}, {CS_EDITING, "editing", T_BOOL, PF_RO}, {CS_TREE, "treeView", T_OBJ, PF_RO}, {CS_ISTREE, "isTreeNode", T_BOOL, PF_RO}, {CS_EXPANDED, "expanded", T_BOOL, PF_RO}, {CS_KIDS, "hasChildren", T_BOOL, PF_RO}, {CS_DEPTH, "depth", T_INT, PF_RO}};
static TypeDef t_cellstate = {.name = "CellState", .size = sizeof(QObj), .nslots = CS_NSLOTS, PROPS(cs_props)};

static JSValue cell_index(Table* t, int r, int c) { // the model index of a cell
	QObj* g = grid_of(t);
	if (r < 0 || c < 0 || r >= t->n[1] || c >= t->n[0]) return no_index();
	if (is_tree(t)) return r < t->flat.n ? tree_index(g, index_row(t->flat.d[r].index), c, js_prop(t->flat.d[r].index, "parent")) : no_index();
	return t->rows.m ? index_new(t->rows.m, r, c) : no_index();
}
static JSValue row_value(Table* t, int r) { // borrowed
	QObj* g = grid_of(t);
	if (is_tree(t)) return r < t->flat.n ? t->flat.d[r].row : JS_UNDEFINED;
	return g && r < ((RowModel*) g)->rows.n ? ((RowModel*) g)->rows.d[r] : JS_UNDEFINED;
}
static void role_written(QObj* o, int slot) { // `model.display = x` in a delegate
	CellVars* v = (CellVars*) o;
	if (v->filling || !v->t || !grid_of(v->t)) return;
	int role = 0;
	while (role < NROLES && strcmp(role_names[role], slot_info(o, slot)->cname)) role++;
	JSValue row = JS_DupValue(js, row_value(v->t, v->r)), i = cell_index(v->t, v->r, v->c), x = val_to_js(&o->v[slot]);
	if (role < NROLES && JS_IsObject(row)) grid_set(grid_of(v->t), row, is_tree(v->t) ? -1 : v->r, i, v->c, role, x);
	JS_FreeValue(js, x), JS_FreeValue(js, i), JS_FreeValue(js, row);
}
static const PropDef role_def = {.t = T_VAR, .changed = role_written};
static const Shape* vars_shape(QObj* g) { // with the roles that some column gives
	static struct { unsigned mask; const Shape* s; } cache[16];
	static int used;
	unsigned mask = g ? 0 : 1;
	const ObjList* l = g ? g->v[GM_COLUMNS].l : NULL;
	for (int i = 0; l && i < l->n; i++)
		for (int r = 0; r < NROLES && obj_alive(l->d[i]); r++)
			if (!JS_IsUndefined(val_js(&l->d[i]->v[r])) || l->d[i]->v[r].t != T_VAR) mask |= 1u << r;
	for (int i = 0; i < used; i++)
		if (cache[i].mask == mask) return cache[i].s;
	if (used == LEN(cache)) mask = (1u << NROLES) - 1; // the last one has them all
	if (used == LEN(cache) && cache[used - 1].mask == mask) return cache[used - 1].s;
	Shape* s = shape_new(type_shape(&t_cellvars), NULL);
	for (int r = 0; r < NROLES; r++)
		if (mask & 1u << r) shape_add_prop(s, role_names[r], T_VAR, 0)->def = &role_def;
	int k = used < LEN(cache) ? used++ : LEN(cache) - 1;
	cache[k].mask = mask, cache[k].s = s;
	return s;
}
static void vars_fill(Table* t, QObj* o, int r, int c) {
	if (o->type != &t_cellvars) { // a list model
		int i = SV(t)[TV_HEAD].i == 1 ? c : r, row = slot_find(o, "row"), col = slot_find(o, "column");
		obj_ref(o);
		rows_refresh(&t->rows, i, o);
		if (obj_alive(o) && row >= 0) set_int(o, row, i); // also in a horizontal header
		if (obj_alive(o) && col >= 0) set_int(o, col, 0);
		obj_unref(o);
		return;
	}
	CellVars* v = (CellVars*) o;
	QObj* g = grid_of(t);
	v->filling = true, v->r = r, v->c = c, v->t = t;
	obj_ref(o);
	set_int(o, CV_INDEX, index_of(t, r, c));
	set_int(o, CV_ROW, r);
	set_int(o, CV_COLUMN, c);
	for (int s = CV_NSLOTS; obj_alive(o) && s < o->shape->slots.n; s++) {
		JSValue x;
		if (g && grid_of(t) == g) {
			int role = 0;
			while (role < NROLES && strcmp(role_names[role], slot_info(o, s)->cname)) role++;
			JSValue i = cell_index(t, r, c), row = JS_DupValue(js, row_value(t, r));
			x = role < NROLES ? grid_get(g, row, r, c, role, same_index, &i) : JS_UNDEFINED;
			JS_FreeValue(js, row), JS_FreeValue(js, i);
		} else x = JS_NewInt32(js, (SV(t)[TV_HEAD].i == 1 ? c : r) + 1); // a header without a model counts
		if (s == CV_NSLOTS) set_val(o, CV_DATA, v_js(JS_DupValue(js, x)));
		set_val(o, s, v_js(x));
	}
	v->filling = false;
	obj_unref(o);
}
static bool cell_selected(Table* t, int r, int c) {
	QObj* s = t->sel;
	if (!obj_alive(s)) return false;
	JSValue f = obj_get(s, "isSelected"), i = cell_index(t, r, c), self = obj_js(s), v = JS_IsFunction(js, f) ? js_callv(f, self, 1, (JSValueConst*) &i) : JS_UNDEFINED;
	bool on = JS_ToBool(js, v) > 0;
	JS_FreeValue(js, v), JS_FreeValue(js, i), JS_FreeValue(js, f), JS_FreeValue(js, self);
	return on;
}
static void state_fill(Table* t, Cell* k) {
	QObj* o = obj_ref(k->st);
	int r = k->r, c = k->c;
	bool sel = cell_selected(t, r, c);
	if (obj_alive(o)) set_bool(o, CS_CURRENT, r == SV(t)[TV_CURROW].i && c == SV(t)[TV_CURCOL].i);
	if (obj_alive(o)) set_bool(o, CS_SELECTED, sel);
	if (obj_alive(o)) set_obj(o, CS_VIEW, O(t));
	if (is_tree(t) && r < t->flat.n) {
		Node n = t->flat.d[r];
		if (obj_alive(o)) set_obj(o, CS_TREE, O(t));
		if (obj_alive(o)) set_bool(o, CS_ISTREE, c == 0);
		if (obj_alive(o)) set_bool(o, CS_EXPANDED, n.open);
		if (obj_alive(o)) set_bool(o, CS_KIDS, n.kids);
		if (obj_alive(o)) set_int(o, CS_DEPTH, n.depth);
	}
	obj_unref(o);
}

// ---- Cells ----------------------------------------------------------------------------------------------------------
static Cell** bucket(Table* t, int r, int c) { return &t->tab[((unsigned) r * 31 + (unsigned) c) % BUCKETS]; }
static Cell* cell_at(Table* t, int r, int c) {
	Cell* k = *bucket(t, r, c);
	while (k && (k->r != r || k->c != c)) k = k->next;
	return k;
}
static Item* cell_item(const Cell* k) { return k && obj_alive(k->o) ? as_item(k->o) : NULL; }
static void cell_free(Cell* k) { // taken out of the table already
	if (k->vars && k->vars->type == &t_cellvars) ((CellVars*) k->vars)->t = NULL;
	if (k->o) {
		if (obj_alive(k->o)) {
			Item* it = as_item(k->o);
			if (it) item_set_parent(it, NULL, -1);
			if (obj_alive(k->o)) obj_delete_later(k->o);
		}
		obj_unref(k->o);
	}
	if (k->vars) obj_unref(k->vars);
	if (k->st) obj_unref(k->st);
	free(k);
}
static void cells_drop(Table* t, bool all) { // those without `keep`
	Cell* gone = NULL;
	for (int b = 0; b < BUCKETS; b++)
		for (Cell** p = &t->tab[b]; *p;) {
			Cell* k = *p;
			if (!all && k->keep) {
				p = &k->next;
				continue;
			}
			*p = k->next;
			k->next = gone, gone = k;
			t->ncells--;
		}
	while (gone) {
		Cell* k = gone;
		gone = k->next;
		cell_free(k);
	}
}
typedef Vec(Cell*) Cells;
static Cells cells_all(Table* t) { // handlers may change the table while the caller walks: it checks each with cell_lives()
	Cells l = {0};
	for (int b = 0; b < BUCKETS; b++)
		for (Cell* k = t->tab[b]; k; k = k->next) vec_push(&l, k);
	return l;
}
static bool cell_lives(Table* t, const Cell* k) {
	for (int b = 0; b < BUCKETS; b++)
		for (const Cell* x = t->tab[b]; x; x = x->next)
			if (x == k) return true;
	return false;
}
static bool cell_make(Table* t, int r, int c) { // false: the view is gone
	QObj *o = O(t), *d = slot_obj(o, TV_DELEGATE), *vars, *k = NULL;
	if (!d || t->ncells >= MAX_CELLS) return true;
	if (grid_of(t) || is_tree(t) || (SV(t)[TV_HEAD].i && !t->rows.m && !rows_count(&t->rows))) {
		vars = obj_alloc(vars_shape(grid_of(t)), NULL);
		vars->fl |= OF_COMPLETE;
	} else vars = rows_vars(&t->rows, SV(t)[TV_HEAD].i == 1 ? c : r);
	Cell* x = xcalloc(1, sizeof *x);
	x->r = r, x->c = c, x->vars = obj_ref(vars), x->st = obj_ref(obj_new(&t_cellstate, NULL));
	Cell** b = bucket(t, r, c);
	x->next = *b, *b = x;
	t->ncells++;
	vars_fill(t, vars, r, c);
	state_fill(t, x);
	if (row_choose) d = row_choose(d, vars);
	comp_extra = x->st;
	int mark = item_settle_mark();
	Creation* cr = d ? component_begin(d, o, vars, JS_UNDEFINED, &k) : NULL;
	comp_extra = NULL;
	if (!cr || !k) {
		if (cr) comp_finish(cr);
		obj_destroy(vars), obj_destroy(x->st);
		return obj_alive(o);
	}
	x->o = obj_ref(k);
	obj_set_parent(vars, k), obj_set_parent(x->st, k);
	k->fl |= OF_DELEGATE;
	Item* it = as_item(k);
	if (it) item_set_parent(it, t->f.body, -1);
	comp_finish(cr);
	obj_ref(k);
	if (it && obj_alive(k) && obj_alive(o)) item_settle(it, mark);
	obj_unref(k);
	return obj_alive(o);
}

// ---- Layout ---------------------------------------------------------------------------------------------------------
static int known(const Table* t, int a, int i) {
	for (int k = 0; k < t->ex[a].n; k++)
		if (t->ex[a].d[k].i == i) return k;
	return -1;
}
static double given(Table* t, int a, int i) { // by the provider or by hand; negative: measure the cells
	JSValue f = val_to_js(&SV(t)[a ? TV_ROWH : TV_COLW]);
	double d = -1;
	if (JS_IsFunction(js, f)) {
		JSValue n = JS_NewInt32(js, i), v = js_callv(f, JS_UNDEFINED, 1, (JSValueConst*) &n);
		d = js_num(v);
		JS_FreeValue(js, v);
	} else {
		int k = known(t, a, i);
		if (k >= 0) d = t->ex[a].d[k].v;
	}
	JS_FreeValue(js, f);
	return isfinite(d) ? d : -1;
}
static double measure(Table* t, int a, int i) { // the largest implicit size of the loaded cells
	double m = 0;
	for (int k = 0; k < t->ln[!a].n; k++) {
		int o = t->ln[!a].d[k].i;
		Item* it = cell_item(a ? cell_at(t, i, o) : cell_at(t, o, i));
		if (it) m = MAX(m, slot_get(&it->o, a ? IT_IH : IT_IW)->d);
	}
	return m > 0 ? m : DEFAULT_SIZE;
}
static bool fill_line(Table* t, int a, int i) { // creates its cells
	for (int k = 0; k < t->ln[!a].n; k++) {
		int o = t->ln[!a].d[k].i, r = a ? i : o, c = a ? o : i;
		if (!cell_at(t, r, c) && !cell_make(t, r, c)) return false;
	}
	return true;
}
static bool line_size(Table* t, int a, int i, double* s) {
	*s = given(t, a, i);
	if (!obj_alive(O(t)) || !fill_line(t, a, i)) return false;
	if (*s < 0) *s = measure(t, a, i);
	return true;
}
static int visible_near(Table* t, int a, int i, int step) { // the next line with a size; -1: none
	for (; i >= 0 && i < t->n[a]; i += step)
		if (given(t, a, i) != 0) return i;
	return -1;
}
static double line_end(const Table* t, int a) { const Line* l = &t->ln[a].d[t->ln[a].n - 1]; return l->pos + l->size; }
static void line_insert(Table* t, int a, Line l, bool front) {
	vec_push(&t->ln[a], l);
	if (!front) return;
	memmove(&t->ln[a].d[1], &t->ln[a].d[0], sizeof(Line) * (size_t) (t->ln[a].n - 1));
	t->ln[a].d[0] = l;
}
static bool load_edges(Table* t, int a) { // false: the view is gone
	double v0 = at(t, a), v1 = v0 + span(t, a), sp = gap(t, a);
	for (int i; t->ln[a].n && line_end(t, a) + sp < v1 && t->ncells < MAX_CELLS && (i = visible_near(t, a, t->ln[a].d[t->ln[a].n - 1].i + 1, 1)) >= 0;) {
		if (t->dirty) return true; // the provider changed the model
		Line l = {i, line_end(t, a) + sp, 0};
		if (!line_size(t, a, i, &l.size)) return false;
		if (t->dirty) return true;
		line_insert(t, a, l, false);
	}
	for (int i; t->ln[a].n && t->ln[a].d[0].pos - sp > v0 && t->ncells < MAX_CELLS && (i = visible_near(t, a, t->ln[a].d[0].i - 1, -1)) >= 0;) {
		if (t->dirty) return true;
		Line l = {i};
		if (!line_size(t, a, i, &l.size)) return false;
		if (t->dirty) return true;
		l.pos = t->ln[a].d[0].pos - sp - l.size;
		line_insert(t, a, l, true);
	}
	return true;
}
static void unload_edges(Table* t, int a) {
	double v0 = at(t, a), v1 = v0 + span(t, a);
	while (t->ln[a].n > 1 && t->ln[a].d[0].pos + t->ln[a].d[0].size <= v0) vec_del(&t->ln[a], 0);
	while (t->ln[a].n > 1 && t->ln[a].d[t->ln[a].n - 1].pos >= v1) t->ln[a].n--;
}
static void anchor(Table* t, int a) { // makes sure that some line is there to grow from
	double v0 = at(t, a), step = t->avg[a] + gap(t, a);
	if (t->ln[a].n && !t->fresh && !(t->goal[a].on && t->goal[a].i >= 0)) {
		double off = MAX(t->ln[a].d[0].pos - (v0 + span(t, a)), v0 - line_end(t, a));
		if (off < span(t, a)) return; // near enough to walk there
	}
	if (t->goal[a].on && !t->fresh)
		for (int k = 0; k < t->ln[a].n; k++)
			if (t->ln[a].d[k].i == t->goal[a].i) return;
	t->ln[a].n = 0;
	int i = 0;
	double pos = 0;
	if (t->goal[a].on && step > 0) i = t->goal[a].i, pos = i * step;
	else if (!t->fresh && v0 > 0 && step > 0) i = (int) CLAMP(v0 / step, 0, t->n[a] - 1), pos = i * step;
	int k = visible_near(t, a, i, 1);
	if (k < 0) k = visible_near(t, a, i, -1);
	Line l = {k, pos, k >= 0 ? MAX(given(t, a, k), 0) : 0};
	if (k < 0 || t->dirty) return;
	t->ln[a].n = 0;
	vec_push(&t->ln[a], l);
}
static bool settle(Table* t) { // the lines and cells for the viewport; false: the view is gone
	for (int a = 0; a < 2; a++) {
		if (synced(t, a)) {
			t->ln[a].n = 0;
			for (int k = 0; k < t->sync->ln[a].n; k++)
				if (t->sync->ln[a].d[k].i < t->n[a]) vec_push(&t->ln[a], t->sync->ln[a].d[k]);
		} else {
			while (t->ln[a].n && t->ln[a].d[t->ln[a].n - 1].i >= t->n[a]) t->ln[a].n--;
			if (t->resize && at(t, a) <= SV(t)[FL_OX + a].d + .001) t->ln[a].n = 0; // hidden lines may have come back
			double first = t->ln[a].n ? t->ln[a].d[0].pos : 0;
			for (int k = t->ln[a].n - 1; k >= 0 && t->resize; k--)
				if (given(t, a, t->ln[a].d[k].i) == 0 && k < t->ln[a].n) vec_del(&t->ln[a], k);
			if (t->ln[a].n) t->ln[a].d[0].pos = first;
			anchor(t, a);
		}
	}
	if (!t->ln[0].n || !t->ln[1].n) {
		t->ln[0].n = t->ln[1].n = 0;
		return true;
	}
	for (int pass = 0; pass < 6 && !t->dirty; pass++) {
		for (int a = 0; a < 2; a++) {
			for (int k = 0; k < t->ln[a].n; k++) { // the first line, and with `resize` all of them
				Line* l = &t->ln[a].d[k];
				if (l->size > 0 && !t->resize) continue;
				double s;
				int i = l->i;
				if (synced(t, a)) {
					if (!fill_line(t, a, i)) return false;
				} else {
					if (!line_size(t, a, i, &s)) return false;
					if (t->dirty || k >= t->ln[a].n) return true;
					t->ln[a].d[k].size = s;
				}
				if (k && !synced(t, a)) t->ln[a].d[k].pos = t->ln[a].d[k - 1].pos + t->ln[a].d[k - 1].size + gap(t, a);
			}
			if (synced(t, a)) continue;
			int n = t->ln[a].n;
			if (!load_edges(t, a)) return false;
			if (t->dirty) return true;
			unload_edges(t, a);
			if (t->ln[a].n != n && t->resize) a = 1; // measured again with the new cells
		}
		if (!t->resize) break;
		if (pass == 4) t->resize = false;
	}
	for (int k = 0; k < t->ln[1].n && !t->dirty; k++)
		if (!fill_line(t, 1, t->ln[1].d[k].i)) return false;
	return true;
}
static void place(Table* t) {
	Cells l = cells_all(t);
	for (int i = 0; i < l.n; i++) l.d[i]->keep = false;
	for (int y = 0; y < t->ln[1].n; y++)
		for (int x = 0; x < t->ln[0].n; x++) {
			Cell* k = cell_at(t, t->ln[1].d[y].i, t->ln[0].d[x].i);
			if (k) k->keep = true;
		}
	vec_free(&l);
	cells_drop(t, false);
	for (int y = 0; y < t->ln[1].n; y++)
		for (int x = 0; x < t->ln[0].n; x++) {
			Item* it = cell_item(cell_at(t, t->ln[1].d[y].i, t->ln[0].d[x].i));
			if (!it) continue;
			obj_ref(&it->o);
			item_set_pos(it, t->ln[0].d[x].pos, t->ln[1].d[y].pos);
			if (obj_alive(&it->o) && y < t->ln[1].n && x < t->ln[0].n) item_set_size(it, t->ln[0].d[x].size, t->ln[1].d[y].size);
			obj_unref(&it->o);
			if (t->dirty || !obj_alive(O(t))) return;
		}
}
static void bounds(Table* t, int a, bool averages) { // average, origin and content size
	QObj* o = O(t);
	double end = 0, sp = gap(t, a), origin = 0;
	t->tail[a] = -1;
	if (synced(t, a)) end = t->sync->cs[a], t->tail[a] = t->sync->tail[a], origin = SV(t->sync)[FL_OX + a].d;
	else if (t->ln[a].n) {
		const Line f = t->ln[a].d[0], l = t->ln[a].d[t->ln[a].n - 1];
		if (averages) {
			double sum = 0;
			for (int k = 0; k < t->ln[a].n; k++) sum += t->ln[a].d[k].size;
			t->avg[a] = sum / t->ln[a].n;
		}
		int next = visible_near(t, a, l.i + 1, 1), prev = visible_near(t, a, f.i - 1, -1);
		if (next < 0) t->tail[a] = l.pos + l.size;
		end = !averages ? t->cs[a] : l.pos + l.size + (next < 0 ? 0 : (t->n[a] - next) * (t->avg[a] + sp));
		if (prev < 0) origin = f.pos;
		else if (f.pos <= 0) origin = f.pos - (prev + 1) * (t->avg[a] + sp);
	}
	bool own = o->v[FL_CW + a].d < 0 || o->v[FL_CW + a].d == t->cs[a], less = end < t->cs[a];
	t->cs[a] = end;
	if (fabs(o->v[FL_OX + a].d - origin) > .001) set_real(o, FL_OX + a, origin);
	if (obj_alive(o) && own) set_real(o, FL_CW + a, end);
	if (!obj_alive(o) || !less || t->f.ax[a].drag || t->f.ax[a].dur > 0) return;
	double lo, hi;
	flick_bounds(&t->f, a, &lo, &hi);
	if (at(t, a) > hi) flick_to(&t->f, a, hi, 0);
}
static void tv_extent(Flick* f, int a, double* lo, double* hi) {
	const Val* v = f->it.o.v;
	double c = v[FL_CW + a].d, tail = ((Table*) f)->tail[a];
	if (tail >= 0 && c == ((Table*) f)->cs[a]) c = tail;
	*lo = v[FL_OX + a].d - v[a ? FL_TM : FL_LM].d;
	*hi = (c < 0 ? 0 : c) + v[a ? FL_BM : FL_RM].d - (a ? item_h(&f->it) : item_w(&f->it));
}
static void reach(Table* t, int a) { // positionViewAt*
	if (!t->goal[a].on) return;
	const Line* l = NULL;
	for (int k = 0; k < t->ln[a].n; k++)
		if (t->ln[a].d[k].i == t->goal[a].i) l = &t->ln[a].d[k];
	t->goal[a].on = false;
	if (!l) return;
	int m = t->goal[a].mode;
	double v0 = at(t, a), s = span(t, a), off = t->goal[a].off, to = v0, start = l->pos + off, end = l->pos + l->size - s + off, lo, hi;
	bool whole = l->pos >= v0 && l->pos + l->size <= v0 + s, part = l->pos + l->size > v0 && l->pos < v0 + s;
	if (m & (a ? 32 : 1)) to = start;
	else if (m & (a ? 64 : 2)) to = end;
	else if (m & (a ? 128 : 4)) to = l->pos + (l->size - s) / 2 + off;
	else if ((m & 4096 && !part) || (m & 8192 && !whole)) to = l->pos < v0 ? start - 2 * off : end;
	flick_bounds(&t->f, a, &lo, &hi);
	to = CLAMP(to, lo, hi);
	if (fabs(to - v0) > .001) flick_to(&t->f, a, to, 0);
}
static void show_edges(Table* t) {
	const struct { int slot, a, last; } e[] = {{TV_LEFT, 0, 0}, {TV_RIGHT, 0, 1}, {TV_TOP, 1, 0}, {TV_BOTTOM, 1, 1}};
	for (int i = 0; i < LEN(e) && obj_alive(O(t)); i++) set_int(O(t), e[i].slot, t->ln[e[i].a].n ? t->ln[e[i].a].d[e[i].last ? t->ln[e[i].a].n - 1 : 0].i : -1);
}
static void flatten(Table* t);
static const Line* loaded(QObj* o, int a, int i) {
	const Table* t = (Table*) o;
	for (int k = 0; k < t->ln[a].n; k++)
		if (t->ln[a].d[k].i == i) return &t->ln[a].d[k];
	return NULL;
}
static void lay(Table* t) {
	QObj* o = O(t);
	if (!t->ready || !obj_alive(o)) return;
	if (t->busy) {
		t->dirty = true;
		return;
	}
	t->busy = true;
	obj_ref(o);
	int rounds = 0;
	do {
		t->dirty = false;
		for (int a = 0; a < 2 && obj_alive(o); a++) {
			t->n[a] = MAX(count_of(t, a), 0);
			set_int(o, a ? TV_ROWS : TV_COLS, t->n[a]);
		}
		if (!obj_alive(o) || span(t, 0) <= 0 || span(t, 1) <= 0) break;
		bool average = t->resize || t->fresh || t->avg[0] <= 0;
		if (t->fresh) {
			cells_drop(t, true);
			t->resize = true;
			for (int a = 0; a < 2 && obj_alive(o); a++)
				if (!synced(t, a) && !t->goal[a].on && at(t, a) != 0) flick_to(&t->f, a, 0, 0);
			t->dirty = false;
			if (!obj_alive(o)) break;
		}
		for (int a = 0; a < 2 && obj_alive(o); a++) // on the way to a line that is not loaded
			if (t->goal[a].on && !loaded(o, a, t->goal[a].i) && t->avg[a] > 0) flick_to(&t->f, a, MIN(t->goal[a].i, MAX(t->n[a] - 1, 0)) * (t->avg[a] + gap(t, a)), 0);
		if (!obj_alive(o)) break;
		t->dirty = false;
		if (!settle(t)) break;
		t->fresh = false;
		if (t->dirty) continue;
		for (int a = 0; a < 2 && obj_alive(o); a++) bounds(t, a, average);
		for (int a = 0; a < 2 && obj_alive(o); a++) reach(t, a);
		if (!obj_alive(o) || t->dirty) continue;
		place(t);
		if (!obj_alive(o)) break;
		t->resize = false;
		show_edges(t);
	} while (obj_alive(o) && t->dirty && ++rounds < 5);
	t->busy = false;
	if (obj_alive(o)) {
		emit0(o, s_layout);
		for (int i = 0; obj_alive(o) && i < t->slaves.n; i++) lay(t->slaves.d[i]);
		if (obj_alive(o) && t->dirty) item_polish(&t->f.it);
	}
	obj_unref(o);
}
static void tv_moved(Flick* f) {
	Table* t = (Table*) f;
	QObj* o = O(t);
	if (t->busy) t->dirty = true;
	if (!t->ready) return;
	obj_ref(o);
	for (int a = 0; a < 2 && obj_alive(o); a++) {
		double p = at(t, a);
		if (synced(t, a) && at(t->sync, a) != p && !t->sync->busy) flick_to(&t->sync->f, a, p, 0);
		for (int i = 0; obj_alive(o) && i < t->slaves.n; i++)
			if (synced(t->slaves.d[i], a) && at(t->slaves.d[i], a) != p) flick_to(&t->slaves.d[i]->f, a, p, 0);
	}
	if (obj_alive(o) && !t->busy) {
		bool far = false;
		for (int a = 0; a < 2; a++) far |= t->ln[a].n && !synced(t, a) && MAX(t->ln[a].d[0].pos - (at(t, a) + span(t, a)), at(t, a) - line_end(t, a)) >= span(t, a);
		if (far || t->fresh || t->resize) item_polish(&f->it);
		else lay(t);
	}
	obj_unref(o);
}
static void tv_polish(Item* it) { lay((Table*) it); }

// ---- Model ----------------------------------------------------------------------------------------------------------
static void refill(Table* t, int from, int to) { // data of the rows [from, to)
	Cells l = cells_all(t);
	QObj* o = obj_ref(O(t));
	for (int i = 0; i < l.n && obj_alive(o); i++) {
		Cell* k = l.d[i];
		if (!cell_lives(t, k) || k->r < from || k->r >= to || !obj_alive(k->o)) continue;
		vars_fill(t, k->vars, k->r, k->c);
		if (obj_alive(o) && cell_lives(t, k) && obj_alive(k->o)) state_fill(t, k);
	}
	vec_free(&l);
	obj_unref(o);
}
static void shift(Table* t, int at_row, int n) { // n rows came (or went, negative) at at_row
	Cells l = cells_all(t);
	if (t->busy) t->dirty = true;
	memset(t->tab, 0, sizeof t->tab);
	int a = SV(t)[TV_HEAD].i == 1 ? 0 : 1; // a horizontal header shows a list as columns
	for (int i = 0; i < l.n; i++) {
		Cell* k = l.d[i];
		int* p = a ? &k->r : &k->c;
		bool gone = n < 0 && *p >= at_row && *p < at_row - n;
		if (!gone && *p >= at_row) *p += n;
		if (gone) *p = -1 - *p; // no line asks for it any more
		Cell** b = bucket(t, k->r, k->c);
		k->next = *b, *b = k;
	}
	vec_free(&l);
	for (int k = t->ln[a].n - 1; k >= 0; k--) { // the first line that stays keeps its place
		Line* x = &t->ln[a].d[k];
		if (n < 0 && x->i >= at_row && x->i < at_row - n) vec_del(&t->ln[a], k);
	}
	if (t->ln[a].n) {
		Line* x = &t->ln[a].d[0];
		if (n > 0 && x->i >= at_row && x->pos <= SV(t)[FL_OX + a].d + .01) x->pos = 0, x->i = 0; // new rows show up at the top
		else if (x->i >= at_row) x->i += n;
		if (!x->i) x->pos = 0;
		x->size = 0;
		t->ln[a].n = 1;
	}
	refresh(t);
	t->n[a] = MAX(t->n[a] + n, 0);
	refill(t, 0, INT32_MAX);
}
static void w_ins(void* ud, int i, int n) { shift(ud, i, n); }
static void w_del(void* ud, int i, int n) { shift(ud, i, -n); }
static void again(Table* t) {
	t->fresh = true;
	item_polish(&t->f.it);
}
static void w_mov(void* ud, int from, int to) {
	Table* t = ud;
	if (t->busy) t->dirty = true;
	refresh(t);
	refill(t, MIN(from, to), MAX(from, to) + 1);
}
static void w_reset(void* ud) {
	Table* t = ud;
	if (t->busy) t->dirty = true;
	QObj* g = grid_of(t);
	if (is_tree(t)) {
		if (g && !((Grid*) g)->edit) {
			for (int i = 0; i < t->open.n; i++) JS_FreeValue(js, t->open.d[i]);
			t->open.n = 0;
		}
		flatten(t);
		if (g && ((Grid*) g)->edit) return;
	}
	again(t);
}
static void w_chg(void* ud, int i, int n) {
	refill(ud, SV((Table*) ud)[TV_HEAD].i == 1 ? 0 : i, SV((Table*) ud)[TV_HEAD].i == 1 ? 1 : i + n);
}
static void set_model(QObj* o, int slot) {
	Table* t = (Table*) o;
	JSValue v = val_to_js(&o->v[TV_MODEL]);
	if (rows_set(&t->rows, v)) w_reset(t);
	JS_FreeValue(js, v);
}
static void set_delegate(QObj* o, int slot) { again((Table*) o); }
static void set_layout(QObj* o, int slot) { refresh((Table*) o); }

// ---- Trees ----------------------------------------------------------------------------------------------------------
static int open_at(const Table* t, JSValueConst row) {
	for (int i = 0; i < t->open.n; i++)
		if (JS_VALUE_GET_PTR(t->open.d[i]) == JS_VALUE_GET_PTR(row)) return i;
	return -1;
}
static void set_open(Table* t, JSValueConst row, bool on) {
	int i = open_at(t, row);
	if (on && i < 0) vec_push(&t->open, JS_DupValue(js, row));
	else if (!on && i >= 0) {
		JS_FreeValue(js, t->open.d[i]);
		vec_del(&t->open, i);
	}
}
static void add_nodes(Table* t, Nodes* out, QObj* g, JSValueConst list, JSValueConst parent, int depth) { // list undefined: the model's own rows
	const RowModel* m = (RowModel*) g;
	int n = JS_IsUndefined(list) ? m->rows.n : js_len(list);
	for (int i = 0; i < n && depth < 256; i++) {
		JSValue row = JS_IsUndefined(list) ? JS_DupValue(js, m->rows.d[i]) : js_at(list, i), kids = kids_of(row);
		Node x = {row, tree_index(g, i, 0, JS_DupValue(js, parent)), depth, !JS_IsUndefined(kids), false};
		x.open = x.kids && open_at(t, row) >= 0;
		vec_push(out, x);
		if (x.open) add_nodes(t, out, g, kids, x.index, depth + 1);
		JS_FreeValue(js, kids);
	}
}
static void nodes_free(Nodes* l) {
	for (int i = 0; i < l->n; i++) JS_FreeValue(js, l->d[i].row), JS_FreeValue(js, l->d[i].index);
	vec_free(l);
	*l = (Nodes) {0};
}
static void flatten(Table* t) { // what stays the same keeps its delegates
	Nodes old = t->flat, now = {0};
	QObj* g = grid_of(t);
	JSValue none = no_index();
	if (g && obj_isa(g, &t_treemodel)) add_nodes(t, &now, g, JS_UNDEFINED, none, 0);
	JS_FreeValue(js, none);
	int head = 0, tail = 0, n = MIN(old.n, now.n);
#define SAME(i, j) (JS_VALUE_GET_PTR(old.d[i].row) == JS_VALUE_GET_PTR(now.d[j].row))
	while (head < n && SAME(head, head)) head++;
	while (tail < n - head && SAME(old.n - 1 - tail, now.n - 1 - tail)) tail++;
#undef SAME
	t->flat = now;
	QObj* o = obj_ref(O(t));
	if (old.n - head - tail) shift(t, head, -(old.n - head - tail));
	if (obj_alive(o) && now.n - head - tail) shift(t, head, now.n - head - tail);
	if (obj_alive(o)) refill(t, 0, INT32_MAX);
	nodes_free(&old);
	obj_unref(o);
}
static void open_below(Table* t, JSValueConst row, int levels, bool on) { // levels < 0: all of them
	JSValue k = kids_of(row);
	if (!JS_IsUndefined(k) && levels) {
		set_open(t, row, on);
		for (int i = 0, n = js_len(k); i < n; i++) {
			JSValue e = js_at(k, i);
			open_below(t, e, levels - 1, on);
			JS_FreeValue(js, e);
		}
	} else if (!on) set_open(t, row, false);
	JS_FreeValue(js, k);
}
static void tell_open(QObj* o, int sig, int row, JSValue second) {
	JSValue a[2] = {JS_NewInt32(js, row), second};
	emit(o, sig, 2, (JSValueConst*) a);
}
static bool tree_row(Table* t, int r) { return r >= 0 && r < t->flat.n; }
static JSValue change_open(QObj* o, int r, int depth, bool on, bool deep) {
	Table* t = (Table*) o;
	if (r >= 0 && !tree_row(t, r)) return JS_UNDEFINED;
	if (!deep && t->flat.d[r].open == on) return JS_UNDEFINED;
	obj_ref(o);
	QObj* g = grid_of(t);
	if (!deep) set_open(t, t->flat.d[r].row, on && t->flat.d[r].kids);
	else if (r >= 0) open_below(t, t->flat.d[r].row, depth, on);
	else
		for (int i = 0; g && i < ((RowModel*) g)->rows.n; i++) open_below(t, ((RowModel*) g)->rows.d[i], depth, on);
	flatten(t);
	if (obj_alive(o)) tell_open(o, on ? s_expanded : s_collapsed, r, on ? JS_NewInt32(js, depth) : JS_NewBool(js, deep));
	obj_unref(o);
	return JS_UNDEFINED;
}
static JSValue m_expand(QObj* o, int argc, JSValueConst* argv) { return change_open(o, MAX(js_int(ARG(0)), 0), 1, true, false); }
static JSValue m_collapse(QObj* o, int argc, JSValueConst* argv) { return change_open(o, MAX(js_int(ARG(0)), 0), 0, false, false); }
static JSValue m_expand_all(QObj* o, int argc, JSValueConst* argv) { return change_open(o, argc ? js_int(argv[0]) : -1, argc > 1 ? js_int(argv[1]) : -1, true, true); }
static JSValue m_collapse_all(QObj* o, int argc, JSValueConst* argv) { return change_open(o, argc ? js_int(argv[0]) : -1, -1, false, true); }
static bool row_open(QObj* o, int r) { return tree_row((Table*) o, r) && ((Table*) o)->flat.d[r].open; }
static JSValue m_toggle(QObj* o, int argc, JSValueConst* argv) { return row_open(o, js_int(ARG(0))) ? m_collapse(o, argc, argv) : m_expand(o, argc, argv); }
static JSValue m_is_open(QObj* o, int argc, JSValueConst* argv) { return JS_NewBool(js, row_open(o, js_int(ARG(0)))); }
static JSValue m_depth(QObj* o, int argc, JSValueConst* argv) { return JS_NewInt32(js, tree_row((Table*) o, js_int(ARG(0))) ? ((Table*) o)->flat.d[js_int(ARG(0))].depth : -1); }
static int path_of(JSValueConst idx, int* path, int max) { // rows from the index up to the top
	int n = 0;
	JSValue i = JS_DupValue(js, idx);
	for (int r; n < max && (r = index_row(i)) >= 0; n++) {
		path[n] = r;
		JSValue up = js_prop(i, "parent");
		JS_FreeValue(js, i);
		i = up;
	}
	JS_FreeValue(js, i);
	return n;
}
static int flat_row(Table* t, JSValueConst idx) {
	int path[256], n = path_of(idx, path, 256), r = -1;
	for (int d = 0; d < n; d++) { // the path[n - 1 - d]-th child at depth d
		int left = path[n - 1 - d];
		for (r++; r < t->flat.n && t->flat.d[r].depth >= d; r++)
			if (t->flat.d[r].depth == d && !left--) break;
		if (r >= t->flat.n || t->flat.d[r].depth != d) return -1;
	}
	return n ? r : -1;
}
static JSValue m_expand_to(QObj* o, int argc, JSValueConst* argv) {
	Table* t = (Table*) o;
	JSValue up = js_prop(ARG(0), "parent");
	int path[256], n = path_of(up, path, 256);
	const RowModel* g = (RowModel*) grid_of(t);
	JSValue row = JS_UNDEFINED, list = JS_UNDEFINED;
	for (int k = n - 1; g && k >= 0; k--) {
		JS_FreeValue(js, row);
		row = k == n - 1 ? (path[k] < g->rows.n ? JS_DupValue(js, g->rows.d[path[k]]) : JS_UNDEFINED) : JS_IsUndefined(list) ? JS_UNDEFINED : js_at(list, path[k]);
		JS_FreeValue(js, list);
		list = JS_IsObject(row) ? kids_of(row) : JS_UNDEFINED;
		if (!JS_IsUndefined(list)) set_open(t, row, true);
	}
	JS_FreeValue(js, row), JS_FreeValue(js, list), JS_FreeValue(js, up);
	flatten(t);
	return JS_UNDEFINED;
}

// ---- Methods --------------------------------------------------------------------------------------------------------
static bool cell_arg(int argc, JSValueConst* argv, int* r, int* c, int* used) { // (point(column, row)) or, for the older forms, (row, column)
	bool pt = JS_IsObject(ARG(0));
	*c = pt ? (int) js_prop_num(argv[0], "x", -1) : js_int(ARG(1));
	*r = pt ? (int) js_prop_num(argv[0], "y", -1) : js_int(ARG(0));
	*used = pt ? 1 : 2;
	return *r >= 0 && *c >= 0;
}
static JSValue m_force(QObj* o, int argc, JSValueConst* argv) {
	((Table*) o)->resize = true;
	lay((Table*) o);
	return JS_UNDEFINED;
}
static JSValue item_js(Item* it) { return it ? obj_js(&it->o) : JS_NULL; }
static JSValue m_item_cell(QObj* o, int argc, JSValueConst* argv) {
	int r, c, n;
	return cell_arg(argc, argv, &r, &c, &n) ? item_js(cell_item(cell_at((Table*) o, r, c))) : JS_NULL;
}
static int row_of_index(Table* t, JSValueConst i) { return is_tree(t) ? flat_row(t, i) : index_row(i); }
static JSValue m_item_index(QObj* o, int argc, JSValueConst* argv) { return item_js(cell_item(cell_at((Table*) o, row_of_index((Table*) o, ARG(0)), index_col(ARG(0))))); }
static JSValue m_row_index(QObj* o, int argc, JSValueConst* argv) { return JS_NewInt32(js, row_of_index((Table*) o, ARG(0))); }
static JSValue m_col_index(QObj* o, int argc, JSValueConst* argv) { return JS_NewInt32(js, index_col(ARG(0))); }
static JSValue m_cell_index(QObj* o, int argc, JSValueConst* argv) { return js_make_point(index_col(ARG(0)), row_of_index((Table*) o, ARG(0))); }
static JSValue m_index(QObj* o, int argc, JSValueConst* argv) {
	Table* t = (Table*) o;
	int r, c, n;
	bool ok = cell_arg(argc, argv, &r, &c, &n);
	for (int a = 0; a < 2; a++) t->n[a] = MAX(count_of(t, a), 0);
	return ok ? cell_index(t, r, c) : no_index();
}
static JSValue m_cell_pos(QObj* o, int argc, JSValueConst* argv) {
	Table* t = (Table*) o;
	bool pt = JS_IsObject(ARG(0)), sp = JS_ToBool(js, ARG(pt ? 1 : 2)) > 0;
	double p[2] = {pt ? js_prop_num(argv[0], "x", 0) : js_num(ARG(0)), pt ? js_prop_num(argv[0], "y", 0) : js_num(ARG(1))};
	int hit[2] = {-1, -1};
	for (int a = 0; a < 2; a++)
		for (int k = 0; k < t->ln[a].n; k++) {
			Line l = t->ln[a].d[k];
			double around = sp ? gap(t, a) / 2 : 0;
			if (p[a] >= l.pos - around && p[a] < l.pos + l.size + around) hit[a] = l.i;
		}
	return hit[0] < 0 || hit[1] < 0 ? js_make_point(-1, -1) : js_make_point(hit[0], hit[1]);
}
static void aim(Table* t, int a, int i, int mode, double off) {
	if (i < 0 || (t->n[a] && i >= t->n[a])) return;
	t->goal[a].on = true, t->goal[a].i = i, t->goal[a].mode = mode, t->goal[a].off = off;
	if ((mode & (4096 | 8192)) && t->ln[a].n && (i < t->ln[a].d[0].i || i > t->ln[a].d[t->ln[a].n - 1].i)) { // from the side it comes from
		bool before = i < t->ln[a].d[0].i;
		t->goal[a].mode = before ? (a ? 32 : 1) : (a ? 64 : 2);
		if (before) t->goal[a].off = -off;
	}
	item_polish(&t->f.it);
}
static JSValue m_pos_cell(QObj* o, int argc, JSValueConst* argv) {
	int r, c, n;
	if (!cell_arg(argc, argv, &r, &c, &n)) return JS_UNDEFINED;
	int mode = js_int(ARG(n));
	double x = js_prop_num(ARG(n + 1), "x", 0), y = js_prop_num(ARG(n + 1), "y", 0);
	aim((Table*) o, 0, c, mode, x);
	aim((Table*) o, 1, r, mode, y);
	return JS_UNDEFINED;
}
static double off_arg(int argc, JSValueConst* argv) { return argc > 2 && JS_IsNumber(argv[2]) ? js_num(argv[2]) : 0; }
static JSValue m_pos_row(QObj* o, int argc, JSValueConst* argv) { return aim((Table*) o, 1, js_int(ARG(0)), js_int(ARG(1)), off_arg(argc, argv)), JS_UNDEFINED; }
static JSValue m_pos_col(QObj* o, int argc, JSValueConst* argv) { return aim((Table*) o, 0, js_int(ARG(0)), js_int(ARG(1)), off_arg(argc, argv)), JS_UNDEFINED; }
static JSValue m_pos_index(QObj* o, int argc, JSValueConst* argv) {
	double x = js_prop_num(ARG(2), "x", 0), y = js_prop_num(ARG(2), "y", 0);
	aim((Table*) o, 0, index_col(ARG(0)), js_int(ARG(1)), x);
	aim((Table*) o, 1, row_of_index((Table*) o, ARG(0)), js_int(ARG(1)), y);
	return JS_UNDEFINED;
}
static JSValue line_js(const Line* l) { return JS_NewFloat64(js, l ? l->size : -1); }
static JSValue m_has_row(QObj* o, int argc, JSValueConst* argv) { return JS_NewBool(js, loaded(o, 1, js_int(ARG(0))) != NULL); }
static JSValue m_has_col(QObj* o, int argc, JSValueConst* argv) { return JS_NewBool(js, loaded(o, 0, js_int(ARG(0))) != NULL); }
static JSValue m_row_h(QObj* o, int argc, JSValueConst* argv) { return line_js(loaded(o, 1, js_int(ARG(0)))); }
static JSValue m_col_w(QObj* o, int argc, JSValueConst* argv) { return line_js(loaded(o, 0, js_int(ARG(0)))); }
static JSValue implicit_js(QObj* o, int a, JSValueConst i) { return JS_NewFloat64(js, loaded(o, a, js_int(i)) ? measure((Table*) o, a, js_int(i)) : -1); }
static JSValue m_row_ih(QObj* o, int argc, JSValueConst* argv) { return implicit_js(o, 1, ARG(0)); }
static JSValue m_col_iw(QObj* o, int argc, JSValueConst* argv) { return implicit_js(o, 0, ARG(0)); }
static JSValue explicit_js(QObj* o, int a, JSValueConst i) {
	Table* t = (Table*) o;
	int k = known(t, a, js_int(i));
	return JS_NewFloat64(js, k < 0 ? -1 : t->ex[a].d[k].v);
}
static JSValue m_row_eh(QObj* o, int argc, JSValueConst* argv) { return explicit_js(o, 1, ARG(0)); }
static JSValue m_col_ew(QObj* o, int argc, JSValueConst* argv) { return explicit_js(o, 0, ARG(0)); }
static JSValue set_line(QObj* o, int a, int argc, JSValueConst* argv) {
	Table* t = (Table*) o;
	int i = js_int(ARG(0)), k = known(t, a, i);
	double v = js_num(ARG(1));
	if (i < 0) return JS_UNDEFINED;
	if (!(v >= 0)) {
		if (k >= 0) vec_del(&t->ex[a], k);
	} else if (k >= 0) t->ex[a].d[k].v = v;
	else {
		typeof(*t->ex[a].d) e = {i, v};
		vec_push(&t->ex[a], e);
	}
	refresh(t);
	return JS_UNDEFINED;
}
static JSValue m_set_row(QObj* o, int argc, JSValueConst* argv) { return set_line(o, 1, argc, argv); }
static JSValue m_set_col(QObj* o, int argc, JSValueConst* argv) { return set_line(o, 0, argc, argv); }
static JSValue m_clear_rows(QObj* o, int argc, JSValueConst* argv) { return ((Table*) o)->ex[1].n = 0, refresh((Table*) o), JS_UNDEFINED; }
static JSValue m_clear_cols(QObj* o, int argc, JSValueConst* argv) { return ((Table*) o)->ex[0].n = 0, refresh((Table*) o), JS_UNDEFINED; }

// ---- Selection, keys and pointer ------------------------------------------------------------------------------------
static void on_current(void* ud, QObj* s, int argc, JSValueConst* argv) {
	Table* t = ud;
	QObj* o = obj_ref(O(t));
	JSValue i = obj_alive(t->sel) ? obj_get(t->sel, "currentIndex") : JS_UNDEFINED;
	int r = row_of_index(t, i), c = r < 0 ? -1 : index_col(i);
	JS_FreeValue(js, i);
	set_int(o, TV_CURROW, r);
	if (obj_alive(o)) set_int(o, TV_CURCOL, c);
	Cells l = cells_all(t);
	for (int k = 0; k < l.n && obj_alive(o); k++)
		if (cell_lives(t, l.d[k]) && obj_alive(l.d[k]->o)) state_fill(t, l.d[k]);
	vec_free(&l);
	obj_unref(o);
}
static void sel_drop(Table* t) {
	if (!t->sel) return;
	obj_disconnect(t->sel, -1, on_current, t);
	obj_unref(t->sel);
	t->sel = NULL;
}
static void set_selection(QObj* o, int slot) {
	Table* t = (Table*) o;
	sel_drop(t);
	QObj* s = slot_obj(o, TV_SELMODEL);
	if (s) {
		t->sel = obj_ref(s);
		static const char* const on[] = {"currentIndexChanged", "currentChanged", "selectionChanged"};
		for (int i = 0; i < LEN(on); i++) {
			int k = sig_find(s, on[i]);
			if (k >= 0) obj_connect(s, k, on_current, t);
		}
	}
	if (t->ready) on_current(t, s, 0, NULL);
}
static void make_current(Table* t, int r, int c, bool clear) {
	QObj* s = t->sel;
	if (!obj_alive(s)) return;
	QObj* o = obj_ref(O(t));
	obj_ref(s);
	JSValue a[2] = {cell_index(t, r, c), JS_NewInt32(js, 0)}, self = obj_js(s), f = obj_get(s, "setCurrentIndex"), g = clear ? obj_get(s, "clearSelection") : JS_UNDEFINED;
	if (JS_IsFunction(js, g)) JS_FreeValue(js, js_callv(g, self, 0, NULL));
	if (JS_IsFunction(js, f) && obj_alive(s)) JS_FreeValue(js, js_callv(f, self, 2, (JSValueConst*) a));
	JS_FreeValue(js, a[0]), JS_FreeValue(js, self), JS_FreeValue(js, f), JS_FreeValue(js, g);
	if (obj_alive(o)) aim(t, 0, c, 8192, 0), aim(t, 1, r, 8192, 0);
	obj_unref(s);
	obj_unref(o);
}
static bool tv_key(Item* it, KeyEvent* e) {
	Table* t = (Table*) it;
	enum { ESC = 0x01000000, HOME = 0x01000010, END, LEFT, UP, RIGHT, DOWN, PGUP, PGDOWN };
	if (!e->down || !SV(t)[TV_KEYNAV].b || !obj_alive(t->sel) || !t->n[0] || !t->n[1]) return false;
	int r = SV(t)[TV_CURROW].i, c = SV(t)[TV_CURCOL].i, page = MAX(t->ln[1].n - 1, 1);
	if (e->key < HOME || e->key > PGDOWN) return false;
	if (is_tree(t) && tree_row(t, r) && (e->key == LEFT || e->key == RIGHT)) {
		bool on = e->key == RIGHT;
		if (t->flat.d[r].kids && t->flat.d[r].open != on) {
			change_open(&it->o, r, on, on, false);
			return true;
		}
	}
	if (r < 0 || c < 0) r = MAX(SV(t)[TV_TOP].i, 0), c = MAX(SV(t)[TV_LEFT].i, 0);
	else if (e->key == LEFT) c = visible_near(t, 0, c - 1, -1);
	else if (e->key == RIGHT) c = visible_near(t, 0, c + 1, 1);
	else if (e->key == UP) r = visible_near(t, 1, r - 1, -1);
	else if (e->key == DOWN) r = visible_near(t, 1, r + 1, 1);
	else if (e->key == PGUP) r = MAX(r - page, 0);
	else if (e->key == PGDOWN) r = MIN(r + page, t->n[1] - 1);
	else if (e->key == HOME) c = 0;
	else c = t->n[0] - 1;
	if (r < 0 || c < 0) return false;
	make_current(t, r, c, false);
	return true;
}
static bool tv_press(Item* it, PtrEvent* e) {
	Table* t = (Table*) it;
	t->px = e->x, t->py = e->y;
	return flick_vt.press(it, e) || (e->button == 1 && SV(t)[TV_PTRNAV].b && obj_alive(t->sel));
}
static void tv_release(Item* it, PtrEvent* e) {
	Table* t = (Table*) it;
	bool tap = !SV(t)[FL_DRAGGING].b && hypot(e->x - t->px, e->y - t->py) < 10;
	QObj* o = obj_ref(&it->o);
	flick_vt.release(it, e);
	if (obj_alive(o) && tap && SV(t)[TV_PTRNAV].b && obj_alive(t->sel)) {
		int hit[2] = {-1, -1};
		double p[2] = {e->x + at(t, 0), e->y + at(t, 1)};
		for (int a = 0; a < 2; a++)
			for (int k = 0; k < t->ln[a].n; k++)
				if (p[a] >= t->ln[a].d[k].pos && p[a] < t->ln[a].d[k].pos + t->ln[a].d[k].size) hit[a] = t->ln[a].d[k].i;
		if (hit[0] >= 0 && hit[1] >= 0) make_current(t, hit[1], hit[0], !(e->mods & 0x04000000));
	}
	obj_unref(o);
}

// ---- Types ----------------------------------------------------------------------------------------------------------
static void sync_drop(Table* t) {
	if (!t->sync) return;
	Table* m = t->sync;
	for (int i = m->slaves.n - 1; i >= 0; i--)
		if (m->slaves.d[i] == t) vec_del(&m->slaves, i);
	t->sync = NULL;
}
static void set_sync(QObj* o, int slot) {
	Table* t = (Table*) o;
	sync_drop(t);
	QObj* s = slot_obj(o, TV_SYNC);
	for (Table* m = s && is_table(s) ? (Table*) s : NULL; m; m = m->sync)
		if (m == t) return warn("TableView: syncView leads back to the view itself");
	if (!s || !is_table(s)) return refresh(t);
	t->sync = (Table*) s;
	vec_push(&t->sync->slaves, t);
	if (t->ready) again(t);
}
static ItemVt vt;
static void tv_init(QObj* o) {
	Table* t = (Table*) o;
	t->f.it.vt = &vt;
	t->f.moved = tv_moved;
	t->f.extent = tv_extent;
	t->cs[0] = t->cs[1] = t->tail[0] = t->tail[1] = -1;
	t->fresh = true;
	o->v[IT_TABFOCUS].b = true;
	rows_init(&t->rows, &(ModelWatch) {.inserted = w_ins, .removed = w_del, .moved = w_mov, .reset = w_reset, .changed = w_chg, .ud = t});
}
static void tv_complete(QObj* o) {
	Table* t = (Table*) o;
	t->ready = true;
	if (is_tree(t)) flatten(t);
	if (t->sel) on_current(t, t->sel, 0, NULL);
	again(t);
}
static void tv_destroy(QObj* o) {
	Table* t = (Table*) o;
	t->ready = false;
	rows_clear(&t->rows);
	sel_drop(t);
	sync_drop(t);
	for (int i = 0; i < t->slaves.n; i++) t->slaves.d[i]->sync = NULL;
	vec_free(&t->slaves);
	for (int b = 0; b < BUCKETS; b++)
		while (t->tab[b]) { // the delegates belong to the view and go with it
			Cell* k = t->tab[b];
			t->tab[b] = k->next;
			if (k->vars->type == &t_cellvars) ((CellVars*) k->vars)->t = NULL;
			if (k->o) obj_unref(k->o);
			obj_unref(k->vars), obj_unref(k->st);
			free(k);
		}
	for (int a = 0; a < 2; a++) {
		vec_free(&t->ln[a]);
		vec_free(&t->ex[a]);
	}
	nodes_free(&t->flat);
	for (int i = 0; i < t->open.n; i++) JS_FreeValue(js, t->open.d[i]);
	vec_free(&t->open);
}
static void view_of(QObj* o, int slot) { // TableView.view on a delegate
	Item* it = as_item(o->parent);
	Item* up = it && it->par ? it->par->par : NULL;
	slot_store(o, slot, v_obj(up && is_table(&up->o) ? &up->o : NULL));
}
static const PropDef att_props[] = {{0, "view", T_OBJ, PF_RO, .refresh = view_of}};
static const SigDef att_sigs[] = {{"pooled", NULL}, {"reused", NULL}, {"commit", NULL}};
static TypeDef t_att = {.name = "TableViewAttached", .size = sizeof(QObj), .nslots = 1, PROPS(att_props), SIGS(att_sigs), .fl = TF_ATTACHED_ONLY};
#define RI(s, n) {s, n, T_INT, PF_RO, .def = -1}
#define FB(s, n, d) {s, n, T_BOOL, .def = d}
static const PropDef tv_props[] = {{TV_MODEL, "model", T_VAR, .changed = set_model}, {TV_DELEGATE, "delegate", T_OBJ, PF_COMP, .changed = set_delegate}, {TV_ROWSP, "rowSpacing", T_REAL, .changed = set_layout}, {TV_COLSP, "columnSpacing", T_REAL, .changed = set_layout}, {TV_ROWS, "rows", T_INT, PF_RO}, {TV_COLS, "columns", T_INT, PF_RO},
    RI(TV_LEFT, "leftColumn"), RI(TV_RIGHT, "rightColumn"), RI(TV_TOP, "topRow"), RI(TV_BOTTOM, "bottomRow"), {TV_COLW, "columnWidthProvider", T_VAR, .changed = set_layout}, {TV_ROWH, "rowHeightProvider", T_VAR, .changed = set_layout},
    FB(TV_REUSE, "reuseItems", 1), FB(TV_ANIMATE, "animate", 1), FB(TV_ALTERNATE, "alternatingRows", 1), FB(TV_KEYNAV, "keyNavigationEnabled", 1), FB(TV_PTRNAV, "pointerNavigationEnabled", 1), FB(TV_RESCOL, "resizableColumns", 0), FB(TV_RESROW, "resizableRows", 0),
    {TV_SYNC, "syncView", T_OBJ, .changed = set_sync}, {TV_SYNCDIR, "syncDirection", T_INT, .def = 3, .changed = set_layout}, {TV_SELMODEL, "selectionModel", T_OBJ, .changed = set_selection}, {TV_SELBEH, "selectionBehavior", T_INT, .def = 1}, {TV_SELMODE, "selectionMode", T_INT, .def = 2}, {TV_EDITTRIG, "editTriggers", T_INT, .def = 10},
    RI(TV_CURROW, "currentRow"), RI(TV_CURCOL, "currentColumn"), {TV_HEAD, "__header", T_INT, .changed = set_layout}};
static const SigDef tv_sigs[] = {{"layoutChanged", NULL}};
static const MethodDef tv_methods[] = {{"forceLayout", m_force, 0}, {"itemAtCell", m_item_cell, 2}, {"itemAtIndex", m_item_index, 1}, {"cellAtPosition", m_cell_pos, 3}, {"cellAtPos", m_cell_pos, 3}, {"cellAtIndex", m_cell_index, 1}, {"rowAtIndex", m_row_index, 1}, {"columnAtIndex", m_col_index, 1}, {"index", m_index, 2}, {"modelIndex", m_index, 2},
    {"positionViewAtCell", m_pos_cell, 4}, {"positionViewAtRow", m_pos_row, 3}, {"positionViewAtColumn", m_pos_col, 3}, {"positionViewAtIndex", m_pos_index, 3}, {"isRowLoaded", m_has_row, 1}, {"isColumnLoaded", m_has_col, 1}, {"rowHeight", m_row_h, 1}, {"columnWidth", m_col_w, 1},
    {"implicitRowHeight", m_row_ih, 1}, {"implicitColumnWidth", m_col_iw, 1}, {"explicitRowHeight", m_row_eh, 1}, {"explicitColumnWidth", m_col_ew, 1}, {"setRowHeight", m_set_row, 2}, {"setColumnWidth", m_set_col, 2}, {"clearRowHeights", m_clear_rows, 0}, {"clearColumnWidths", m_clear_cols, 0}};
static const EnumDef tv_enums[] = {{"AlignLeft", 1}, {"AlignRight", 2}, {"AlignHCenter", 4}, {"AlignTop", 32}, {"AlignBottom", 64}, {"AlignVCenter", 128}, {"AlignCenter", 132}, {"Visible", 4096}, {"Contain", 8192}, {"SelectionDisabled", 0}, {"SelectCells", 1}, {"SelectRows", 2}, {"SelectColumns", 3},
    {"SingleSelection", 0}, {"ContiguousSelection", 1}, {"ExtendedSelection", 2}, {"NoEditTriggers", 0}, {"SingleTapped", 1}, {"DoubleTapped", 2}, {"SelectedTapped", 4}, {"EditKeyPressed", 8}, {"AnyKeyPressed", 16}};
static TypeDef t_tableview = {.name = "TableView", .module = "QtQuick", .super = &t_flickable, .size = sizeof(Table), .nslots = TV_NSLOTS, PROPS(tv_props), SIGS(tv_sigs), METHODS(tv_methods), ENUMS(tv_enums), .init = tv_init, .complete = tv_complete, .destroy = tv_destroy, .attached = &t_att};
static const SigDef tr_sigs[] = {{"expanded", "row,depth"}, {"collapsed", "row,recursively"}};
static const MethodDef tr_methods[] = {{"expand", m_expand, 1}, {"collapse", m_collapse, 1}, {"toggleExpanded", m_toggle, 1}, {"isExpanded", m_is_open, 1}, {"expandRecursively", m_expand_all, 2}, {"collapseRecursively", m_collapse_all, 1}, {"expandToIndex", m_expand_to, 1}, {"depth", m_depth, 1}};
static TypeDef t_treeview = {.name = "TreeView", .module = "QtQuick", .super = &t_tableview, .size = sizeof(Table), .nslots = TV_NSLOTS, SIGS(tr_sigs), METHODS(tr_methods), .attached = &t_att};
void reg_tableview(void);
void reg_tableview(void) {
	reg_tablemodel();
	vt = flick_vt;
	vt.polish = tv_polish, vt.key = tv_key, vt.press = tv_press, vt.release = tv_release;
	type_register(&t_cellvars), type_register(&t_cellstate), type_register(&t_tableview), type_register(&t_treeview);
	QObj f = {.shape = t_treeview.shape};
	s_layout = sig_find(&f, "layoutChanged"), s_expanded = sig_find(&f, "expanded"), s_collapsed = sig_find(&f, "collapsed");
}
