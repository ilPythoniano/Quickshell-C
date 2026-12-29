// models_extra: what QtQml.Models has beyond the models themselves: DelegateChooser and DelegateChoice (also of Qt.labs.qmlmodels), model indexes, ItemSelectionModel and SortFilterProxyModel.
#include "objmodel.h"
#include "modules.h"
#include <ctype.h>
#include <locale.h>
#include <math.h>
#include <wchar.h>
#include <wctype.h>

// ---- DelegateChooser --------------------------------------------------------------------------
enum { CH_VALUE, CH_ROW, CH_INDEX, CH_COLUMN, CH_DELEGATE, CH_NSLOTS };
static void ch_row(QObj* o, int slot) { // two names of one number
	int other = slot == CH_ROW ? CH_INDEX : CH_ROW;
	set_int(o, other, o->v[slot].i);
}
static const PropDef choice_props[] = {{CH_VALUE, "roleValue", T_VAR}, {CH_ROW, "row", T_INT, .def = -1, .changed = ch_row}, {CH_INDEX, "index", T_INT, .def = -1, .changed = ch_row}, {CH_COLUMN, "column", T_INT, .def = -1}, {CH_DELEGATE, "delegate", T_OBJ, PF_COMP}};
#define CHOICE(m) {.name = "DelegateChoice", .module = m, .size = sizeof(QObj), .nslots = CH_NSLOTS, PROPS(choice_props), .default_prop = "delegate"}
static TypeDef t_choice[] = {CHOICE("QtQml"), CHOICE("Qt.labs.qmlmodels")};

enum { CS_ROLE = COMPONENT_NSLOTS, CS_CHOICES, CS_NSLOTS };
static const PropDef chooser_props[] = {{CS_ROLE, "role", T_STR}, {CS_CHOICES, "choices", T_LIST}};
#define CHOOSER(m) {.name = "DelegateChooser", .module = m, .super = &t_component, .size = sizeof(Component), .nslots = CS_NSLOTS, PROPS(chooser_props), .default_prop = "choices"}
static TypeDef t_chooser[] = {CHOOSER("QtQml"), CHOOSER("Qt.labs.qmlmodels")};
static bool is_chooser(const QObj* o) { return o->type == &t_chooser[0] || o->type == &t_chooser[1]; }
static bool is_choice(const QObj* o) { return o->type == &t_choice[0] || o->type == &t_choice[1]; }

static JSValue member(JSValueConst d, const char* name) { // of a row that is an object of either kind
	QObj* o = js_obj(d);
	return o ? slot_find(o, name) >= 0 ? obj_get(o, name) : JS_UNDEFINED : JS_IsObject(d) ? js_prop(d, name) : JS_UNDEFINED;
}
static JSValue vars_role(QObj* vars, const char* role) {
	static const char* const own[] = {"index", "row", "column", "model"};
	int data = slot_find(vars, "modelData"), s = *role ? slot_find(vars, role) : -1;
	for (int i = 0; i < LEN(own); i++)
		if (!strcmp(role, own[i])) s = -1;
	JSValue d = val_to_js(&vars->v[data]);
	JSValue v = s >= 0 ? val_to_js(&vars->v[s]) : member(d, role);
	if (!JS_IsUndefined(v)) {
		JS_FreeValue(js, d);
		return v;
	}
	return d;
}
static char* variant_text(JSValueConst v) { // QVariant::toString: lists and other composites have none
	uint32_t c;
	return JS_IsNull(v) || JS_IsUndefined(v) || (JS_IsObject(v) && !JS_IsDate(v) && !js_to_color(v, &c)) ? xstrdup("") : js_cstr(v);
}
static bool variant_int(JSValueConst v, const char* text, double* out) {
	if (JS_IsBool(v)) return *out = JS_ToBool(js, v), true;
	if (JS_IsNumber(v)) return *out = round(js_num(v)), true;
	char* end;
	if (!JS_IsString(v)) return false;
	*out = (double) strtoll(text, &end, 10);
	return end != text && !end[strspn(end, " \t\r\n")];
}
static bool like(JSValueConst a, JSValueConst b) { // `b` is the pattern: roleValue: 1 accepts "1", true and 1.4
	if (JS_IsStrictEqual(js, a, b)) return true;
	if (js_obj(a) || js_obj(b)) return false;
	char *s = variant_text(a), *t = variant_text(b), *end = s;
	double x, y;
	bool r = !strcmp(s, t) || (variant_int(a, s, &x) && variant_int(b, t, &y) && x == y) || (JS_IsNumber(b) && js_num(b) == 0 && !strcmp(s, "false"));
	if (!r && JS_IsNumber(a) != JS_IsNumber(b) && JS_IsString(a) != JS_IsString(b)) {
		double d = js_num(JS_IsNumber(a) ? a : b);
		r = d != round(d) && strtod(JS_IsString(a) ? s : t, &end) == d && !*end;
	}
	free(s);
	free(t);
	return r;
}
static QObj* choose(QObj* c, QObj* vars) {
	for (int depth = 0; c && obj_alive(c) && is_chooser(c); depth++) {
		if (depth == 32) return warn("DelegateChooser: choices refer to each other"), NULL;
		int row = vars->v[slot_find(vars, "row")].i, col = vars->v[slot_find(vars, "column")].i;
		JSValue v = vars_role(vars, str_c(c->v[CS_ROLE].s));
		ObjList* l = c->v[CS_CHOICES].l;
		QObj* hit = NULL;
		for (int i = 0; l && i < l->n && !hit; i++) {
			QObj* k = l->d[i];
			if (!obj_alive(k) || !is_choice(k)) continue;
			JSValueConst want = val_js(&k->v[CH_VALUE]);
			if ((JS_IsUndefined(want) || like(v, want)) && (k->v[CH_ROW].i < 0 || k->v[CH_ROW].i == row) && (k->v[CH_COLUMN].i < 0 || k->v[CH_COLUMN].i == col)) hit = k;
		}
		JS_FreeValue(js, v);
		c = hit ? slot_obj(hit, CH_DELEGATE) : NULL;
	}
	return c;
}

// ---- Model indexes ----------------------------------------------------------------------------
// Equal indexes are one JS object, found here for as long as a script holds it: that makes == and === work.
typedef struct Index { QObj* m; int row, col; JSValue v; struct Index* next; } Index;
static struct { Index** d; int cap, n; } ixs;
static JSClassID cls_index;
JSValue index_new(QObj* m, int row, int col); // new reference; anything invalid gives the one invalid index
JSValue ix_index(QObj* o, int argc, JSValueConst* argv);
JSValue ix_data(QObj* o, int argc, JSValueConst* argv);
JSValue ix_set_data(QObj* o, int argc, JSValueConst* argv);
JSValue ix_match(QObj* o, int argc, JSValueConst* argv);
JSValue ix_rows(QObj* o, int argc, JSValueConst* argv);
JSValue ix_columns(QObj* o, int argc, JSValueConst* argv);
JSValue ix_has(QObj* o, int argc, JSValueConst* argv);
void models_extra_shutdown(void);
extern bool (*row_write)(RowModel* m, JSValueConst row);
extern void (*row_hook)(RowModel* m, int what, int at, int n);
enum { RH_INSERTING, RH_REMOVING, RH_INSERTED, RH_REMOVED, RH_MOVED, RH_RESET }; // as in model.c

static uint32_t ix_hash(const QObj* m, int row, int col) { return ((uint32_t) ((uintptr_t) m >> 4) * 31 + (uint32_t) row) * 0x9E3779B1u + (uint32_t) col * 7919; }
static Index* ix_of(JSValueConst v) { return JS_IsObject(v) ? JS_GetOpaque(v, cls_index) : NULL; }
JSValue index_new(QObj* m, int row, int col) {
	if (!obj_alive(m) || row < 0 || col < 0) m = NULL, row = col = -1;
	uint32_t h = ix_hash(m, row, col);
	for (Index* i = ixs.cap ? ixs.d[h & (uint32_t) (ixs.cap - 1)] : NULL; i; i = i->next)
		if (i->m == m && i->row == row && i->col == col) return JS_DupValue(js, i->v);
	if (ixs.n >= ixs.cap) {
		int cap = ixs.cap ? ixs.cap * 2 : 64;
		Index** d = xcalloc((size_t) cap, sizeof *d);
		for (int k = 0; k < ixs.cap; k++)
			for (Index *i = ixs.d[k], *next; i; i = next) {
				Index** at = &d[ix_hash(i->m, i->row, i->col) & (uint32_t) (cap - 1)];
				next = i->next;
				i->next = *at;
				*at = i;
			}
		free(ixs.d);
		ixs.d = d, ixs.cap = cap;
	}
	Index* i = xcalloc(1, sizeof *i);
	Index** at = &ixs.d[h & (uint32_t) (ixs.cap - 1)];
	*i = (Index) {m ? obj_ref(m) : NULL, row, col, JS_NewObjectClass(js, cls_index), *at};
	JS_SetOpaque(i->v, i);
	JS_PreventExtensions(js, i->v);
	*at = i;
	ixs.n++;
	return i->v; // the caller has the only reference
}
static void ix_fin(JSRuntime* r, JSValueConst o) {
	Index* i = JS_GetOpaque(o, cls_index);
	if (!i) return;
	Index** at = &ixs.d[ix_hash(i->m, i->row, i->col) & (uint32_t) (ixs.cap - 1)];
	while (*at != i) at = &(*at)->next;
	*at = i->next;
	if (i->m) obj_unref(i->m);
	free(i);
	if (!--ixs.n) {
		free(ixs.d);
		ixs.d = NULL, ixs.cap = 0;
	}
}
static const char* const ix_names[] = {"row", "column", "parent", "valid", "model", "internalId"};
static int ix_prop(JSContext* c, JSPropertyDescriptor* p, JSValueConst o, JSAtom a) {
	const Index* i = JS_GetOpaque(o, cls_index);
	int k = 0;
	while (k < LEN(ix_names) && atom_of(ix_names[k]) != a) k++;
	if (k == LEN(ix_names)) return 0;
	if (!p) return 1;
	*p = (JSPropertyDescriptor) {.flags = JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE, .getter = JS_UNDEFINED, .setter = JS_UNDEFINED};
	p->value = k == 0 ? JS_NewInt32(js, i->row) : k == 1 ? JS_NewInt32(js, i->col) : k == 2 ? index_new(NULL, -1, -1) : k == 3 ? JS_NewBool(js, obj_alive(i->m)) : k == 4 ? obj_js(i->m) : JS_NewInt32(js, 0);
	return 1;
}
static int ix_keys(JSContext* c, JSPropertyEnum** out, uint32_t* len, JSValueConst o) {
	JSPropertyEnum* e = js_mallocz(c, sizeof *e * LEN(ix_names));
	if (!e) return -1;
	for (int i = 0; i < LEN(ix_names); i++) e[i].atom = JS_DupAtom(c, atom_of(ix_names[i]));
	*out = e;
	*len = LEN(ix_names);
	return 0;
}
static JSValue ix_str(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) {
	const Index* i = ix_of(self);
	if (!i || !obj_alive(i->m)) return js_str("QModelIndex()");
	JSValue m = obj_js(i->m);
	char *s = js_cstr(m), *t = xasprintf("QModelIndex(%d,%d,0x0,%s)", i->row, i->col, s);
	JSValue r = js_str(t);
	free(s);
	free(t);
	JS_FreeValue(js, m);
	return r;
}

static int ask_size(QObj* m, const char* name, int def) { // rowCount and columnCount are properties of some models, methods of others
	JSValue o = obj_js(m), v = js_prop(o, name);
	if (JS_IsFunction(js, v)) {
		JSValue r = js_callv(v, o, 0, NULL);
		JS_FreeValue(js, v);
		v = r;
	}
	int n = JS_IsNumber(v) ? MAX(js_int(v), 0) : def;
	JS_FreeValue(js, v);
	JS_FreeValue(js, o);
	return n;
}
static bool flat(const QObj* m) { return obj_isa(m, &t_objmodel) || (obj_isa(m, &t_rowmodel) && slot_find(m, "columnCount") < 0); }
static int rows_of(QObj* m) { return !obj_alive(m) ? 0 : obj_isa(m, &t_objmodel) ? model_count(m) : obj_isa(m, &t_rowmodel) ? ((RowModel*) m)->rows.n : ask_size(m, "rowCount", 0); }
static int cols_of(QObj* m) { return !obj_alive(m) ? 0 : flat(m) ? 1 : ask_size(m, "columnCount", 1); }
static bool nested_in(int argc, JSValueConst* argv, int at) { // a valid parent: lists have no children
	const Index* i = at < argc ? ix_of(argv[at]) : NULL;
	return i && obj_alive(i->m);
}
JSValue ix_has(QObj* o, int argc, JSValueConst* argv) {
	int r = js_int(ARG(0)), c = js_int(ARG(1));
	return JS_NewBool(js, !nested_in(argc, argv, 2) && r >= 0 && c >= 0 && r < rows_of(o) && c < cols_of(o));
}
JSValue ix_index(QObj* o, int argc, JSValueConst* argv) {
	if (argc < 2) return js_throw("Unable to determine callable overload.  Candidates are:\n    index(int,int)\n    index(int,int,QModelIndex)");
	return JS_ToBool(js, ix_has(o, argc, argv)) ? index_new(o, js_int(argv[0]), js_int(argv[1])) : index_new(NULL, -1, -1);
}
JSValue ix_rows(QObj* o, int argc, JSValueConst* argv) { return JS_NewInt32(js, nested_in(argc, argv, 0) ? 0 : rows_of(o)); }
JSValue ix_columns(QObj* o, int argc, JSValueConst* argv) { return JS_NewInt32(js, nested_in(argc, argv, 0) ? 0 : cols_of(o)); }
static JSValue cell(RowModel* m, int row, int role) { // roles are numbered in the order they became known
	if (row < 0 || row >= m->rows.n || role < 0) return JS_UNDEFINED;
	if (!m->roles) return role ? JS_UNDEFINED : JS_DupValue(js, m->rows.d[row]);
	return role < m->names.n ? js_prop(m->rows.d[row], atom_str(m->names.d[role])) : JS_UNDEFINED;
}
JSValue ix_data(QObj* o, int argc, JSValueConst* argv) {
	const Index* i = ix_of(ARG(0));
	return i && i->m == o ? cell((RowModel*) o, i->row, argc > 1 ? js_int(argv[1]) : 0) : JS_UNDEFINED;
}
JSValue ix_set_data(QObj* o, int argc, JSValueConst* argv) {
	RowModel* m = (RowModel*) o;
	const Index* i = ix_of(ARG(0));
	int role = argc > 2 ? js_int(argv[2]) : 0;
	if (!i || i->m != o || i->row >= m->rows.n || !m->roles || role < 0 || role >= m->names.n) return JS_FALSE;
	js_set(m->rows.d[i->row], atom_str(m->names.d[role]), JS_DupValue(js, ARG(1)));
	row_changed(m, i->row);
	return JS_TRUE;
}
JSValue ix_match(QObj* o, int argc, JSValueConst* argv) { // (start, role, value, hits = 1, flags = MatchStartsWith | MatchWrap)
	enum { EXACT, CONTAINS, STARTS, ENDS, FIXED = 8, CASE = 16, WRAP = 32 };
	RowModel* m = (RowModel*) o;
	const Index* from = ix_of(ARG(0));
	JSValue out = js_array();
	if (!from || from->m != o) return out;
	int role = js_int(ARG(1)), hits = argc > 3 ? js_int(argv[3]) : 1, fl = argc > 4 ? js_int(argv[4]) : STARTS | WRAP, kind = fl & 15, n = m->rows.n;
	char* want = js_cstr(ARG(2));
	for (int k = 0; k < n && hits; k++) {
		int row = from->row + k;
		if (row >= n && !(fl & WRAP)) break;
		JSValue v = cell(m, row % n, role);
		char* s = js_cstr(v);
		size_t a = strlen(s), b = strlen(want);
		int (*cmp)(const char*, const char*, size_t) = fl & CASE ? strncmp : strncasecmp;
		bool hit = kind == EXACT ? JS_IsStrictEqual(js, v, ARG(2)) : kind == CONTAINS ? (fl & CASE ? strstr(s, want) : strcasestr(s, want)) != NULL : a >= b && !cmp(kind == ENDS ? s + a - b : s, want, b) && (kind != FIXED || a == b);
		if (hit) js_push(out, index_new(o, row % n, 0)), hits--;
		free(s);
		JS_FreeValue(js, v);
	}
	free(want);
	return out;
}

// ---- ItemSelectionModel -----------------------------------------------------------------------
enum { IS_MODEL, IS_HAS, IS_CURRENT, IS_SELECTION, IS_INDEXES, IS_NSLOTS };
enum { SF_CLEAR = 1, SF_SELECT = 2, SF_DESELECT = 4, SF_TOGGLE = 8, SF_CURRENT = 16, SF_ROWS = 32, SF_COLUMNS = 64 };
typedef struct { int t, l, b, r; } Range;
typedef Vec(Range) Ranges;
typedef struct ItemSel {
	QObj o;
	QObj* m;              // compared, and read only while alive
	Ranges set, now;      // `now`: the last selection, still open to change through the Current flag
	int cmd, row, col;    // how `now` applies; the current index
	ModelWatch w;         // for object models; row models tell through row_hook
	struct ItemSel* next;
} ItemSel;
static ItemSel* sels;
static JSValue range_maker = JS_UNDEFINED;

static bool r_meet(Range a, Range b, Range* out) {
	Range r = {MAX(a.t, b.t), MAX(a.l, b.l), MIN(a.b, b.b), MIN(a.r, b.r)};
	if (out) *out = r;
	return r.t <= r.b && r.l <= r.r;
}
static bool r_same(Range a, Range b) { return a.t == b.t && a.l == b.l && a.b == b.b && a.r == b.r; }
static void rs_copy(Ranges* to, const Ranges* from) {
	for (int i = 0; i < from->n; i++) vec_push(to, from->d[i]);
}
static void rs_cut(Ranges* s, Range x) { // takes `x` out of every range, its remains go to the end
	for (int i = 0, n = s->n; i < n;) {
		Range r = s->d[i], in;
		if (!r_meet(r, x, &in)) {
			i++;
			continue;
		}
		vec_del(s, i);
		n--;
		if (r.t < in.t) vec_push(s, ((Range) {r.t, r.l, in.t - 1, r.r}));
		if (r.l < in.l) vec_push(s, ((Range) {in.t, r.l, in.b, in.l - 1}));
		if (r.r > in.r) vec_push(s, ((Range) {in.t, in.r + 1, in.b, r.r}));
		if (r.b > in.b) vec_push(s, ((Range) {in.b + 1, r.l, r.b, r.r}));
	}
}
static void rs_meets(const Ranges* a, const Ranges* b, Ranges* out) {
	Range x;
	for (int i = 0; i < a->n; i++)
		for (int k = 0; k < b->n; k++)
			if (r_meet(a->d[i], b->d[k], &x)) vec_push(out, x);
}
static void rs_merge(Ranges* s, const Ranges* with, int cmd) {
	if (!with->n || !(cmd & (SF_SELECT | SF_DESELECT | SF_TOGGLE))) return;
	Ranges add = {0}, both = {0};
	rs_copy(&add, with);
	rs_meets(with, s, &both);
	for (int i = 0; i < both.n; i++) {
		rs_cut(s, both.d[i]);
		if (cmd & SF_TOGGLE) rs_cut(&add, both.d[i]);
	}
	if (!(cmd & SF_DESELECT)) rs_copy(s, &add);
	vec_free(&add);
	vec_free(&both);
}
static bool rs_has(const Ranges* s, Range x) { // all of it: ranges do not overlap
	long left = (long) (x.b - x.t + 1) * (x.r - x.l + 1);
	Range in;
	for (int i = 0; i < s->n; i++)
		if (r_meet(s->d[i], x, &in)) left -= (long) (in.b - in.t + 1) * (in.r - in.l + 1);
	return left <= 0;
}
static Ranges is_all(const ItemSel* s) {
	Ranges r = {0};
	if (!obj_alive(s->m)) return r;
	rs_copy(&r, &s->set);
	rs_merge(&r, &s->now, s->cmd);
	return r;
}
static void is_finalize(ItemSel* s) {
	rs_merge(&s->set, &s->now, s->cmd);
	s->now.n = 0;
}
static JSValue range_js(QObj* m, Range r) {
	JSValue a[5] = {obj_js(m), JS_NewInt32(js, r.t), JS_NewInt32(js, r.l), JS_NewInt32(js, r.b), JS_NewInt32(js, r.r)};
	JSValue v = js_callv(range_maker, JS_UNDEFINED, 5, (JSValueConst*) a);
	JS_FreeValue(js, a[0]);
	return v;
}
static JSValue ranges_js(const ItemSel* s, const Ranges* r) {
	JSValue a = js_array();
	for (int i = 0; i < r->n; i++) js_push(a, range_js(s->m, r->d[i]));
	return a;
}
static void emit_sig(QObj* o, const char* name, int argc, JSValue* argv) { // frees the arguments
	emit(o, sig_find(o, name), argc, (JSValueConst*) argv);
	for (int i = 0; i < argc; i++) JS_FreeValue(js, argv[i]);
}
static void is_has(ItemSel* s) {
	Ranges all = is_all(s);
	slot_store(&s->o, IS_HAS, v_bool(all.n > 0));
	vec_free(&all);
}
static void is_told(ItemSel* s, const Ranges* in, const Ranges* out) {
	JSValue a[2] = {ranges_js(s, in), ranges_js(s, out)};
	QObj* o = obj_ref(&s->o);
	is_has(s);
	slot_notify(o, IS_INDEXES);
	if (obj_alive(o)) slot_notify(o, IS_HAS);
	if (obj_alive(o)) slot_notify(o, IS_SELECTION);
	if (obj_alive(o)) emit_sig(o, "selectionChanged", 2, a);
	else JS_FreeValue(js, a[0]), JS_FreeValue(js, a[1]);
	obj_unref(o);
}
static void is_compare(ItemSel* s, const Ranges* was) {
	Ranges in = is_all(s), out = {0}, both = {0};
	rs_copy(&out, was);
	for (int i = 0; i < out.n; i++)
		for (int k = 0; k < in.n; k++)
			if (r_same(out.d[i], in.d[k])) {
				vec_del(&in, k);
				vec_del(&out, i);
				i--;
				break;
			}
	rs_meets(&out, &in, &both);
	for (int i = 0; i < both.n; i++) rs_cut(&in, both.d[i]), rs_cut(&out, both.d[i]);
	if (in.n || out.n) is_told(s, &in, &out);
	vec_free(&in);
	vec_free(&out);
	vec_free(&both);
}
static void is_apply(ItemSel* s, Ranges* sel, int cmd) { // takes `sel`
	if (cmd && obj_alive(s->m)) {
		Ranges was = is_all(s);
		int rows = rows_of(s->m), cols = cols_of(s->m);
		for (int i = 0; i < sel->n; i++) {
			if (cmd & SF_ROWS) sel->d[i].l = 0, sel->d[i].r = cols - 1;
			if (cmd & SF_COLUMNS) sel->d[i].t = 0, sel->d[i].b = rows - 1;
		}
		if (cmd & SF_CLEAR) s->set.n = s->now.n = 0;
		if (!(cmd & SF_CURRENT)) is_finalize(s);
		if (cmd & (SF_SELECT | SF_DESELECT | SF_TOGGLE)) {
			s->cmd = cmd;
			s->now.n = 0;
			rs_copy(&s->now, sel);
		}
		is_compare(s, &was);
		vec_free(&was);
	}
	vec_free(sel);
}
static void is_move_to(ItemSel* s, int row, int col) {
	int r = s->row, c = s->col;
	if (row < 0 || col < 0) row = col = -1;
	if (r == row && c == col) return;
	JSValue now = index_new(s->m, row, col), old = index_new(s->m, r, c);
	QObj* o = obj_ref(&s->o);
	s->row = row, s->col = col;
	slot_notify(o, IS_CURRENT);
	const char* const sig[] = {"currentChanged", "currentRowChanged", "currentColumnChanged"};
	const bool on[] = {true, r != row, c != col};
	for (int i = 0; i < 3 && obj_alive(o); i++)
		if (on[i]) emit_sig(o, sig[i], 2, (JSValue[]) {JS_DupValue(js, now), JS_DupValue(js, old)});
	obj_unref(o);
	JS_FreeValue(js, now);
	JS_FreeValue(js, old);
}
static void is_forget(ItemSel* s) { // without a signal
	s->set.n = s->now.n = 0;
	s->row = s->col = -1;
	slot_store(&s->o, IS_HAS, v_bool(false));
}

// The rows of the model change. Signals come before the change, with the old positions, as in Qt.
static void is_inserting(ItemSel* s, int at) {
	Ranges parts = {0};
	bool below = false;
	is_finalize(s);
	for (int i = 0; i < s->set.n; i++) {
		Range* r = &s->set.d[i];
		if (r->b < at) continue;
		below = true;
		if (r->t >= at) continue;
		vec_push(&parts, ((Range) {r->t, r->l, at - 1, r->r}));
		r->t = at;
	}
	rs_copy(&s->set, &parts);
	vec_free(&parts);
	if (below) is_told(s, &(Ranges) {0}, &(Ranges) {0});
}
static void is_removing(ItemSel* s, int at, int n) {
	is_finalize(s);
	if (s->row >= at && s->row < at + n) is_move_to(s, at > 0 ? at - 1 : at + n < rows_of(s->m) ? at + n : -1, s->col);
	if (!obj_alive(&s->o)) return;
	Ranges gone = {0};
	bool below = false;
	Range x = {at, 0, at + n - 1, INT32_MAX}, in;
	for (int i = 0; i < s->set.n; i++) {
		if (r_meet(s->set.d[i], x, &in)) vec_push(&gone, in);
		else below |= s->set.d[i].t >= at + n;
	}
	rs_cut(&s->set, x);
	if (gone.n || below) is_told(s, &(Ranges) {0}, &gone);
	vec_free(&gone);
}
static void rs_shift(Ranges* s, int at, int by) {
	if (by < 0) rs_cut(s, (Range) {at, 0, at - by - 1, INT32_MAX});
	for (int i = 0; i < s->n; i++)
		if (s->d[i].t >= at) s->d[i].t += by, s->d[i].b += by;
}
static int r_order(const void* a, const void* b) {
	const Range *x = a, *y = b;
	return x->l != y->l ? (x->l > y->l) - (x->l < y->l) : (x->t > y->t) - (x->t < y->t);
}
static void rs_moved(Ranges* s, int from, int to) {
	Ranges out = {0};
	for (int i = 0; i < s->n; i++) {
		Range r = s->d[i];
		if (r.t <= from && from <= r.b) vec_push(&out, ((Range) {to, r.l, to, r.r}));
		r.t -= r.t > from, r.b -= r.b >= from;
		if (r.t > r.b) continue;
		if (r.t < to && to <= r.b) {
			vec_push(&out, ((Range) {r.t, r.l, to - 1, r.r}));
			r.t = to;
		}
		if (r.t >= to) r.t++, r.b++;
		vec_push(&out, r);
	}
	if (out.n) qsort(out.d, (size_t) out.n, sizeof(Range), r_order);
	s->n = 0;
	for (int i = 0; i < out.n; i++) {
		Range r = out.d[i], *last = s->n ? &s->d[s->n - 1] : NULL;
		if (last && last->l == r.l && last->r == r.r && last->b + 1 == r.t) last->b = r.b;
		else vec_push(s, r);
	}
	vec_free(&out);
}
static void is_event(ItemSel* s, int what, int at, int n) {
	switch (what) {
	case RH_INSERTING: is_inserting(s, at); break;
	case RH_REMOVING: is_removing(s, at, n); break;
	case RH_INSERTED:
	case RH_REMOVED: {
		int by = what == RH_INSERTED ? n : -n;
		rs_shift(&s->set, at, by);
		rs_shift(&s->now, at, by);
		if (what == RH_REMOVED && s->row >= at && s->row < at + n) s->row = s->col = -1;
		else if (s->row >= at) s->row += by;
		break;
	}
	case RH_MOVED:
		if (at == n) break;
		rs_moved(&s->set, at, n);
		rs_moved(&s->now, at, n);
		if (s->row == at) s->row = n;
		else if (s->row >= 0) s->row -= s->row > at, s->row += s->row >= n;
		break;
	case RH_RESET: is_forget(s); break;
	}
}
static void on_rows(RowModel* m, int what, int at, int n) {
	QObj* few[16];
	int k = 0;
	for (ItemSel* s = sels; s && k < LEN(few); s = s->next) // handlers may create and destroy selection models
		if (s->m == &m->o) few[k++] = obj_ref(&s->o);
	for (int i = 0; i < k; i++) {
		if (obj_alive(few[i]) && ((ItemSel*) few[i])->m == &m->o) is_event((ItemSel*) few[i], what, at, n);
		obj_unref(few[i]);
	}
}
static void ow_ins(void* ud, int at, int n) { is_event(ud, RH_INSERTING, at, n), is_event(ud, RH_INSERTED, at, n); }
static void ow_rem(void* ud, int at, int n) { is_event(ud, RH_REMOVING, at, n), is_event(ud, RH_REMOVED, at, n); }
static void ow_mov(void* ud, int from, int to) { is_event(ud, RH_MOVED, from, to); }
static void ow_rst(void* ud) { is_event(ud, RH_RESET, 0, 0); }

static void is_model(QObj* o, int slot) {
	ItemSel* s = (ItemSel*) o;
	QObj* m = slot_obj(o, IS_MODEL);
	if (m == s->m) return;
	if (s->m && obj_alive(s->m) && obj_isa(s->m, &t_objmodel)) model_unwatch(s->m, &s->w);
	if (s->m) obj_unref(s->m);
	s->m = m ? obj_ref(m) : NULL;
	is_forget(s);
	if (m && obj_isa(m, &t_objmodel)) model_watch(m, &s->w);
}
static void is_init(QObj* o) {
	ItemSel* s = (ItemSel*) o;
	s->row = s->col = -1;
	s->w = (ModelWatch) {ow_ins, ow_rem, ow_mov, ow_rst, s, NULL};
	s->next = sels;
	sels = s;
}
static void is_destroy(QObj* o) {
	ItemSel *s = (ItemSel*) o, **at = &sels;
	while (*at != s) at = &(*at)->next;
	*at = s->next;
	if (s->m && obj_alive(s->m) && obj_isa(s->m, &t_objmodel)) model_unwatch(s->m, &s->w);
	if (s->m) obj_unref(s->m);
	s->m = NULL;
	vec_free(&s->set);
	vec_free(&s->now);
}
static JSValue is_current(QObj* o, int slot) { return index_new(((ItemSel*) o)->m, ((ItemSel*) o)->row, ((ItemSel*) o)->col); }
static JSValue is_selection(QObj* o, int slot) {
	Ranges all = is_all((ItemSel*) o);
	JSValue r = ranges_js((ItemSel*) o, &all);
	vec_free(&all);
	return r;
}
static JSValue is_indexes(QObj* o, int slot) {
	Ranges all = is_all((ItemSel*) o);
	JSValue a = js_array();
	for (int i = 0; i < all.n; i++)
		for (int r = all.d[i].t; r <= all.d[i].b; r++)
			for (int c = all.d[i].l; c <= all.d[i].r; c++) js_push(a, index_new(((ItemSel*) o)->m, r, c));
	vec_free(&all);
	return a;
}
static void add_range(ItemSel* s, JSValueConst v, Ranges* out) { // an index, a range, or a list of them
	const Index* i = ix_of(v);
	if (i) {
		if (i->m && i->m == s->m) vec_push(out, ((Range) {i->row, i->col, i->row, i->col}));
	} else if (JS_IsArray(v)) {
		for (int k = 0, n = js_len(v); k < n; k++) {
			JSValue e = js_at(v, k);
			if (!JS_IsArray(e)) add_range(s, e, out);
			JS_FreeValue(js, e);
		}
	} else if (JS_IsObject(v)) {
		JSValue m = js_prop(v, "model");
		Range r = {(int) js_prop_num(v, "top", -1), (int) js_prop_num(v, "left", -1), (int) js_prop_num(v, "bottom", -1), (int) js_prop_num(v, "right", -1)}, all = {0, 0, rows_of(s->m) - 1, cols_of(s->m) - 1};
		if (s->m && js_obj(m) == s->m && r_meet(r, all, &r)) vec_push(out, r);
		JS_FreeValue(js, m);
	}
}
static JSValue is_select(QObj* o, int argc, JSValueConst* argv) {
	Ranges r = {0};
	add_range((ItemSel*) o, ARG(0), &r);
	is_apply((ItemSel*) o, &r, js_int(ARG(1)));
	return JS_UNDEFINED;
}
static JSValue is_set_current(QObj* o, int argc, JSValueConst* argv) {
	ItemSel* s = (ItemSel*) o;
	const Index* i = ix_of(ARG(0));
	if (!obj_alive(s->m) || (i && i->m && i->m != s->m)) return JS_UNDEFINED;
	int row = i ? i->row : -1, col = i ? i->col : -1;
	QObj* keep = obj_ref(o);
	is_select(o, argc, argv);
	if (obj_alive(o)) is_move_to(s, row, col);
	obj_unref(keep);
	return JS_UNDEFINED;
}
static JSValue is_clear_sel(QObj* o, int argc, JSValueConst* argv) { return is_apply((ItemSel*) o, &(Ranges) {0}, SF_CLEAR), JS_UNDEFINED; }
static JSValue is_clear_cur(QObj* o, int argc, JSValueConst* argv) { return is_move_to((ItemSel*) o, -1, -1), JS_UNDEFINED; }
static JSValue is_clear(QObj* o, int argc, JSValueConst* argv) {
	QObj* keep = obj_ref(o);
	is_clear_sel(o, 0, NULL);
	if (obj_alive(o)) is_clear_cur(o, 0, NULL);
	obj_unref(keep);
	return JS_UNDEFINED;
}
static JSValue is_reset(QObj* o, int argc, JSValueConst* argv) { return is_forget((ItemSel*) o), JS_UNDEFINED; }
static bool is_test(QObj* o, Range x, bool whole) {
	Ranges all = is_all((ItemSel*) o);
	bool hit = false;
	if (x.t <= x.b && x.l <= x.r && x.t >= 0 && x.l >= 0) {
		if (whole) hit = rs_has(&all, x);
		else
			for (int i = 0; i < all.n && !hit; i++) hit = r_meet(all.d[i], x, NULL);
	}
	vec_free(&all);
	return hit;
}
static JSValue is_selected(QObj* o, int argc, JSValueConst* argv) {
	const Index* i = ix_of(ARG(0));
	return JS_NewBool(js, i && i->m && i->m == ((ItemSel*) o)->m && is_test(o, (Range) {i->row, i->col, i->row, i->col}, true));
}
static Range line(QObj* o, bool column, int at) {
	QObj* m = ((ItemSel*) o)->m;
	return column ? (Range) {0, at, rows_of(m) - 1, at} : (Range) {at, 0, at, cols_of(m) - 1};
}
#define LINE_TEST(name, column, whole) \
	static JSValue name(QObj* o, int argc, JSValueConst* argv) { return JS_NewBool(js, !nested_in(argc, argv, 1) && is_test(o, line(o, column, js_int(ARG(0))), whole)); }
LINE_TEST(is_row, false, true)
LINE_TEST(is_col, true, true)
LINE_TEST(is_in_row, false, false)
LINE_TEST(is_in_col, true, false)
static JSValue lines(QObj* o, bool column, int across) {
	ItemSel* s = (ItemSel*) o;
	Ranges all = is_all(s);
	JSValue a = js_array();
	int n = !all.n ? 0 : column ? cols_of(s->m) : rows_of(s->m);
	bool* seen = xcalloc((size_t) n + 1, 1);
	for (int i = 0; i < all.n; i++)
		for (int k = column ? all.d[i].l : all.d[i].t; k <= (column ? all.d[i].r : all.d[i].b) && k < n; k++) {
			if (seen[k]) continue;
			seen[k] = true;
			if (rs_has(&all, line(o, column, k))) js_push(a, column ? index_new(s->m, across, k) : index_new(s->m, k, across));
		}
	free(seen);
	vec_free(&all);
	return a;
}
static JSValue is_rows(QObj* o, int argc, JSValueConst* argv) { return lines(o, false, js_int(ARG(0))); }
static JSValue is_cols(QObj* o, int argc, JSValueConst* argv) { return lines(o, true, js_int(ARG(0))); }

static const PropDef is_props[] = {{IS_MODEL, "model", T_OBJ, .changed = is_model}, {IS_HAS, "hasSelection", T_BOOL, PF_RO}, {IS_CURRENT, "currentIndex", T_VAR, PF_RO, .js_get = is_current}, {IS_SELECTION, "selection", T_VAR, PF_RO, .js_get = is_selection}, {IS_INDEXES, "selectedIndexes", T_VAR, PF_RO, .js_get = is_indexes}};
static const SigDef is_sigs[] = {{"selectionChanged", "selected,deselected"}, {"currentChanged", "current,previous"}, {"currentRowChanged", "current,previous"}, {"currentColumnChanged", "current,previous"}};
static const MethodDef is_methods[] = {{"select", is_select, 2}, {"setCurrentIndex", is_set_current, 2}, {"clear", is_clear, 0}, {"clearSelection", is_clear_sel, 0}, {"clearCurrentIndex", is_clear_cur, 0}, {"reset", is_reset, 0}, {"isSelected", is_selected, 1}, {"isRowSelected", is_row, 1}, {"isColumnSelected", is_col, 1},
    {"rowIntersectsSelection", is_in_row, 1}, {"columnIntersectsSelection", is_in_col, 1}, {"selectedRows", is_rows, 0}, {"selectedColumns", is_cols, 0}};
static const EnumDef is_enums[] = {{"NoUpdate", 0}, {"Clear", 1}, {"Select", 2}, {"Deselect", 4}, {"Toggle", 8}, {"Current", 16}, {"Rows", 32}, {"Columns", 64}, {"SelectCurrent", 18}, {"ToggleCurrent", 24}, {"ClearAndSelect", 3}};
static TypeDef t_itemsel = {.name = "ItemSelectionModel", .module = "QtQml", .size = sizeof(ItemSel), .nslots = IS_NSLOTS, PROPS(is_props), SIGS(is_sigs), METHODS(is_methods), ENUMS(is_enums), .init = is_init, .destroy = is_destroy};

static JSValue ix_make(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) { return index_new(js_obj(ARG(0)), js_int(ARG(1)), js_int(ARG(2))); }
static void indexes_init(void) {
	static JSClassExoticMethods ex = {.get_own_property = ix_prop, .get_own_property_names = ix_keys};
	static const JSClassDef def = {"QModelIndex", .finalizer = ix_fin, .exotic = &ex};
	static const char src[] = "(index => { class QItemSelectionRange {\n"
		"constructor(m, t, l, b, r) { Object.assign(this, {top: t, left: l, bottom: b, right: r, width: r - l + 1, height: b - t + 1, topLeft: index(m, t, l), bottomRight: index(m, b, r), parent: index(null, -1, -1), valid: true, empty: false, model: m}); Object.freeze(this) }\n"
		"toString() { return `QItemSelectionRange(QPersistent${String(this.topLeft).slice(1)},QPersistent${String(this.bottomRight).slice(1)})` }\n"
		"contains(a, c) { return typeof a === 'number' ? a >= this.top && a <= this.bottom && c >= this.left && c <= this.right : a.model === this.model && this.contains(a.row, a.column) }\n"
		"intersects(o) { return o.model === this.model && o.top <= this.bottom && o.bottom >= this.top && o.left <= this.right && o.right >= this.left }\n"
		"intersected(o) { return this.intersects(o) ? new QItemSelectionRange(this.model, Math.max(this.top, o.top), Math.max(this.left, o.left), Math.min(this.bottom, o.bottom), Math.min(this.right, o.right)) : undefined }\n"
		"} return (...a) => new QItemSelectionRange(...a) })";
	JS_NewClassID(JS_GetRuntime(js), &cls_index);
	JS_NewClass(JS_GetRuntime(js), cls_index, &def);
	JSValue proto = JS_NewObject(js);
	js_set(proto, "toString", JS_NewCFunction(js, ix_str, "toString", 0));
	JS_SetClassProto(js, cls_index, proto);
	JSValue f = JS_Eval(js, src, sizeof src - 1, "<selection>", JS_EVAL_TYPE_GLOBAL), mk = JS_NewCFunction(js, ix_make, "index", 3);
	range_maker = js_callv(f, JS_UNDEFINED, 1, (JSValueConst*) &mk);
	JS_FreeValue(js, f);
	JS_FreeValue(js, mk);
	row_hook = on_rows;
}
void models_extra_shutdown(void) {
	JS_FreeValue(js, range_maker);
	range_maker = JS_UNDEFINED;
}

// ---- SortFilterProxyModel ---------------------------------------------------------------------
enum { FP_ENABLED, FP_COLUMN, FP_INVERTED, FP_ROLE, FP_VALUE, FP_MAX, FP_RE, FP_FILTERS, FP_NSLOTS };
enum { SP_ENABLED, SP_COLUMN, SP_ORDER, SP_PRIORITY, SP_ROLE, SP_CASE, SP_PUNCT, SP_LOCALE, SP_NUMERIC, SP_NSLOTS };
enum { PX_MODEL = RM_NSLOTS, PX_DYNAMIC, PX_RECURSIVE, PX_CHILDREN, PX_SORTERS, PX_FILTERS, PX_NSLOTS };
typedef struct { QObj o; const QObj* owner; /* compared with the live proxies only */ } Part;
typedef struct Proxy {
	RowModel m;
	Rows src;
	Vec(int) map;       // source row of every row
	bool busy, dirty;   // inside an update; the source or the rules changed meanwhile
	struct Proxy* next;
} Proxy;
static Proxy* proxies;
static TypeDef t_sorter, t_role_sorter, t_string_sorter, t_fn_sorter, t_filter, t_value_filter, t_range_filter, t_re_filter, t_fn_filter, t_all, t_any;
static void px_update(Proxy* p, bool reset);

static void part_changed(QObj* o, int slot) {
	for (Proxy* p = proxies; p; p = p->next)
		if (&p->m.o == ((Part*) o)->owner) return px_update(p, false);
}
static bool fp_value(QObj* o, int slot, const Val* v) { // `undefined` leaves the old one
	if (v->t == T_VAR && JS_IsUndefined(val_js(v))) return true;
	slot_store(o, slot, val_dup(*v));
	slot_notify(o, slot);
	return true;
}
static JSValue px_raw(const Proxy* p, int s) {
	const RowModel* m = p->src.attached && obj_isa(p->src.m, &t_rowmodel) ? (RowModel*) p->src.m : NULL;
	return !m ? rows_data(&p->src, s) : s < m->rows.n ? JS_DupValue(js, m->rows.d[s]) : JS_UNDEFINED;
}
static JSValue px_cell(const Proxy* p, int s, const char* role) {
	JSValue d = px_raw(p, s);
	if (!p->m.roles && (!*role || !strcmp(role, "modelData"))) return d;
	JSValue v = member(d, role);
	JS_FreeValue(js, d);
	return v;
}
static JSValue part_call(QObj* f, const char* name, int argc, JSValue* argv) { // frees the arguments
	JSValue o = obj_js(f), fn = js_prop(o, name), r = JS_IsFunction(js, fn) ? js_callv(fn, o, argc, (JSValueConst*) argv) : JS_UNDEFINED;
	for (int i = 0; i < argc; i++) JS_FreeValue(js, argv[i]);
	JS_FreeValue(js, fn);
	JS_FreeValue(js, o);
	return r;
}
static bool is_num(JSValueConst v) { return JS_IsNumber(v) || JS_IsBool(v); }
static double num_of(JSValueConst v) { return JS_IsBool(v) ? JS_ToBool(js, v) : js_num(v); }
static bool value_fits(JSValueConst d, JSValueConst want) { // the wanted value takes the type of the data
	if (JS_IsNull(want)) return true;
	if (is_num(d) && JS_IsString(want)) {
		char *s = js_cstr(want), *end;
		bool r = JS_IsBool(d) ? !strcmp(s, JS_ToBool(js, d) ? "true" : "false") : strtod(s, &end) == num_of(d) && end != s && !*end;
		free(s);
		return r;
	}
	return is_num(d) && is_num(want) ? num_of(d) == num_of(want) : JS_IsStrictEqual(js, d, want);
}
static int order_of(JSValueConst a, JSValueConst b) {
	bool x = JS_IsUndefined(a) || JS_IsNull(a), y = JS_IsUndefined(b) || JS_IsNull(b);
	if (x || y) return y - x;
	if ((is_num(a) || JS_IsDate(a)) && (is_num(b) || JS_IsDate(b))) {
		double c = num_of(a), d = num_of(b);
		return (c > d) - (c < d);
	}
	char *s = js_cstr(a), *t = js_cstr(b);
	int r = strcmp(s, t);
	free(s);
	free(t);
	return r;
}
static bool px_passes(Proxy* p, QObj* f, int s) {
	if (!obj_alive(f) || !obj_isa(f, &t_filter) || !f->v[FP_ENABLED].b) return true;
	bool r = true;
	if (f->type == &t_all || f->type == &t_any) {
		ObjList* l = f->v[FP_FILTERS].l;
		bool any = f->type == &t_any;
		if (!l || !l->n) return true;
		r = !any;
		for (int i = 0; (l = f->v[FP_FILTERS].l) && i < l->n && r != any; i++) r = px_passes(p, l->d[i], s);
	} else if (obj_isa(f, &t_fn_filter)) {
		JSValue v = part_call(f, "filter", 1, (JSValue[]) {px_raw(p, s)});
		r = JS_IsUndefined(v) || JS_ToBool(js, v);
		JS_FreeValue(js, v);
	} else {
		const char* role = str_c(f->v[FP_ROLE].s);
		if (!*role && p->m.roles) return true;
		JSValue d = px_cell(p, s, role);
		if (f->type == &t_value_filter) r = !JS_IsUndefined(d) && value_fits(d, val_js(&f->v[FP_VALUE]));
		else if (f->type == &t_range_filter) {
			JSValueConst lo = val_js(&f->v[FP_VALUE]), hi = val_js(&f->v[FP_MAX]);
			r = (JS_IsUndefined(lo) || order_of(d, lo) >= 0) && (JS_IsUndefined(hi) || order_of(d, hi) <= 0);
		} else if (JS_IsObject(val_js(&f->v[FP_RE]))) {
			JSValueConst re = val_js(&f->v[FP_RE]);
			char* text = is_num(d) || JS_IsString(d) ? js_cstr(d) : xstrdup("");
			js_set(re, "lastIndex", JS_NewInt32(js, 0));
			JSValue fn = js_prop(re, "test"), arg = js_str(text), hit = js_callv(fn, re, 1, (JSValueConst*) &arg);
			r = JS_ToBool(js, hit);
			free(text);
			JS_FreeValue(js, hit);
			JS_FreeValue(js, arg);
			JS_FreeValue(js, fn);
		}
		JS_FreeValue(js, d);
	}
	return r != f->v[FP_INVERTED].b;
}
static char* sort_text(QObj* f, JSValueConst v) {
	char* s = js_cstr(v);
	int n = 0;
	if (f->v[SP_PUNCT].b)
		for (char* c = s; (*c ? true : (s[n] = 0)); c++)
			if (!ispunct((unsigned char) *c) && !isspace((unsigned char) *c)) s[n++] = *c;
	return s;
}
static int text_order(const char* a, const char* b, locale_t l, bool nocase) {
	wchar_t x[512], y[512];
	size_t n = mbstowcs(x, a, 511), m = mbstowcs(y, b, 511);
	if (n == (size_t) -1 || m == (size_t) -1) return strcmp(a, b);
	x[MIN(n, 511)] = y[MIN(m, 511)] = 0;
	for (int i = 0; nocase && x[i]; i++) x[i] = (wchar_t) towlower((wint_t) x[i]);
	for (int i = 0; nocase && y[i]; i++) y[i] = (wchar_t) towlower((wint_t) y[i]);
	return wcscoll_l(x, y, l);
}
static int text_compare(QObj* f, const char* a, const char* b) {
	static char known[64] = "?";
	static locale_t loc;
	char* name = JS_IsObject(val_js(&f->v[SP_LOCALE])) ? js_prop_str(val_js(&f->v[SP_LOCALE]), "name") : NULL;
	const char* e = name ? name : getenv("LC_ALL") && *getenv("LC_ALL") ? getenv("LC_ALL") : getenv("LC_COLLATE") && *getenv("LC_COLLATE") ? getenv("LC_COLLATE") : getenv("LANG");
	char want[64];
	snprintf(want, sizeof want, "%.*s", (int) strcspn(e ? e : "C", "."), e ? e : "C");
	free(name);
	if (strcmp(want, known)) {
		char full[80];
		snprintf(full, sizeof full, "%s.UTF-8", want);
		if (loc) freelocale(loc);
		loc = strcmp(want, "C") && strcmp(want, "POSIX") ? newlocale(LC_COLLATE_MASK | LC_CTYPE_MASK, full, (locale_t) 0) : (locale_t) 0;
		strcpy(known, want);
	}
	if (!loc) return strcmp(a, b); // the C locale knows no letters, only codes
	bool nocase = f->v[SP_CASE].i == 0;
	locale_t old = uselocale(loc);
	const char *all = a, *other = b;
	int r = 0;
	while (f->v[SP_NUMERIC].b && !r && (*a || *b)) { // text and numbers in turns
		char *x = xstrdup(a), *y = xstrdup(b);
		size_t n = strcspn(a, "0123456789"), m = strcspn(b, "0123456789");
		x[n] = y[m] = 0;
		r = text_order(x, y, loc, true); // case decides last
		free(x);
		free(y);
		a += n, b += m;
		if (r || !*a || !*b) break;
		a += strspn(a, "0"), b += strspn(b, "0");
		n = strspn(a, "0123456789"), m = strspn(b, "0123456789");
		r = n != m ? (n > m) - (n < m) : strncmp(a, b, n);
		a += n, b += m;
	}
	if (!r) r = text_order(a, b, loc, f->v[SP_NUMERIC].b || nocase);
	if (!r && !nocase) r = text_order(all, other, loc, false);
	uselocale(old);
	return r;
}

typedef struct { Proxy* p; QObj* by[16]; int n; bool flip; } Order; // the enabled sorters, most important first
static void px_own(Proxy* p, ObjList* l, int depth) {
	for (int i = 0; l && i < l->n; i++) {
		if (!obj_alive(l->d[i])) continue;
		((Part*) l->d[i])->owner = &p->m.o;
		if (depth < 16 && (l->d[i]->type == &t_all || l->d[i]->type == &t_any)) px_own(p, l->d[i]->v[FP_FILTERS].l, depth + 1);
	}
}
static Order px_order(Proxy* p) {
	Order r = {.p = p};
	ObjList* l = p->m.o.v[PX_SORTERS].l;
	for (int i = 0; l && i < l->n && r.n < LEN(r.by); i++) {
		QObj* f = l->d[i];
		if (!obj_alive(f) || !obj_isa(f, &t_sorter) || !f->v[SP_ENABLED].b) continue;
		int at = r.n++;
		for (; at > 0 && r.by[at - 1]->v[SP_PRIORITY].i > f->v[SP_PRIORITY].i; at--) r.by[at] = r.by[at - 1];
		r.by[at] = f;
	}
	r.flip = r.n && r.by[0]->v[SP_ORDER].i == 1;
	return r;
}
static int px_compare(const void* x, const void* y, void* ud) {
	const Order* w = ud;
	int a = *(const int*) x, b = *(const int*) y;
	for (int i = 0; i < w->n; i++) {
		QObj* f = w->by[i];
		int r = 0;
		if (!obj_alive(f)) continue;
		if (obj_isa(f, &t_fn_sorter)) {
			JSValue v = part_call(f, "sort", 2, (JSValue[]) {px_raw(w->p, a), px_raw(w->p, b)});
			double d = js_num(v);
			r = (d > 0) - (d < 0);
			JS_FreeValue(js, v);
		} else {
			const char* role = str_c(f->v[SP_ROLE].s);
			JSValue c = px_cell(w->p, a, role), d = px_cell(w->p, b, role);
			if (f->type == &t_string_sorter && JS_IsString(c) && JS_IsString(d)) {
				char *s = sort_text(f, c), *t = sort_text(f, d);
				r = text_compare(f, s, t);
				free(s);
				free(t);
			} else r = order_of(c, d);
			JS_FreeValue(js, c);
			JS_FreeValue(js, d);
		}
		if (r) return f->v[SP_ORDER].i == 1 ? -r : r;
	}
	return w->flip ? (a < b) - (a > b) : (a > b) - (a < b);
}
static bool px_accepts(Proxy* p, int s) {
	ObjList* l;
	for (int i = 0; (l = p->m.o.v[PX_FILTERS].l) && i < l->n; i++)
		if (!px_passes(p, l->d[i], s)) return false;
	return true;
}

static void px_put(Proxy* p, int at, int s) {
	vec_push(&p->map, 0);
	memmove(&p->map.d[at + 1], &p->map.d[at], sizeof(int) * (size_t) (p->map.n - 1 - at));
	p->map.d[at] = s;
	row_insert(&p->m, at, px_raw(p, s));
}
static void px_drop(Proxy* p, int at, int n) {
	memmove(&p->map.d[at], &p->map.d[at + n], sizeof(int) * (size_t) (p->map.n - at - n));
	p->map.n -= n;
	row_remove(&p->m, at, n);
}
static void px_shift(Proxy* p, int from, int to) {
	int s = p->map.d[from];
	if (from < to) memmove(&p->map.d[from], &p->map.d[from + 1], sizeof(int) * (size_t) (to - from));
	else memmove(&p->map.d[to + 1], &p->map.d[to], sizeof(int) * (size_t) (from - to));
	p->map.d[to] = s;
	row_move(&p->m, from, to, 1);
}
static int px_find(const Proxy* p, int s) {
	for (int i = 0; i < p->map.n; i++)
		if (p->map.d[i] == s) return i;
	return -1;
}
static int px_place(Proxy* p, int s, int skip) { // where the row belongs among the others (without the one at `skip`)
	Order w = px_order(p);
	int lo = 0, hi = p->map.n - (skip >= 0);
	while (lo < hi) {
		int mid = (lo + hi) / 2;
		if (px_compare(&p->map.d[mid + (skip >= 0 && mid >= skip)], &s, &w) < 0) lo = mid + 1;
		else hi = mid;
	}
	return lo;
}
static void px_roles(Proxy* p) {
	const RowModel* m = p->src.attached && obj_isa(p->src.m, &t_rowmodel) ? (RowModel*) p->src.m : NULL;
	for (int i = m && m->names.n != p->m.names.n ? 0 : INT32_MAX; m && i < m->names.n; i++) row_role(&p->m, atom_str(m->names.d[i]));
}
static bool px_begin(Proxy* p) {
	if (!(p->m.o.fl & OF_COMPLETE)) return false;
	if (p->busy) return p->dirty = true, false;
	obj_ref(&p->m.o);
	px_roles(p);
	return p->busy = true;
}
static void px_rebuild(Proxy* p, bool reset) {
	const RowModel* m = p->src.attached && obj_isa(p->src.m, &t_rowmodel) ? (RowModel*) p->src.m : NULL;
	if (reset) p->m.names.n = 0, p->m.shape = NULL, p->m.roles = m && m->roles;
	px_roles(p);
	px_own(p, p->m.o.v[PX_SORTERS].l, 0);
	px_own(p, p->m.o.v[PX_FILTERS].l, 0);
	int n = rows_count(&p->src), k = 0, extra = 0;
	int *want = xmalloc(sizeof(int) * (size_t) (n + 1)), *at = xmalloc(sizeof(int) * (size_t) (n + 1));
	for (int i = 0; i < n; i++)
		if (px_accepts(p, i)) want[k++] = i;
	Order w = px_order(p);
	if (w.n && k > 1) qsort_r(want, (size_t) k, sizeof(int), px_compare, &w);
	if (p->dirty || !obj_alive(&p->m.o)) goto out;
	if (!reset) {
		for (int i = 0; i < n; i++) at[i] = -1;
		for (int i = 0; i < k; i++) at[want[i]] = i;
		for (int i = p->map.n - 1; i >= 0 && !p->dirty; i--)
			if (p->map.d[i] >= n || at[p->map.d[i]] < 0) px_drop(p, i, 1);
		for (int i = 0; i < k; i++) extra += i >= p->map.n || p->map.d[i] != want[i];
		reset = k > 2000 && extra > 2000; // one signal per row would cost more than new delegates
	}
	if (p->dirty) goto out;
	if (reset) {
		JSValue* v = xmalloc(sizeof(JSValue) * (size_t) (k + 1));
		p->map.n = 0;
		for (int i = 0; i < k; i++) {
			vec_push(&p->map, want[i]);
			v[i] = px_raw(p, want[i]);
		}
		row_reset(&p->m, v, k);
		free(v);
	} else
		for (int i = 0; i < k && !p->dirty && obj_alive(&p->m.o); i++) {
			if (i < p->map.n && p->map.d[i] == want[i]) continue;
			int from = px_find(p, want[i]);
			if (from < 0) px_put(p, i, want[i]);
			else px_shift(p, from, i);
		}
out:
	free(want);
	free(at);
}
static void px_end(Proxy* p) { // what happened meanwhile left the map behind: start over
	for (int i = 0; i < 8 && p->dirty && obj_alive(&p->m.o); i++) {
		p->dirty = false;
		px_rebuild(p, true);
	}
	p->busy = p->dirty = false;
	obj_unref(&p->m.o);
}
static void px_update(Proxy* p, bool reset) {
	if (!px_begin(p)) return;
	px_rebuild(p, reset);
	px_end(p);
}
static void px_ins(void* ud, int at, int n) {
	Proxy* p = ud;
	if (!px_begin(p)) return;
	for (int i = 0; i < p->map.n; i++)
		if (p->map.d[i] >= at) p->map.d[i] += n;
	if (n > 64) px_rebuild(p, false);
	else
		for (int s = at; s < at + n && !p->dirty; s++) {
			if (!px_accepts(p, s) || p->dirty) continue;
			int to = p->m.o.v[PX_DYNAMIC].b ? px_place(p, s, -1) : p->map.n;
			if (!p->dirty) px_put(p, to, s);
		}
	px_end(p);
}
static void px_rem(void* ud, int at, int n) {
	Proxy* p = ud;
	if (!px_begin(p)) return;
	for (int i = 0; i < p->map.n; i++)
		if (p->map.d[i] >= at) p->map.d[i] = p->map.d[i] < at + n ? -1 : p->map.d[i] - n;
	for (int i = p->map.n - 1; i >= 0 && !p->dirty; i--) {
		if (p->map.d[i] >= 0) continue;
		int first = i;
		while (first > 0 && p->map.d[first - 1] < 0) first--;
		px_drop(p, first, i - first + 1);
		i = first;
	}
	px_end(p);
}
static void px_again(Proxy* p, int s, bool data) { // the row may have to go, come or move
	int at = px_find(p, s);
	bool dyn = p->m.o.v[PX_DYNAMIC].b, in = dyn ? px_accepts(p, s) : at >= 0;
	if (p->dirty) return;
	if (at < 0 && !in) return;
	int to = !in ? -1 : dyn ? px_place(p, s, at) : at;
	if (p->dirty) return;
	if (at < 0) return px_put(p, to, s);
	if (!in) return px_drop(p, at, 1);
	JSValue old = p->m.rows.d[at];
	p->m.rows.d[at] = px_raw(p, s);
	JS_FreeValue(js, old);
	if (to != at) px_shift(p, at, to);
	if (data && !p->dirty) row_changed(&p->m, to);
}
static void px_mov(void* ud, int from, int to) {
	Proxy* p = ud;
	if (!px_begin(p)) return;
	for (int i = 0; i < p->map.n; i++) {
		int s = p->map.d[i];
		p->map.d[i] = s == from ? to : from < to ? s - (s > from && s <= to) : s + (s >= to && s < from);
	}
	if (p->m.o.v[PX_DYNAMIC].b) px_again(p, to, false);
	px_end(p);
}
static void px_chg(void* ud, int at, int n) {
	Proxy* p = ud;
	if (!px_begin(p)) return;
	for (int s = at; s < at + n && !p->dirty; s++) px_again(p, s, true);
	px_end(p);
}
static void px_rst(void* ud) { px_update(ud, true); }

static void px_rules(QObj* o, int slot) { px_update((Proxy*) o, false); }
static void px_model(QObj* o, int slot) {
	Proxy* p = (Proxy*) o;
	QObj* m = js_obj(val_js(&o->v[slot]));
	for (QObj* q = m; q && q->type == o->type; q = ((Proxy*) q)->src.m)
		if (q == o) return warn("SortFilterProxyModel: the model is its own source");
	if (rows_set(&p->src, m && !obj_isa(m, &t_rowmodel) && !obj_isa(m, &t_objmodel) ? JS_UNDEFINED : val_js(&o->v[slot]))) px_update(p, true);
}
static void px_init(QObj* o) {
	Proxy* p = (Proxy*) o;
	rows_init(&p->src, &(ModelWatch) {px_ins, px_rem, px_mov, px_rst, p, px_chg});
	p->next = proxies;
	proxies = p;
}
static void px_complete(QObj* o) {
	o->fl |= OF_COMPLETE;
	px_update((Proxy*) o, true);
}
static void px_destroy(QObj* o) {
	Proxy **at = &proxies, *p = (Proxy*) o;
	while (*at != p) at = &(*at)->next;
	*at = p->next;
	rows_clear(&p->src);
	vec_free(&p->map);
}
static JSValue px_invalidate(QObj* o, int argc, JSValueConst* argv) { return px_update((Proxy*) o, false), JS_UNDEFINED; }
static JSValue px_to_source(QObj* o, int argc, JSValueConst* argv) {
	const Index* i = ix_of(ARG(0));
	const Proxy* p = (Proxy*) o;
	return index_new(i && i->m == o && i->row < p->map.n ? p->src.m : NULL, i && i->m == o && i->row < p->map.n ? p->map.d[i->row] : -1, 0);
}
static JSValue px_from_source(QObj* o, int argc, JSValueConst* argv) {
	const Index* i = ix_of(ARG(0));
	return index_new(o, i && i->m && i->m == ((Proxy*) o)->src.m ? px_find((Proxy*) o, i->row) : -1, 0);
}
static bool px_write(RowModel* m, JSValueConst row) { // a delegate wrote to a row that belongs to the source
	if (m->o.type->destroy != px_destroy) return false;
	RowModel* s = (RowModel*) ((Proxy*) m)->src.m;
	if (!((Proxy*) m)->src.attached || !obj_alive(&s->o) || !obj_isa(&s->o, &t_rowmodel)) return true;
	if (px_write(s, row)) return true;
	for (int i = 0; i < s->rows.n; i++)
		if (JS_IsStrictEqual(js, s->rows.d[i], row)) {
			row_changed(s, i);
			break;
		}
	return true;
}
static JSValue part_invalidate(QObj* o, int argc, JSValueConst* argv) { return part_changed(o, 0), JS_UNDEFINED; }
static const MethodDef part_methods[] = {{"invalidate", part_invalidate, 0}};
#define P(slot, name, t, ...) {slot, name, t, .changed = part_changed, ##__VA_ARGS__}
#define PART(id, nm, sup, n, pr, ...) static TypeDef id = {.name = nm, .module = "QtQml", .super = sup, .size = sizeof(Part), .nslots = n, PROPS(pr), ##__VA_ARGS__}
static const PropDef so_props[] = {P(SP_ENABLED, "enabled", T_BOOL, .def = 1), P(SP_COLUMN, "column", T_INT), P(SP_ORDER, "sortOrder", T_INT), P(SP_PRIORITY, "priority", T_INT, .def = INT32_MAX)}, sr_props[] = {P(SP_ROLE, "roleName", T_STR)};
static const PropDef ss_props[] = {P(SP_CASE, "caseSensitivity", T_INT, .def = 1), P(SP_PUNCT, "ignorePunctuation", T_BOOL), P(SP_LOCALE, "locale", T_VAR), P(SP_NUMERIC, "numericMode", T_BOOL)};
static const PropDef fi_props[] = {P(FP_ENABLED, "enabled", T_BOOL, .def = 1), P(FP_COLUMN, "column", T_INT, .def = -1), P(FP_INVERTED, "inverted", T_BOOL)};
static const PropDef fv_props[] = {P(FP_ROLE, "roleName", T_STR), P(FP_VALUE, "value", T_VAR, .set = fp_value)}, fr_props[] = {P(FP_ROLE, "roleName", T_STR), P(FP_VALUE, "minimum", T_VAR), P(FP_MAX, "maximum", T_VAR)}, fx_props[] = {P(FP_ROLE, "roleName", T_STR), P(FP_RE, "regExp", T_VAR)}, fc_props[] = {P(FP_FILTERS, "filters", T_LIST)};
#undef P
PART(t_sorter, "Sorter", NULL, SP_ROLE, so_props, METHODS(part_methods), .fl = TF_UNCREATABLE | TF_GAPS);
PART(t_role_sorter, "RoleSorter", &t_sorter, SP_ROLE + 1, sr_props, .fl = TF_GAPS);
PART(t_string_sorter, "StringSorter", &t_role_sorter, SP_NSLOTS, ss_props, .fl = TF_GAPS);
static TypeDef t_fn_sorter = {.name = "FunctionSorter", .module = "QtQml", .super = &t_sorter, .size = sizeof(Part), .nslots = SP_ROLE, .fl = TF_GAPS};
PART(t_filter, "Filter", NULL, FP_ROLE, fi_props, METHODS(part_methods), .fl = TF_UNCREATABLE | TF_GAPS);
PART(t_value_filter, "ValueFilter", &t_filter, FP_NSLOTS, fv_props, .fl = TF_GAPS);
PART(t_range_filter, "RangeFilter", &t_filter, FP_NSLOTS, fr_props, .fl = TF_GAPS);
PART(t_re_filter, "RegExpFilter", &t_filter, FP_NSLOTS, fx_props, .fl = TF_GAPS);
static TypeDef t_fn_filter = {.name = "FunctionFilter", .module = "QtQml", .super = &t_filter, .size = sizeof(Part), .nslots = FP_ROLE, .fl = TF_GAPS};
PART(t_all, "AllOfFilter", &t_filter, FP_NSLOTS, fc_props, .default_prop = "filters", .fl = TF_GAPS);
PART(t_any, "AnyOfFilter", &t_filter, FP_NSLOTS, fc_props, .default_prop = "filters", .fl = TF_GAPS);
static const PropDef px_props[] = {{PX_MODEL, "model", T_VAR, .changed = px_model}, {PX_DYNAMIC, "dynamicSortFilter", T_BOOL, .def = 1}, {PX_RECURSIVE, "recursiveFiltering", T_BOOL}, {PX_CHILDREN, "autoAcceptChildRows", T_BOOL}, {PX_SORTERS, "sorters", T_LIST, .changed = px_rules}, {PX_FILTERS, "filters", T_LIST, .changed = px_rules}};
static const MethodDef px_methods[] = {{"invalidate", px_invalidate, 0}, {"mapToSource", px_to_source, 1}, {"mapFromSource", px_from_source, 1}, {"index", ix_index, 2}, {"data", ix_data, 2}, {"match", ix_match, 5}, {"rowCount", ix_rows, 1}, {"columnCount", ix_columns, 1}, {"hasIndex", ix_has, 2}};
static TypeDef t_proxy = {.name = "SortFilterProxyModel", .module = "QtQml", .super = &t_rowmodel, .size = sizeof(Proxy), .nslots = PX_NSLOTS, PROPS(px_props), METHODS(px_methods), .init = px_init, .complete = px_complete, .destroy = px_destroy};

void reg_models_extra(void);
void reg_models_extra(void) {
	indexes_init();
	TypeDef* t[] = {&t_choice[0], &t_choice[1], &t_chooser[0], &t_chooser[1], &t_itemsel, &t_proxy, &t_role_sorter, &t_string_sorter, &t_fn_sorter, &t_value_filter, &t_range_filter, &t_re_filter, &t_fn_filter, &t_all, &t_any};
	row_write = px_write;
	for (int i = 0; i < LEN(t); i++) type_register(t[i]);
	row_choose = choose;
}
