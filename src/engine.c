#include "engine_int.h"
#include "loop.h"
#include <ctype.h>
#include <math.h>

JSRuntime* rt;
JSContext* js;
JSClassID cls_obj, cls_scope, cls_group, cls_anchor, cls_method, cls_signal, cls_color, cls_bind, cls_type;
Watch* cur_watch;

// ---- Atoms ------------------------------------------------------------------
// Member names are interned forever: shapes, scopes and caches compare plain integers.
static struct { JSAtom a; char* s; }* atab;
static int atab_cap, atab_n;
static int atab_slot(JSAtom a) {
	int i = (int) (a * 2654435761u >> 7) & (atab_cap - 1);
	while (atab[i].s && atab[i].a != a) i = (i + 1) & (atab_cap - 1);
	return i;
}
const char* atom_str(JSAtom a) {
	if (atab_n * 2 >= atab_cap) {
		typeof(atab) old = atab;
		int oc = atab_cap;
		atab_cap = oc ? oc * 2 : 1024;
		atab = xcalloc((size_t) atab_cap, sizeof *atab);
		for (int i = 0; i < oc; i++)
			if (old[i].s) atab[atab_slot(old[i].a)] = old[i];
		free(old);
	}
	int i = atab_slot(a);
	if (!atab[i].s) {
		const char* s = JS_AtomToCString(js, a);
		atab[i].a = JS_DupAtom(js, a);
		atab[i].s = xstrdup(s ? s : "");
		if (s) JS_FreeCString(js, s);
		else JS_FreeValue(js, JS_GetException(js));
		atab_n++;
	}
	return atab[i].s;
}
JSAtom atom_of(const char* s) {
	JSAtom a = JS_NewAtom(js, s);
	atom_str(a);
	JS_FreeAtom(js, a);
	return a;
}
bool atom_upper(JSAtom a) { return isupper((unsigned char) atom_str(a)[0]); }

// ---- Values -----------------------------------------------------------------
Val v_js(JSValue v) {
	Val r = {.t = T_VAR, .aux = (int32_t) JS_VALUE_GET_TAG(v)};
	memcpy(&r.raw, &v, sizeof r.raw); // JSValue is {8-byte union, tag}
	return r;
}
JSValue val_js(const Val* v) {
	JSValue r = JS_UNDEFINED;
	memcpy(&r, &v->raw, sizeof v->raw);
	r.tag = v->aux;
	return r;
}
_Static_assert(sizeof(JSValue) == 16 && offsetof(JSValue, tag) == 8, "expects the non-NaN-boxed JSValue layout");

static void list_free(ObjList* l) {
	if (!l) return;
	for (int i = 0; i < l->n; i++) obj_unref(l->d[i]);
	free(l->d);
	free(l);
}
Val val_dup(Val v) {
	switch (v.t) {
	case T_STR: case T_URL: str_ref(v.s); break;
	case T_VAR: JS_DupValue(js, val_js(&v)); break;
	case T_OBJ: case T_ANCHOR: obj_ref(v.o); break;
	case T_LIST: {
		ObjList* l = xcalloc(1, sizeof *l);
		for (int i = 0; v.l && i < v.l->n; i++) vec_push(l, obj_ref(v.l->d[i]));
		v.l = l;
		break;
	}
	}
	return v;
}
void val_free(Val* v) {
	switch (v->t) {
	case T_STR: case T_URL: str_unref(v->s); break;
	case T_VAR: JS_FreeValue(js, val_js(v)); break;
	case T_OBJ: case T_ANCHOR: obj_unref(v->o); break;
	case T_LIST: list_free(v->l); break;
	}
	v->raw = 0;
	v->t = T_NONE;
}
bool val_eq(const Val* a, const Val* b) {
	if (a->t != b->t) return false;
	switch (a->t) {
	case T_NONE: return true;
	case T_BOOL: return a->b == b->b;
	case T_INT: return a->i == b->i;
	case T_REAL: return a->d == b->d || (isnan(a->d) && isnan(b->d));
	case T_COLOR: return a->c == b->c;
	case T_STR: case T_URL: return str_eq(a->s, b->s);
	case T_OBJ: return a->o == b->o;
	case T_ANCHOR: return a->o == b->o && a->aux == b->aux;
	case T_VAR: {
		// Objects compare by identity but are still reported as changed by set_slot: they may be mutated.
		return JS_IsStrictEqual(js, val_js(a), val_js(b));
	}
	}
	return false;
}
double val_num(const Val* v) {
	switch (v->t) {
	case T_BOOL: return v->b;
	case T_INT: return v->i;
	case T_REAL: return v->d;
	case T_VAR: return js_num(val_js(v));
	}
	return NAN;
}

typedef struct { QObj* o; int edge; } AnchorRef;
JSValue val_to_js(const Val* v) {
	switch (v->t) {
	case T_BOOL: return JS_NewBool(js, v->b);
	case T_INT: return JS_NewInt32(js, v->i);
	case T_REAL: return JS_NewNumber(js, v->d);
	case T_STR: case T_URL: return js_strn(str_c(v->s), (size_t) str_len(v->s));
	case T_COLOR: return js_make_color(v->c);
	case T_VAR: {
		QObj* o = js_obj(val_js(v));
		if (!o && JS_GetClassID(val_js(v)) == cls_obj) return JS_NULL; // destroyed
		return JS_DupValue(js, val_js(v));
	}
	case T_OBJ: return obj_js(v->o);
	case T_LIST: {
		JSValue a = JS_NewArray(js);
		for (int i = 0, k = 0; v->l && i < v->l->n; i++)
			if (obj_alive(v->l->d[i])) JS_SetPropertyUint32(js, a, (uint32_t) k++, obj_js(v->l->d[i]));
		return a;
	}
	case T_ANCHOR: {
		if (!obj_alive(v->o)) return JS_UNDEFINED;
		AnchorRef* r = xmalloc(sizeof *r);
		*r = (AnchorRef) {obj_ref(v->o), v->aux};
		JSValue j = JS_NewObjectClass(js, cls_anchor);
		JS_SetOpaque(j, r);
		return j;
	}
	}
	return JS_UNDEFINED;
}

static int clamp_int(double d) { return isnan(d) ? 0 : d >= 2147483647.0 ? INT32_MAX : d <= -2147483648.0 ? INT32_MIN : (int) d; }
static bool js_to_real(JSValueConst j, double* d) {
	if (JS_IsNumber(j)) return JS_ToFloat64(js, d, j) == 0;
	if (JS_IsBool(j)) return *d = JS_VALUE_GET_BOOL(j), true;
	if (JS_IsString(j)) {
		char* s = js_cstr(j);
		char* e;
		*d = strtod(s, &e);
		bool ok = *s && !*e;
		free(s);
		return ok;
	}
	if (JS_IsDate(j)) {
		if (JS_ToFloat64(js, d, j) == 0) return true;
		JS_FreeValue(js, JS_GetException(js));
	}
	return false;
}
bool val_from_js(JSValueConst j, VType t, Doc* doc, Val* out) {
	*out = (Val) {.t = (uint8_t) t};
	switch (t) {
	case T_VAR: *out = v_js(JS_DupValue(js, j)); return true;
	case T_BOOL:
		if (JS_IsUndefined(j)) return false;
		out->b = JS_ToBool(js, j) > 0;
		return true;
	case T_INT: case T_REAL: {
		double d;
		if (JS_VALUE_GET_TAG(j) == JS_TAG_INT) d = JS_VALUE_GET_INT(j);
		else if (JS_IsNull(j) && t == T_REAL) d = 0;
		else if (!js_to_real(j, &d)) return false;
		if (t == T_INT) out->i = clamp_int(d);
		else out->d = d;
		return true;
	}
	case T_STR: case T_URL: {
		if (JS_IsUndefined(j)) return false;
		if (JS_IsNull(j)) return true;
		size_t n;
		const char* s = JS_ToCStringLen(js, &n, j);
		if (!s) {
			JS_FreeValue(js, JS_GetException(js));
			return false;
		}
		// A relative url refers to the document it is written in.
		if (t == T_URL && n && doc && s[0] != '/' && !strstr(s, ":")) {
			char* p = path_join(doc->dir, s);
			char* np = path_norm(p);
			char* u = xasprintf("file://%s", np);
			out->s = str_new(u);
			free(p);
			free(np);
			free(u);
		} else out->s = str_newn(s, n);
		JS_FreeCString(js, s);
		return true;
	}
	case T_COLOR: return js_to_color(j, &out->c);
	case T_OBJ:
		if (JS_IsNull(j) || JS_IsUndefined(j)) return true;
		out->o = obj_ref(js_obj(j));
		return out->o || JS_GetClassID(j) == cls_obj;
	case T_ANCHOR: {
		AnchorRef* r = JS_GetOpaque(j, cls_anchor);
		if (!r) return JS_IsNull(j) || JS_IsUndefined(j);
		out->o = obj_ref(r->o);
		out->aux = r->edge;
		return true;
	}
	case T_LIST: {
		out->l = xcalloc(1, sizeof(ObjList));
		QObj* one = js_obj(j);
		if (one) vec_push(out->l, obj_ref(one));
		else if (JS_IsArray(j)) {
			for (int i = 0, n = js_len(j); i < n; i++) {
				JSValue e = js_at(j, i);
				QObj* o = js_obj(e);
				if (o) vec_push(out->l, obj_ref(o));
				JS_FreeValue(js, e);
			}
		} else if (!JS_IsNull(j) && !JS_IsUndefined(j)) {
			val_free(out);
			return false;
		}
		return true;
	}
	default: return false;
	}
}

// ---- JS helpers ---------------------------------------------------------------
JSValue js_strn(const char* s, size_t n) { return JS_NewStringLen(js, s ? s : "", n); }
JSValue js_str(const char* s) { return js_strn(s, s ? strlen(s) : 0); }
char* js_cstr(JSValueConst v) {
	size_t n;
	const char* s = JS_ToCStringLen(js, &n, v);
	if (!s) {
		JS_FreeValue(js, JS_GetException(js));
		return xstrdup("");
	}
	char* r = xmalloc(n + 1);
	memcpy(r, s, n);
	r[n] = 0;
	JS_FreeCString(js, s);
	return r;
}
double js_num(JSValueConst v) {
	double d;
	return JS_IsNumber(v) && JS_ToFloat64(js, &d, v) == 0 ? d : NAN;
}
int js_int(JSValueConst v) { return clamp_int(js_num(v)); }
JSValue js_prop(JSValueConst o, const char* k) {
	if (!JS_IsObject(o)) return JS_UNDEFINED;
	JSValue v = JS_GetPropertyStr(js, o, k);
	if (JS_IsException(v)) {
		JS_FreeValue(js, JS_GetException(js));
		return JS_UNDEFINED;
	}
	return v;
}
double js_prop_num(JSValueConst o, const char* k, double def) {
	JSValue v = js_prop(o, k);
	double d = js_num(v);
	JS_FreeValue(js, v);
	return isnan(d) ? def : d;
}
char* js_prop_str(JSValueConst o, const char* k) {
	JSValue v = js_prop(o, k);
	char* s = JS_IsUndefined(v) || JS_IsNull(v) ? NULL : js_cstr(v);
	JS_FreeValue(js, v);
	return s;
}
void js_set(JSValueConst o, const char* k, JSValue v) { JS_SetPropertyStr(js, o, k, v); }
JSValue js_array(void) { return JS_NewArray(js); }
int js_len(JSValueConst a) {
	int64_t n = 0;
	if (!JS_IsObject(a) || JS_GetLength(js, a, &n) < 0) return 0;
	return n > INT32_MAX ? INT32_MAX : (int) n;
}
JSValue js_at(JSValueConst a, int i) {
	JSValue v = JS_GetPropertyUint32(js, a, (uint32_t) i);
	if (!JS_IsException(v)) return v;
	JS_FreeValue(js, JS_GetException(js));
	return JS_UNDEFINED;
}
void js_push(JSValueConst a, JSValue v) { JS_SetPropertyUint32(js, a, (uint32_t) js_len(a), v); }
JSValue js_json_parse(const char* s, size_t n) {
	char* z = xmalloc(n + 1); // the parser wants a terminator
	memcpy(z, s, n);
	z[n] = 0;
	JSValue v = JS_ParseJSON(js, z, n, "<json>");
	free(z);
	if (!JS_IsException(v)) return v;
	JS_FreeValue(js, JS_GetException(js));
	return JS_UNDEFINED;
}
JSValue js_bytes(const void* p, size_t n) { return JS_NewArrayBufferCopy(js, p, n); }
JSValue js_throw(const char* fmt, ...) {
	char b[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	return JS_ThrowTypeError(js, "%s", b);
}
void js_report(const char* where) {
	JSValue e = JS_GetException(js);
	char* msg = js_cstr(e);
	char* st = JS_IsObject(e) ? js_prop_str(e, "stack") : NULL;
	char loc[512] = "";
	// The first frame with a file name: "    at fn (/path/file.qml:12:3)"
	for (char* l = st; l && *l && !*loc;) {
		char* end = strchrnul(l, '\n');
		char* sl = memchr(l, '/', (size_t) (end - l));
		if (sl) {
			int n = (int) (end - sl);
			if (n && sl[n - 1] == ')') n--;
			snprintf(loc, sizeof loc, "%.*s", n, sl);
			char* c = strrchr(loc, ':'); // drop the column: rewriting shifts it
			if (c && strchr(loc, ':') != c) *c = 0;
		}
		l = *end ? end + 1 : end;
	}
	if (*loc) log_msg(LOG_WARN, "scene", "%s: %s", loc, msg);
	else log_msg(LOG_WARN, "scene", "%s%s%s", where ? where : "", where ? ": " : "", msg);
	free(msg);
	free(st);
	JS_FreeValue(js, e);
}
JSValue js_call_quiet(JSValueConst fn, JSValueConst self, int argc, JSValueConst* argv) {
	JS_UpdateStackTop(rt);
	return JS_Call(js, fn, self, argc, argv);
}
JSValue js_callv(JSValueConst fn, JSValueConst self, int argc, JSValueConst* argv) {
	JSValue r = js_call_quiet(fn, self, argc, argv);
	if (!JS_IsException(r)) return r;
	js_report(NULL);
	return JS_UNDEFINED;
}

// ---- Shapes -------------------------------------------------------------------
static void shape_rehash(Shape* s) {
	int cap = 8;
	while (cap < s->m.n * 2) cap *= 2;
	free(s->hash);
	s->hash = xcalloc((size_t) cap, sizeof *s->hash);
	s->hcap = cap;
	for (int i = 0; i < s->m.n; i++) {
		int h = (int) (s->m.d[i].name * 2654435761u >> 16) & (cap - 1);
		while (s->hash[h]) h = (h + 1) & (cap - 1);
		s->hash[h] = (uint16_t) (i + 1);
	}
}
const Mem* shape_find(const Shape* s, JSAtom a) {
	uint32_t h0 = a * 2654435761u >> 16;
	for (; s; s = s->super) {
		if (!s->m.n) continue;
		int h = (int) h0 & (s->hcap - 1);
		while (s->hash[h]) {
			const Mem* m = &s->m.d[s->hash[h] - 1];
			if (m->name == a) return m;
			h = (h + 1) & (s->hcap - 1);
		}
	}
	return NULL;
}
Mem* shape_add_mem(Shape* s, JSAtom name, MKind k, int idx) {
	Mem* e = NULL;
	for (int i = 0; i < s->m.n; i++)
		if (s->m.d[i].name == name) e = &s->m.d[i];
	if (!e) {
		Mem z = {.name = name};
		vec_push(&s->m, z);
		e = &s->m.d[s->m.n - 1];
		shape_rehash(s);
	}
	e->k = k;
	e->idx = idx;
	return e;
}
Shape* shape_new(const Shape* super, Doc* doc) {
	Shape* s = xcalloc(1, sizeof *s);
	s->super = super;
	s->doc = doc;
	if (super) {
		s->type = super->type;
		s->def = super->def;
		vec_grow(&s->slots, super->slots.n);
		if (super->slots.n) memcpy(s->slots.d, super->slots.d, sizeof(void*) * (size_t) super->slots.n);
		s->slots.n = super->slots.n;
		vec_grow(&s->sigs, super->sigs.n);
		if (super->sigs.n) memcpy(s->sigs.d, super->sigs.d, sizeof(void*) * (size_t) super->sigs.n);
		s->sigs.n = super->sigs.n;
	}
	return s;
}
static Group* group_own(Shape* s, const char* name) { // this shape's copy, extending the inherited one
	JSAtom a = atom_of(name);
	for (int i = 0; i < s->m.n; i++)
		if (s->m.d[i].name == a && s->m.d[i].k == K_GROUP) return s->m.d[i].grp;
	const Mem* old = shape_find(s, a);
	Group* g = xcalloc(1, sizeof *g);
	g->name = xstrdup(name);
	if (old && old->k == K_GROUP)
		for (int i = 0; i < old->grp->m.n; i++) vec_push(&g->m, old->grp->m.d[i]);
	shape_add_mem(s, a, K_GROUP, 0)->grp = g;
	return g;
}
static Group* subgroup(Group* g, const char* name) {
	JSAtom a = atom_of(name);
	for (int i = 0; i < g->m.n; i++)
		if (g->m.d[i].name == a && g->m.d[i].k == K_GROUP) return g->m.d[i].grp;
	Group* n = xcalloc(1, sizeof *n);
	n->name = xasprintf("%s.%s", g->name, name);
	Mem m = {.name = a, .k = K_GROUP, .grp = n};
	vec_push(&g->m, m);
	return n;
}
static void add_member(Shape* s, const char* name, Mem m) { // splits "a.b.c" into groups
	char buf[128];
	snprintf(buf, sizeof buf, "%s", name);
	char* save;
	char* part = strtok_r(buf, ".", &save);
	char* next = strtok_r(NULL, ".", &save);
	if (!next) {
		Mem* e = shape_add_mem(s, atom_of(part), m.k, m.idx);
		m.name = e->name;
		*e = m;
		return;
	}
	Group* g = group_own(s, part);
	while (part = next, next = strtok_r(NULL, ".", &save)) g = subgroup(g, part);
	m.name = atom_of(part);
	vec_push(&g->m, m);
}
SlotInfo* shape_add_prop(Shape* s, const char* name, VType t, unsigned fl) {
	SlotInfo* i = xcalloc(1, sizeof *i);
	i->cname = name;
	i->name = atom_of(name);
	i->t = t;
	i->fl = fl;
	Mem m = {.k = (int) t == T_ALIAS ? K_ALIAS : K_PROP, .idx = s->slots.n};
	vec_push(&s->slots, i);
	add_member(s, name, m);
	return i;
}
SigInfo* shape_add_sig(Shape* s, const char* name, const char* params) {
	SigInfo* i = xcalloc(1, sizeof *i);
	i->cname = name;
	i->name = atom_of(name);
	i->params = params;
	Mem m = {.k = K_SIGNAL, .idx = SIG_BASE + s->sigs.n, .sig = i};
	vec_push(&s->sigs, i);
	const Mem* same = shape_find(s, i->name); // MouseArea has both a property and a signal called `pressed`
	if (same && same->k == K_PROP) {
		char alt[128];
		snprintf(alt, sizeof alt, "%s()", name);
		add_member(s, alt, m);
	} else add_member(s, name, m);
	return i;
}

static Vec(TypeDef*) all_types;
void type_register(TypeDef* t) {
	if (t->shape) return;
	if (!t->super && t != &t_object) t->super = &t_object;
	if (t->super) type_register(t->super);
	Shape* s = shape_new(t->super ? t->super->shape : NULL, NULL);
	s->type = t;
	s->qml_name = t->name;
	int base = t->super ? t->super->nslots : 0;
	if (t->nslots < base) t->nslots = base;
	for (int slot = base; slot < t->nslots; slot++) { // tables may be in any order, but must cover every slot
		const PropDef* p = NULL;
		for (int i = 0; i < t->nprops && !p; i++)
			if (t->props[i].slot == slot) p = &t->props[i];
		static const PropDef unused = {.name = "$unused", .t = T_INT, .fl = PF_SILENT | PF_RO};
		if (!p && t->fl & TF_GAPS) p = &unused;
		if (!p) {
			err("type %s: slot %d has no property", t->name, slot);
			abort();
		}
		shape_add_prop(s, p->name, p->t, p->fl)->def = p;
	}
	for (int i = 0; i < t->nprops; i++) { // a second name for a slot ("rect.w", "rect.width")
		const PropDef* p = &t->props[i];
		if (p->slot < base || p->slot >= t->nslots) {
			err("type %s: property %s has slot %d, outside of %d..%d", t->name, p->name, p->slot, base, t->nslots - 1);
			abort();
		}
		for (int k = 0; k < i; k++)
			if (t->props[k].slot == p->slot) {
				add_member(s, p->name, (Mem) {.k = K_PROP, .idx = p->slot});
				break;
			}
	}
	t->first_sig = s->sigs.n;
	for (int i = 0; i < t->nsigs; i++) shape_add_sig(s, t->sigs[i].name, t->sigs[i].params);
	for (int i = 0; i < t->nmethods; i++) {
		Mem m = {.k = K_METHOD, .idx = i, .meth = &t->methods[i]};
		add_member(s, t->methods[i].name, m);
	}
	if (t->default_prop) s->def = atom_of(t->default_prop);
	t->shape = s;
	vec_push(&all_types, t);
	if (t->attached) type_register(t->attached);
}
Shape* type_shape(TypeDef* t) {
	if (!t->shape) type_register(t);
	return t->shape;
}
void enum_register(const char* module, const char* name, const EnumDef* e, int n) {
	TypeDef* t = xcalloc(1, sizeof *t);
	*t = (TypeDef) {.name = name, .module = module, .size = sizeof(QObj), .enums = e, .nenums = n,
	    .fl = TF_SINGLETON | TF_ENUM_TOSTRING | TF_UNCREATABLE};
	type_register(t);
}
TypeDef* type_find(const char* module, const char* name) {
	for (int i = 0; i < all_types.n; i++) {
		TypeDef* t = all_types.d[i];
		if (t->module && !strcmp(t->module, module) && !strcmp(t->name, name)) return t;
	}
	return NULL;
}
bool module_exists(const char* module) {
	for (int i = 0; i < all_types.n; i++)
		if (all_types.d[i]->module && !strcmp(all_types.d[i]->module, module)) return true;
	return false;
}
TypeDef* attached_type(JSAtom name) {
	const char* s = atom_str(name);
	for (int i = 0; i < all_types.n; i++)
		if (all_types.d[i]->attached && all_types.d[i]->module && !strcmp(all_types.d[i]->name, s)) return all_types.d[i];
	return NULL;
}

// ---- Object lifetime ------------------------------------------------------------
QObj* obj_ref(QObj* o) {
	if (o) o->refs++;
	return o;
}
static QObj* last_scope; // see js_caller
void obj_unref(QObj* o) {
	if (!o || --o->refs) return;
	if (o == last_scope) last_scope = NULL;
	free(o); // only headers of destroyed objects get here
}
JSValue list_new(QObj* o, int slot, JSValueConst from);
static void init_types(QObj* o, TypeDef* t) {
	if (t->super) init_types(o, t->super);
	if (t->init) t->init(o);
}
static void init_slots(QObj* o, int from) {
	const Shape* s = o->shape;
	for (int i = from; i < s->slots.n; i++) {
		const SlotInfo* si = s->slots.d[i];
		Val* v = &o->v[i];
		*v = (Val) {.t = (uint8_t) si->t};
		const PropDef* p = si->def;
		switch ((int) si->t) {
		case T_BOOL: v->b = p && p->def != 0; break;
		case T_INT: v->i = p ? (int) p->def : 0; break;
		case T_REAL: v->d = p ? p->def : 0; break;
		case T_COLOR: v->c = p ? (uint32_t) (int64_t) p->def : 0xff000000; break;
		case T_STR: case T_URL: v->s = p && p->sdef ? str_new(p->sdef) : NULL; break;
		case T_VAR: *v = v_js(si->js_list ? list_new(o, i, JS_UNDEFINED) : si->value > 0 ? value_blank(si->value - 1, o, i) : si->value ? js_blank(si->value == -1) : JS_UNDEFINED); break;
		}
	}
}
static void add_kid(QObj* p, QObj* o) {
	if (p->nkids == p->capkids) {
		p->capkids = p->capkids ? p->capkids * 2 : 4;
		p->kids = xrealloc(p->kids, sizeof(QObj*) * (size_t) p->capkids);
	}
	p->kids[p->nkids++] = o;
}
static void drop_kid(QObj* p, QObj* o) {
	for (int i = p->nkids - 1; i >= 0; i--)
		if (p->kids[i] == o) {
			memmove(&p->kids[i], &p->kids[i + 1], sizeof(QObj*) * (size_t) (p->nkids - i - 1));
			p->nkids--;
			return;
		}
}
typedef struct { QObj* o; Doc* d; } Orphan;
static Vec(Orphan) orphans;
bool engine_closing;
void orphan_add(QObj* o, Doc* d) {
	if (o->parent || o->fl & (OF_DEAD | OF_ORPHAN)) return;
	o->fl |= OF_ORPHAN;
	Orphan x = {obj_ref(o), d};
	vec_push(&orphans, x);
}
static void orphan_drop(QObj* o) {
	o->fl &= (uint16_t) ~OF_ORPHAN;
	for (int i = orphans.n - 1; i >= 0; i--)
		if (orphans.d[i].o == o) {
			vec_del(&orphans, i);
			obj_unref(o);
			return;
		}
}
void orphans_sweep(bool all) {
	for (int gen = 0, made = 0;; gen++) { // destroying them may make more
		Vec(Orphan) now = {0};
		int kept = 0;
		for (int i = 0; i < orphans.n; i++) {
			Orphan x = orphans.d[i];
			if (all || x.d->gone) {
				x.o->fl &= (uint16_t) ~OF_ORPHAN;
				vec_push(&now, x);
			} else orphans.d[kept++] = x;
		}
		orphans.n = kept;
		if (gen) made += now.n;
		if (all && (gen >= 100 || made > 10000)) engine_closing = true; // each may make several
		for (int i = 0; i < now.n; i++) {
			obj_destroy(now.d[i].o);
			obj_unref(now.d[i].o);
		}
		if (!now.n) break;
		vec_free(&now);
	}
	if (!orphans.n) vec_free(&orphans);
}
static int destroying; // how many obj_destroy() are running
static bool in_dying(const QObj* p) { // it or one of its owners is being destroyed
	if (!destroying) return obj_dying(p);
	while (p && !obj_dying(p)) p = p->parent;
	return p;
}
void obj_set_parent(QObj* o, QObj* parent) {
	if (o->parent == parent) return;
	if (parent && in_dying(parent)) { // the old owner keeps it
		if (!o->parent) obj_delete_later(o);
		return;
	}
	if (o->parent) drop_kid(o->parent, o);
	o->parent = parent;
	if (!parent) return;
	add_kid(parent, o);
	if (o->fl & OF_ORPHAN) orphan_drop(o);
}
QObj* obj_alloc(const Shape* s, QObj* parent) {
	QObj* o = xcalloc(1, MAX(s->type->size, sizeof(QObj)));
	o->shape = s;
	o->type = s->type;
	o->refs = 1;
	o->jsv = JS_UNDEFINED;
	o->v = xmalloc(sizeof(Val) * (size_t) s->slots.n);
	init_slots(o, 0);
	if (parent && in_dying(parent)) obj_delete_later(o); // too late to be destroyed with it
	else if (parent) {
		o->parent = parent;
		add_kid(parent, o);
	}
	init_types(o, o->type);
	return o;
}
static void complete_types(QObj* o, TypeDef* t) {
	if (t->super) complete_types(o, t->super);
	if (t->complete) t->complete(o);
}
void obj_complete(QObj* o) {
	if (o->fl & (OF_COMPLETE | OF_DEAD)) return;
	o->fl |= OF_COMPLETE;
	complete_types(o, o->type);
}
QObj* obj_new(TypeDef* t, QObj* parent) {
	QObj* o = obj_alloc(type_shape(t), parent);
	o->fl |= OF_DELEGATE;
	obj_complete(o);
	return o;
}
void obj_extend(QObj* o, const Shape* s, Ctx* ctx) {
	int from = o->shape->slots.n;
	if (s != o->shape) {
		o->v = xrealloc(o->v, sizeof(Val) * (size_t) MAX(s->slots.n, 1));
		if (o->deps) {
			o->deps = xrealloc(o->deps, sizeof(Dep*) * (size_t) s->slots.n);
			memset(o->deps + from, 0, sizeof(Dep*) * (size_t) (s->slots.n - from));
			for (int i = 0; i < from; i++)
				if (o->deps[i]) o->deps[i]->oprev = &o->deps[i];
		}
		o->shape = s;
		init_slots(o, from);
	}
	o->lv = xrealloc(o->lv, sizeof(Level) * (size_t) (o->nlv + 1));
	o->lv[o->nlv++] = (Level) {s, ctx_ref(ctx), JS_UNDEFINED};
}
bool obj_isa(const QObj* o, const TypeDef* t) {
	for (const TypeDef* k = o ? o->type : NULL; k; k = k->super)
		if (k == t) return true;
	return false;
}
Ctx* obj_ctx(QObj* o) { return o->nlv ? o->lv[o->nlv - 1].ctx : NULL; }

static void bind_free(Binding* b) {
	watch_clear(&b->w);
	b->dead = true;
	if (b->evaluating) return; // bind_eval finishes the job
	JS_FreeValue(js, b->fn);
	JS_FreeValue(js, b->scope);
	obj_unref(b->self);
	obj_unref(b->o);
	free(b);
}
static void hand_free(Handler* h) {
	JS_FreeValue(js, h->fn);
	JS_FreeValue(js, h->scope);
	obj_unref(h->owner);
	free(h);
}
static void destroy_types(QObj* o) {
	for (TypeDef* t = o->type; t; t = t->super)
		if (t->destroy) t->destroy(o);
}
static void sweep_handlers(QObj* o) {
	for (Handler** p = &o->hands; *p;) {
		Handler* h = *p;
		if (h->dead) {
			*p = h->next;
			hand_free(h);
		} else p = &h->next;
	}
}
extern int sig_destruction;
extern TypeDef t_component_att;
// A declared property (`property Item current`) turns null, and says so, when its object goes away.
typedef struct Guard { struct Guard* next; QObj* o; int slot; } Guard;
static QObj* held(const Val* v) { return v->t == T_OBJ ? v->o : v->t == T_VAR && v->aux == JS_TAG_OBJECT ? JS_GetOpaque(val_js(v), cls_obj) : NULL; }
static void guard_drop(QObj* target, const QObj* o, int slot) {
	if (!target) return;
	for (Guard** g = &target->guards; *g; g = &(*g)->next)
		if ((*g)->o == o && (*g)->slot == slot) {
			Guard* d = *g;
			*g = d->next;
			free(d);
			return;
		}
}
static void guard_add(QObj* target, QObj* o, int slot) {
	Guard* g = xmalloc(sizeof *g);
	*g = (Guard) {target->guards, o, slot};
	target->guards = g;
}
static void guards_fire(QObj* target) {
	while (target->guards) {
		Guard g = *target->guards;
		free(target->guards);
		target->guards = g.next;
		if (!obj_alive(g.o)) continue;
		Val old = g.o->v[g.slot];
		g.o->v[g.slot] = old.t == T_OBJ ? v_obj(NULL) : v_js(JS_NULL);
		const QObj* q = g.o;
		while (q && !(q->fl & OF_DESTROYING)) q = q->parent;
		if (!q) slot_notify(g.o, g.slot); // unless it is going away as well
		val_free(&old);
	}
}
static void destroy(QObj* o);
void obj_destroy(QObj* o) {
	if (!o || o->fl & (OF_DEAD | OF_DESTROYING)) return;
	obj_ref(o);
	destroying++;
	destroy(o);
	destroying--;
	if (o->fl & OF_ORPHAN) orphan_drop(o);
	guards_fire(o);
	obj_unref(o);
}
static void destroy(QObj* o) {
	if (!o || o->fl & (OF_DEAD | OF_DESTROYING)) return;
	o->fl |= OF_DESTROYING;
	if (o->att) {
		QObj* c = attached_get(o, &t_component, false);
		if (c) emit_name(c, "destruction", 0, NULL);
	}
	while (o->nkids) {
		QObj* k = o->kids[o->nkids - 1];
		obj_destroy(k);
		if (o->nkids && o->kids[o->nkids - 1] == k) o->nkids--; // was already being destroyed further up
	}
	destroy_types(o);
	if (o->parent) drop_kid(o->parent, o);
	o->parent = NULL;
	for (QObj* a = o->att; a;) {
		QObj* n = a->att_next;
		a->parent = NULL;
		obj_destroy(a);
		a = n;
	}
	o->att = NULL;
	while (o->binds) {
		Binding* b = o->binds;
		o->binds = b->next;
		bind_free(b);
	}
	for (Icept* i = o->icepts; i;) {
		Icept* n = i->next;
		obj_unref(i->by);
		free(i);
		i = n;
	}
	o->icepts = NULL;
	for (Handler* h = o->hands; h; h = h->next) h->dead = true;
	if (!o->emitting) sweep_handlers(o);
	o->fl |= OF_DEAD;
	if (o->deps) {
		for (int i = 0; i < o->shape->slots.n; i++)
			while (o->deps[i]) { // leave the watchers' lists intact: just unhook
				Dep* d = o->deps[i];
				o->deps[i] = d->onext;
				if (d->onext) d->onext->oprev = &o->deps[i];
				d->oprev = NULL;
				d->onext = NULL;
			}
		free(o->deps);
		o->deps = NULL;
	}
	for (int i = 0; i < o->shape->slots.n; i++) {
		if (o->v[i].t == T_ALIAS) {
			struct AliasRef { QObj* o; char* path; }* r = (void*) (uintptr_t) o->v[i].raw;
			if (r) {
				obj_unref(r->o);
				free(r->path);
				free(r);
			}
			o->v[i].t = T_NONE;
		} else {
			if (o->shape->slots.d[i]->qml) guard_drop(held(&o->v[i]), o, i);
			val_free(&o->v[i]);
		}
	}
	free(o->v);
	o->v = NULL;
	for (int i = 0; i < o->nlv; i++) {
		JS_FreeValue(js, o->lv[i].scope);
		if (o->lv[i].ctx && o->lv[i].ctx->root == o) ctx_drop_scripts(o->lv[i].ctx); // their functions hold the context
		ctx_unref(o->lv[i].ctx);
	}
	free(o->lv);
	o->lv = NULL;
	o->nlv = 0;
	free(o->kids);
	o->kids = NULL;
	JSValue j = o->jsv;
	o->jsv = JS_UNDEFINED;
	JS_FreeValue(js, j);
	obj_unref(o);
}
static void run_delete(void* ud) {
	QObj* o = ud;
	obj_destroy(o);
	obj_unref(o);
}
void obj_delete_later(QObj* o) {
	if (!o || o->fl & (OF_DEAD | OF_DOOMED)) return;
	o->fl |= OF_DOOMED;
	loop_defer(run_delete, obj_ref(o));
}

JSValue obj_js(QObj* o) {
	if (!obj_alive(o)) return JS_NULL;
	if (JS_IsUndefined(o->jsv)) {
		o->jsv = JS_NewObjectClass(js, cls_obj);
		JS_SetOpaque(o->jsv, obj_ref(o));
	}
	return JS_DupValue(js, o->jsv);
}
QObj* js_obj(JSValueConst v) {
	QObj* o = JS_GetOpaque(v, cls_obj);
	if (!o && JS_GetClassID(v) == cls_type) o = type_instance(v);
	return obj_alive(o) ? o : NULL;
}

static Vec(struct { TypeDef* t; QObj* o; }) singles;
QObj* singleton(TypeDef* t) {
	for (int i = 0; i < singles.n; i++)
		if (singles.d[i].t == t) return singles.d[i].o;
	QObj* o = obj_alloc(type_shape(t), NULL);
	typeof(*singles.d) e = {t, o};
	vec_push(&singles, e); // before completing: init code may refer back to it
	obj_complete(o);
	return o;
}
QObj* attached_get(QObj* o, TypeDef* t, bool create) {
	TypeDef* a = t->attached;
	if (!a) return NULL;
	for (QObj* k = o->att; k; k = k->att_next)
		if (k->type == a) return k;
	if (!create || o->fl & OF_DEAD) return NULL;
	QObj* k = obj_alloc(type_shape(a), NULL);
	k->parent = o; // linked through att, not kids
	k->att_next = o->att;
	o->att = k;
	obj_complete(k);
	return k;
}

// ---- Contexts -----------------------------------------------------------------
Ctx* ctx_new(Ctx* parent, Doc* doc) {
	Ctx* c = xcalloc(1, sizeof *c);
	c->refs = 1;
	c->parent = ctx_ref(parent);
	c->doc = doc;
	return c;
}
Ctx* ctx_ref(Ctx* c) {
	if (c) c->refs++;
	return c;
}
void ctx_drop_scripts(Ctx* c) {
	typeof(c->scripts) l = c->scripts;
	memset(&c->scripts, 0, sizeof c->scripts);
	for (int i = 0; i < l.n; i++) JS_FreeValue(js, l.d[i].ns);
	vec_free(&l);
}
void ctx_unref(Ctx* c) {
	if (!c || --c->refs) return;
	ctx_drop_scripts(c);
	obj_unref(c->root);
	obj_unref(c->vars);
	for (int i = 0; i < c->ids.n; i++) obj_unref(c->ids.d[i].o);
	vec_free(&c->ids);
	ctx_unref(c->parent);
	free(c);
}
void ctx_set_root(Ctx* c, QObj* o) {
	obj_unref(c->root);
	c->root = obj_ref(o);
}
void ctx_set_vars(Ctx* c, QObj* o) {
	obj_unref(c->vars);
	c->vars = obj_ref(o);
}
void ctx_add_id(Ctx* c, JSAtom name, QObj* o) {
	typeof(*c->ids.d) e = {name, obj_ref(o)};
	vec_push(&c->ids, e);
}
QObj* ctx_id(Ctx* c, JSAtom name) {
	for (int i = 0; i < c->ids.n; i++)
		if (c->ids.d[i].name == name) return c->ids.d[i].o;
	return NULL;
}

// ---- Dependencies ---------------------------------------------------------------
static Dep* dep_pool;
static void dep_unlink(Dep* d) {
	if (d->oprev) {
		*d->oprev = d->onext;
		if (d->onext) d->onext->oprev = d->oprev;
	}
}
static void dep_add(Dep** head, Watch* w) {
	for (Dep* d = *head; d; d = d->onext) // most lists are short and repeats are adjacent
		if (d->w == w) return;
	Dep* d = dep_pool;
	if (d) dep_pool = d->wnext;
	else d = xmalloc(sizeof *d);
	*d = (Dep) {*head, head, w->deps, w};
	if (d->onext) d->onext->oprev = &d->onext;
	*head = d;
	w->deps = d;
}
void watch_add(Watch* w, QObj* o, int slot) {
	if (!obj_alive(o) || slot < 0) return;
	if (!o->deps) o->deps = xcalloc((size_t) o->shape->slots.n, sizeof(Dep*));
	dep_add(&o->deps[slot], w);
}
static Vec(Watch*) queue;
static int qhead;
static void watch_unlink(Watch* w) {
	for (Dep* d = w->deps; d;) {
		Dep* n = d->wnext;
		dep_unlink(d);
		d->wnext = dep_pool;
		dep_pool = d;
		d = n;
	}
	w->deps = NULL;
}
void watch_clear(Watch* w) {
	watch_unlink(w);
	if (w->queued)
		for (int i = qhead; i < queue.n; i++)
			if (queue.d[i] == w) queue.d[i] = NULL;
	w->queued = false;
}
static void track(QObj* o, int slot) {
	if (cur_watch) watch_add(cur_watch, o, slot);
}

// Changed slots queue their watchers; the outermost change drains the queue. Reading a slot whose
// binding is still queued evaluates it on the spot, so nobody observes a stale value.
static bool draining;
static uint32_t epoch;
static void drain(void) {
	if (draining) return;
	draining = true;
	epoch++;
	while (qhead < queue.n) {
		Watch* w = queue.d[qhead++];
		if (!w || !w->queued) continue;
		w->queued = false;
		w->fn(w, NULL, -1);
	}
	queue.n = qhead = 0;
	draining = false;
}

static void run_binding_watch(Watch* w, QObj* o, int slot) {
	Binding* b = (Binding*) w;
	if (b->epoch != epoch) b->epoch = epoch, b->evals = 0;
	if (++b->evals <= 200) bind_eval(b); // counted here alone: a handler may well change and read a value more often than that
	else if (b->evals == 201)
		warn("%s: Binding loop detected for property \"%s\"", b->doc ? b->doc->path : b->o->type->name, b->slot >= 0 ? slot_info(b->o, b->slot)->cname : b->grp->name);
}

const SlotInfo* slot_info(const QObj* o, int slot) { return o->shape->slots.d[slot]; }
VType slot_type(const QObj* o, int slot) { return slot_info(o, slot)->t; }

static void settle_binding(QObj* o, int slot) { // evaluate a pending/queued binding before a read
	for (Binding* b = o->binds; b; b = b->next)
		if ((b->pending || b->w.queued) && !b->evaluating && !b->held) {
			bool hit = b->slot == slot;
			if (b->grp)
				for (int i = 0; i < b->grp->m.n && !hit; i++) hit = b->grp->m.d[i].k == K_PROP && b->grp->m.d[i].idx == slot;
			if (hit) {
				bind_eval(b);
				return;
			}
		}
}

// A handler of a whole group runs once for members that change together.
static int group_hold;
static Vec(struct { QObj* o; int key; }) group_due;
static bool group_heard(const QObj* o) {
	const Handler* h = o->hands;
	while (h && h->key < GRP_BASE) h = h->next;
	return h;
}
static void group_changed(QObj* o, JSAtom slot_name) {
	if (!group_heard(o)) return;
	const char *name = atom_str(slot_name), *dot = strchr(name, '.');
	if (!dot || dot - name > 60) return;
	char b[64];
	snprintf(b, sizeof b, "%.*s", (int) (dot - name), name);
	int key = GRP_BASE | (int) atom_of(b);
	if (!group_hold) return emit(o, key, 0, NULL);
	for (int i = 0; i < group_due.n; i++)
		if (group_due.d[i].o == o && group_due.d[i].key == key) return;
	typeof(*group_due.d) x = {obj_ref(o), key};
	vec_push(&group_due, x);
}
void group_begin(void) { group_hold++; }
void group_end(void) {
	if (--group_hold) return;
	typeof(group_due) l = group_due; // handlers may start over
	memset(&group_due, 0, sizeof group_due);
	for (int i = 0; i < l.n; i++) {
		emit(l.d[i].o, l.d[i].key, 0, NULL);
		obj_unref(l.d[i].o);
	}
	vec_free(&l);
}
void slot_notify(QObj* o, int slot) {
	const SlotInfo* si = slot_info(o, slot);
	if (si->def && si->def->changed) {
		si->def->changed(o, slot);
		if (o->fl & OF_DEAD) return;
	}
	if (si->fl & PF_SILENT) return;
	if (o->deps && o->deps[slot]) {
		for (Dep* d = o->deps[slot]; d; d = d->onext)
			if (!d->w->queued) {
				if (d->w->is_binding && ((Binding*) d->w)->evaluating) continue;
				d->w->queued = true;
				vec_push(&queue, d->w);
			}
		drain();
	}
	if (o->hands && !(o->fl & OF_DEAD)) {
		obj_ref(o);
		emit(o, slot, 0, NULL);
		group_changed(o, si->name);
		obj_unref(o);
	}
}
static void store_owned(QObj* o, int slot, Val v) {
	Val old = o->v[slot];
	o->v[slot] = v;
	val_free(&old);
}
void slot_store(QObj* o, int slot, Val v) {
	if (v.t == T_OBJ) obj_ref(v.o);
	store_owned(o, slot, v);
}
// `property list<T>`: the slot keeps an array of its own that knows where it lives, so push() and friends notify.
typedef struct { QObj* o; int slot; } ListRef; // like SignalRef
static JSAtom at_home;
static JSValue list_proto;
static JSValue ref_wrap(QObj* o, int slot);
JSValue list_new(QObj* o, int slot, JSValueConst from) {
	JSValue a = JS_NewArray(js);
	int64_t n = 0;
	if (JS_IsArray(from)) JS_GetLength(js, from, &n);
	for (int64_t i = 0; i < n; i++) JS_SetPropertyInt64(js, a, i, JS_GetPropertyInt64(js, from, i));
	JS_SetPrototype(js, a, list_proto);
	JS_DefinePropertyValue(js, a, at_home, ref_wrap(o, slot), 0);
	return a;
}
static JSValue list_method(JSContext* c, JSValueConst self, int argc, JSValueConst* argv, int magic, JSValueConst* data) {
	JSValue r = JS_Call(js, data[0], self, argc, argv);
	JSValue h = JS_GetProperty(js, self, at_home);
	ListRef* l = JS_GetOpaque(h, cls_signal);
	if (!JS_IsException(r) && l && obj_alive(l->o)) {
		const Val* v = &l->o->v[l->slot];
		if (v->t == T_VAR && JS_IsStrictEqual(js, val_js(v), self)) slot_notify(l->o, l->slot);
	}
	JS_FreeValue(js, h);
	return r;
}
static void list_setup(JSValueConst global) {
	static const char* names[] = {"push", "pop", "shift", "unshift", "splice", "sort", "reverse", "fill", "copyWithin"};
	JSValue A = JS_GetPropertyStr(js, global, "Array");
	JSValue base = JS_GetPropertyStr(js, A, "prototype");
	list_proto = JS_NewObjectProto(js, base);
	at_home = JS_NewAtom(js, "__home");
	for (int i = 0; i < LEN(names); i++) {
		JSValue f = JS_GetPropertyStr(js, base, names[i]);
		JS_DefinePropertyValueStr(js, list_proto, names[i], JS_NewCFunctionData(js, list_method, 1, 0, 1, (JSValueConst*) &f), JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
		JS_FreeValue(js, f);
	}
	JS_FreeValue(js, base);
	JS_FreeValue(js, A);
}
static bool is_heap_js(const Val* v) { return v->t == T_VAR && v->aux == JS_TAG_OBJECT; }

static bool set_slot_one(QObj* o, int slot, Val v, int how);
bool set_slot(QObj* o, int slot, Val v, int how) { // takes v
	if (!group_heard(o)) return set_slot_one(o, slot, v, how);
	group_begin(); // `font.bold` also changes `font.weight`
	bool ok = set_slot_one(o, slot, v, how);
	group_end();
	return ok;
}
static bool set_slot_one(QObj* o, int slot, Val v, int how) {
	if (o->fl & OF_DEAD) {
		val_free(&v);
		return false;
	}
	const SlotInfo* si = slot_info(o, slot);
	if ((int) si->t == T_ALIAS) {
		Target t = {.o = o, .m = shape_find(o->shape, si->name)};
		bool ok = target_settle(&t) && t.m && t.m->k == K_PROP;
		if (ok) return set_slot(t.o, t.m->idx, v, how);
		val_free(&v);
		return false;
	}
	if (v.t != si->t) { // C callers may pass a compatible type
		Val c;
		JSValue j = val_to_js(&v);
		bool ok = val_from_js(j, si->t, NULL, &c);
		JS_FreeValue(js, j);
		val_free(&v);
		if (!ok) return false;
		v = c;
	}
	if (si->js_list && !(is_heap_js(&v) && is_heap_js(&o->v[slot]) && JS_IsStrictEqual(js, val_js(&v), val_js(&o->v[slot])))) {
		JSValue a = list_new(o, slot, val_js(&v));
		val_free(&v);
		v = v_js(a);
	}
	if (si->value > 0 && !value_lives(val_js(&v), o, slot)) {
		JSValue a = value_adopt(si->value - 1, val_js(&v), o, slot);
		val_free(&v);
		if (JS_IsException(a)) return false;
		v = v_js(a);
	} else if (!si->value && is_heap_js(&v) && value_homed(val_js(&v))) { // a copy, not the place it came from
		JSValue a = value_adopt(-1, val_js(&v), NULL, 0);
		val_free(&v);
		v = v_js(a);
	}
	if (o->icepts && !(how & SET_DIRECT) && (o->fl & OF_COMPLETE))
		for (Icept* i = o->icepts; i; i = i->next)
			if (i->slot == slot && i->fn(i->by, o, slot, &v)) {
				val_free(&v);
				return true;
			}
	if (si->def && si->def->set) {
		bool ok = si->def->set(o, slot, &v);
		val_free(&v);
		return ok;
	}
	if (si->value > 0 ? value_equal(js, val_js(&o->v[slot]), val_js(&v)) : val_eq(&o->v[slot], &v) && !is_heap_js(&v)) {
		val_free(&v);
		return true;
	}
	if (si->qml && (v.t == T_OBJ || v.t == T_VAR)) {
		QObj* now = held(&v);
		guard_drop(held(&o->v[slot]), o, slot);
		if (now) guard_add(now, o, slot);
	}
	store_owned(o, slot, v);
	slot_notify(o, slot);
	return true;
}
void set_val(QObj* o, int slot, Val v) {
	if (v.t == T_OBJ) obj_ref(v.o); // C callers keep their own reference
	set_slot(o, slot, v, 0);
}
bool set_slot_js(QObj* o, int slot, JSValueConst j, bool from_qml) {
	if (from_qml) {
		Target t = {.o = o, .m = shape_find(o->shape, slot_info(o, slot)->name)};
		if (t.m && t.m->idx == slot) {
			if (target_write(&t, j)) return true;
			js_report(slot_info(o, slot)->cname);
			return false;
		}
	}
	Val v;
	Ctx* c = obj_ctx(o);
	if (!val_from_js(j, slot_type(o, slot), c ? c->doc : NULL, &v)) return false;
	return set_slot(o, slot, v, 0);
}
const Val* slot_get(QObj* o, int slot) {
	static const Val none = {0};
	if (o->fl & OF_DEAD) return &none;
	if (o->binds) settle_binding(o, slot);
	const SlotInfo* si = slot_info(o, slot);
	if ((int) si->t == T_ALIAS) {
		Target t = {.o = o, .m = shape_find(o->shape, si->name)};
		if (target_settle(&t) && t.m && t.m->k == K_PROP) return slot_get(t.o, t.m->idx);
		return &none;
	}
	if (si->def && si->def->refresh) si->def->refresh(o, slot);
	track(o, slot);
	return &o->v[slot];
}
QObj* slot_obj(QObj* o, int slot) {
	QObj* t = o->v[slot].o;
	return obj_alive(t) ? t : NULL;
}
int slot_find(const QObj* o, const char* name) {
	Target t = {.o = (QObj*) o};
	char buf[128];
	snprintf(buf, sizeof buf, "%s", name);
	char* save;
	for (char* p = strtok_r(buf, ".", &save); p; p = strtok_r(NULL, ".", &save)) {
		if (t.m && t.m->k == K_PROP) return -1; // would leave this object
		if (!target_step(&t, atom_of(p))) return -1;
	}
	return t.o == o && t.m && (t.m->k == K_PROP || t.m->k == K_ALIAS) ? t.m->idx : -1;
}

static int list_len(const ObjList* l) { return l ? l->n : 0; }
void list_insert(QObj* o, int slot, int at, QObj* child) {
	Val* v = &o->v[slot];
	if (!v->l) v->l = xcalloc(1, sizeof(ObjList));
	vec_ins(v->l, CLAMP(at, 0, v->l->n), obj_ref(child));
	slot_notify(o, slot);
}
void list_append(QObj* o, int slot, QObj* child) {
	const SlotInfo* si = slot_info(o, slot);
	if (si->def && si->def->append) si->def->append(o, slot, child);
	else list_insert(o, slot, list_len(o->v[slot].l), child);
}
void list_remove(QObj* o, int slot, QObj* child) {
	ObjList* l = o->v[slot].l;
	for (int i = 0; l && i < l->n; i++)
		if (l->d[i] == child) {
			vec_del(l, i);
			obj_unref(child);
			slot_notify(o, slot);
			return;
		}
}

// ---- Member access --------------------------------------------------------------
typedef struct AliasRef { QObj* o; char* path; } AliasRef;
void alias_init(QObj* o, int slot, QObj* target, const char* path) {
	AliasRef* r = xmalloc(sizeof *r);
	*r = (AliasRef) {obj_ref(target), path ? xstrdup(path) : NULL};
	o->v[slot].raw = (uint64_t) (uintptr_t) r;
	o->v[slot].t = T_ALIAS;
}
bool target_step(Target* t, JSAtom a) {
	if (t->g) {
		for (int i = 0; i < t->g->m.n; i++)
			if (t->g->m.d[i].name == a) {
				t->m = &t->g->m.d[i];
				t->g = t->m->k == K_GROUP ? t->m->grp : NULL;
				if (t->g) t->m = NULL;
				return true;
			}
		return false;
	}
	if (t->m) { // through an object-valued member
		if (!target_settle(t)) return false;
		if (t->g || !t->m) return target_step(t, a);
		if (t->m->k != K_PROP) return false;
		const Val* v = slot_get(t->o, t->m->idx);
		QObj* n = v->t == T_OBJ ? v->o : v->t == T_VAR ? js_obj(val_js(v)) : NULL;
		if (!obj_alive(n)) return false;
		*t = (Target) {.o = n};
	}
	if (!obj_alive(t->o)) return false;
	const Mem* m = shape_find(t->o->shape, a);
	if (!m) {
		TypeDef* at = atom_upper(a) ? attached_type(a) : NULL;
		QObj* k = at ? attached_get(t->o, at, true) : NULL;
		if (!k) return false;
		*t = (Target) {.o = k};
		return true;
	}
	t->m = m;
	if (m->k == K_GROUP) {
		t->g = m->grp;
		t->m = NULL;
	}
	return true;
}
bool target_path(Target* t, const char* dotted) {
	char buf[256];
	snprintf(buf, sizeof buf, "%s", dotted);
	char* save;
	for (char* p = strtok_r(buf, ".", &save); p; p = strtok_r(NULL, ".", &save))
		if (!target_step(t, atom_of(p))) return false;
	return true;
}
bool target_settle(Target* t) {
	for (int guard = 0; t->m && t->m->k == K_ALIAS; guard++) {
		AliasRef* r = t->o->v[t->m->idx].t == T_ALIAS ? (void*) (uintptr_t) t->o->v[t->m->idx].raw : NULL;
		if (guard > 32 || !r || !obj_alive(r->o)) return false;
		*t = (Target) {.o = r->o};
		if (r->path && !target_path(t, r->path)) return false;
	}
	return true;
}

typedef struct { QObj* o; Group* g; } GroupRef;
typedef struct { QObj* o; const MethodDef* m; } MethodRef;
typedef struct { QObj* o; int key; } SignalRef;
static JSValue wrap(JSClassID id, const void* p, size_t n, QObj* o) {
	void* c = xmalloc(n);
	memcpy(c, p, n);
	obj_ref(o);
	JSValue v = JS_NewObjectClass(js, id);
	JS_SetOpaque(v, c);
	return v;
}
static JSValue ref_wrap(QObj* o, int slot) { return wrap(cls_signal, &(ListRef) {o, slot}, sizeof(ListRef), o); }
static JSValue make_func(QObj* o, const Mem* m) { // closure over the scope of the level that declares it
	Val* cache = &o->v[m->idx];
	if (cache->t == T_VAR && cache->aux != JS_TAG_UNDEFINED) return JS_DupValue(js, val_js(cache));
	for (int i = 0; i < o->nlv; i++) { // from the bottom: `Foo {}` adds a level with the very same shape
		const Shape* s = o->lv[i].shape;
		if (m < s->m.d || m >= s->m.d + s->m.n) continue;
		JSValueConst sc = obj_scope(o, o->lv[i].ctx);
		JSValue f = js_callv(s->doc->fns[m->fn], JS_UNDEFINED, 1, &sc);
		slot_store(o, m->idx, v_js(JS_DupValue(js, f)));
		return f;
	}
	return JS_UNDEFINED;
}
JSValue mem_read(QObj* o, const Mem* m) {
	switch (m->k) {
	case K_PROP: {
		const PropDef* p = slot_info(o, m->idx)->def;
		if (p && p->js_get) {
			if (o->binds) settle_binding(o, m->idx);
			track(o, m->idx);
			return p->js_get(o, m->idx);
		}
		return val_to_js(slot_get(o, m->idx));
	}
	case K_ALIAS: {
		Target t = {.o = o, .m = m};
		return target_settle(&t) ? target_read(&t) : JS_UNDEFINED;
	}
	case K_GROUP: return wrap(cls_group, &(GroupRef) {o, m->grp}, sizeof(GroupRef), o);
	case K_METHOD: return wrap(cls_method, &(MethodRef) {o, m->meth}, sizeof(MethodRef), o);
	case K_SIGNAL: return wrap(cls_signal, &(SignalRef) {o, m->idx}, sizeof(SignalRef), o);
	case K_FUNC: return make_func(o, m);
	}
	return JS_UNDEFINED;
}
JSValue target_read(const Target* t) {
	if (t->g) return wrap(cls_group, &(GroupRef) {t->o, t->g}, sizeof(GroupRef), t->o);
	if (!t->m) return obj_js(t->o);
	return mem_read(t->o, t->m);
}
bool group_assign(QObj* o, Group* g, JSValueConst v) {
	if (!JS_IsObject(v)) return JS_IsUndefined(v) || JS_IsNull(v);
	bool ok = true;
	group_begin();
	for (int i = 0; ok && i < g->m.n; i++) {
		const Mem* m = &g->m.d[i];
		JSValue e = JS_GetProperty(js, v, m->name);
		if (JS_IsException(e)) {
			ok = false;
			break;
		}
		if (!JS_IsUndefined(e)) {
			Val x;
			if (m->k == K_GROUP) group_assign(o, m->grp, e);
			else if (m->k == K_PROP && !(slot_info(o, m->idx)->fl & PF_RO) && val_from_js(e, slot_type(o, m->idx), NULL, &x))
				set_slot(o, m->idx, x, SET_QML);
		}
		JS_FreeValue(js, e);
	}
	group_end();
	return ok;
}
static const char* js_desc(JSValueConst v) {
	static char b[64];
	if (JS_IsUndefined(v)) return "[undefined]";
	if (JS_IsNull(v)) return "null";
	char* s = js_cstr(v);
	snprintf(b, sizeof b, "%s", s);
	free(s);
	return b;
}
static const char* tname(VType t) {
	static const char* n[] = {"void", "bool", "int", "double", "QString", "QUrl", "QColor", "var", "QObject*", "list", "anchor line"};
	return (int) t < LEN(n) ? n[t] : "alias";
}
static bool store_js(QObj* o, int slot, JSValueConst v, Doc* doc) { // convert + store; throws
	const SlotInfo* si = slot_info(o, slot);
	Val x;
	if (JS_IsUndefined(v) && si->fl & PF_RESET) {
		if (si->def->set) return si->def->set(o, slot, NULL);
	}
	if (si->t == T_LIST) { // replace the contents through `append` so parents update
		if (!val_from_js(v, T_LIST, doc, &x)) goto bad;
		if (!(si->def && si->def->append)) {
			store_owned(o, slot, x);
			slot_notify(o, slot);
			return true;
		}
		for (int i = 0; i < x.l->n; i++) list_append(o, slot, x.l->d[i]);
		val_free(&x);
		return true;
	}
	if (!val_from_js(v, si->t, doc, &x)) goto bad;
	if (si->value > 0) {
		if (set_slot(o, slot, x, SET_QML) || !obj_alive(o)) return true;
		goto bad;
	}
	set_slot(o, slot, x, SET_QML);
	return true;
bad:
	js_throw("Unable to assign %s to %s \"%s\"", js_desc(v), tname(si->t), si->cname);
	return false;
}
bool target_write(const Target* t0, JSValueConst v) {
	Target t = *t0;
	if (!target_settle(&t)) return js_throw("alias target is gone"), false;
	JSValue* bf = JS_GetOpaque(v, cls_bind);
	if (t.g) {
		bind_remove(t.o, -1, t.g);
		if (bf) {
			bind_eval(bind_new(t.o, -1, t.g, JS_DupValue(js, *bf), JS_UNDEFINED, t.o, NULL, true));
			return true;
		}
		return group_assign(t.o, t.g, v);
	}
	if (!t.m || t.m->k != K_PROP) return js_throw("Cannot assign to %s", t.m ? atom_str(t.m->name) : "an object"), false;
	const SlotInfo* si = slot_info(t.o, t.m->idx);
	if (si->fl & PF_RO) return js_throw("Cannot assign to read-only property \"%s\"", si->cname), false;
	bind_remove(t.o, t.m->idx, NULL);
	if (bf) {
		bind_eval(bind_new(t.o, t.m->idx, NULL, JS_DupValue(js, *bf), JS_UNDEFINED, t.o, NULL, true));
		return true;
	}
	Ctx* c = obj_ctx(t.o);
	return store_js(t.o, t.m->idx, v, c ? c->doc : NULL);
}
JSValue obj_get(QObj* o, const char* name) {
	Target t = {.o = o};
	return obj_alive(o) && target_path(&t, name) ? target_read(&t) : JS_UNDEFINED;
}
bool obj_set(QObj* o, const char* name, JSValue v) {
	Target t = {.o = o};
	bool ok = obj_alive(o) && target_path(&t, name);
	if (!ok) warn("%s has no property \"%s\"", obj_alive(o) ? o->type->name : "null", name);
	else if (!(ok = target_write(&t, v))) js_report(name);
	JS_FreeValue(js, v);
	return ok;
}

// ---- Bindings ------------------------------------------------------------------
Binding* bind_new(QObj* o, int slot, Group* g, JSValue fn, JSValueConst scope, QObj* self, Doc* doc, bool plain) {
	Binding* b = xcalloc(1, sizeof *b);
	b->w.fn = run_binding_watch;
	b->w.is_binding = true;
	b->o = obj_ref(o);
	b->slot = slot;
	b->grp = g;
	b->fn = fn;
	b->scope = JS_DupValue(js, scope);
	b->self = obj_ref(self);
	b->doc = doc;
	b->plain_fn = plain;
	b->pending = true;
	b->next = o->binds;
	o->binds = b;
	return b;
}
void bind_remove(QObj* o, int slot, Group* g) {
	for (Binding** p = &o->binds; *p;) {
		Binding* b = *p;
		if ((slot >= 0 && b->slot == slot) || (g && b->grp == g)) {
			*p = b->next;
			bind_free(b);
		} else p = &b->next;
	}
}
Binding* bind_take(QObj* o, int slot) { // detach without freeing, for Binding { restoreMode }
	for (Binding** p = &o->binds; *p; p = &(*p)->next)
		if ((*p)->slot == slot && !(*p)->evaluating) {
			Binding* b = *p;
			*p = b->next;
			b->next = NULL;
			watch_clear(&b->w);
			return b;
		}
	return NULL;
}
void bind_put(QObj* o, Binding* b) {
	b->next = o->binds;
	o->binds = b;
	b->pending = true;
	bind_eval(b);
}
void bind_drop(Binding* b) { bind_free(b); }
bool slot_has_binding(const QObj* o, int slot) {
	for (Binding* b = o->binds; b; b = b->next)
		if (b->slot == slot) return true;
	return false;
}
void bind_eval(Binding* b) {
	if (b->evaluating || b->dead) return;
	b->pending = false;
	if (b->w.queued) b->w.queued = false; // the queue entry becomes a no-op
	watch_unlink(&b->w);
	Watch* save = cur_watch;
	cur_watch = &b->w;
	b->evaluating = true;
	JSValue self = obj_js(b->self);
	JSValueConst sc = b->scope;
	JSValue r = js_call_quiet(b->fn, self, b->plain_fn ? 0 : 1, &sc);
	JS_FreeValue(js, self);
	cur_watch = NULL; // storing the result must not add dependencies
	if (JS_IsException(r)) js_report(NULL);
	else if (!b->dead && obj_alive(b->o)) {
		bool ok = b->grp ? (cur_watch = &b->w, group_assign(b->o, b->grp, r)) : store_js(b->o, b->slot, r, b->doc);
		cur_watch = NULL;
		if (!ok) {
			JSValue e = JS_GetException(js);
			char* m = js_cstr(e);
			log_msg(LOG_WARN, "scene", "%s: %s", b->doc ? b->doc->path : "", m);
			free(m);
			JS_FreeValue(js, e);
		}
	}
	JS_FreeValue(js, r);
	cur_watch = save;
	b->evaluating = false;
	if (b->dead) bind_free(b);
}

void icept_add(QObj* o, int slot, QObj* by, bool (*fn)(QObj*, QObj*, int, const Val*)) {
	Icept* i = xmalloc(sizeof *i);
	*i = (Icept) {o->icepts, slot, obj_ref(by), fn};
	o->icepts = i;
}
void icept_remove(QObj* o, QObj* by) {
	for (Icept** p = &o->icepts; *p;) {
		Icept* i = *p;
		if (i->by == by) {
			*p = i->next;
			obj_unref(by);
			free(i);
		} else p = &i->next;
	}
}

// ---- Signals -------------------------------------------------------------------
int sig_find(const QObj* o, const char* name) {
	char alt[128];
	snprintf(alt, sizeof alt, "%s()", name);
	const Mem *m = shape_find(o->shape, atom_of(name)), *both = shape_find(o->shape, atom_of(alt));
	if (m && m->k == K_SIGNAL) return m->idx; // declared further down
	if (both) return both->idx;
	size_t n = strlen(name);
	if (n > 7 && !strcmp(name + n - 7, "Changed")) {
		char b[128];
		snprintf(b, sizeof b, "%.*s", (int) (n - 7), name);
		m = shape_find(o->shape, atom_of(b));
		if (m && (m->k == K_PROP || m->k == K_ALIAS)) return m->idx;
		if (m && m->k == K_GROUP) return GRP_BASE | (int) m->name;
	}
	return -1;
}
int handler_key(const Shape* s, const char* on) { // "onFooBar" → fooBar; "on_x" → _x
	char b[128];
	if (strlen(on) < 3 || strlen(on) >= sizeof b) return -1;
	strcpy(b, on + 2);
	QObj tmp = {.shape = s};
	int k = sig_find(&tmp, b);
	if (k >= 0) return k;
	char* c = b + strspn(b, "_"); // "on_FooChanged" → _fooChanged
	*c = (char) tolower((unsigned char) *c);
	return sig_find(&tmp, b);
}
Handler* hand_new(QObj* o, int key, HKind kind, JSValue fn, JSValueConst scope, QObj* owner) {
	if (key < SIG_BASE && (int) slot_type(o, key) == T_ALIAS) { // listen on what the alias points at
		Target t = {.o = o, .m = shape_find(o->shape, slot_info(o, key)->name)};
		if (target_settle(&t) && t.m && t.m->k == K_PROP) return hand_new(t.o, t.m->idx, kind, fn, scope, owner);
		if (t.g && obj_alive(t.o) && !strchr(t.g->name, '.')) return hand_new(t.o, GRP_BASE | (int) atom_of(t.g->name), kind, fn, scope, owner);
	}
	Handler* h = xcalloc(1, sizeof *h);
	*h = (Handler) {.key = key, .kind = kind, .fn = fn, .scope = JS_DupValue(js, scope), .owner = obj_ref(owner)};
	Handler** p = &o->hands;
	while (*p) p = &(*p)->next;
	*p = h;
	return h;
}
void obj_connect(QObj* o, int key, SigFn fn, void* ud) {
	Handler* h = hand_new(o, key, H_C, JS_UNDEFINED, JS_UNDEFINED, NULL);
	h->cb = fn;
	h->ud = ud;
}
static void drop_handlers(QObj* o, int key, SigFn fn, void* ud, JSValueConst jsfn, QObj* owner, bool js_side) {
	for (Handler* h = o->hands; h; h = h->next) {
		if (h->dead || (key >= 0 && h->key != key)) continue;
		if (!js_side ? h->kind == H_C && h->cb == fn && h->ud == ud
		             : h->kind != H_C && h->owner == owner && (JS_IsUndefined(jsfn) || JS_IsStrictEqual(js, h->fn, jsfn)))
			h->dead = true;
	}
	if (!o->emitting) sweep_handlers(o);
}
void obj_disconnect(QObj* o, int key, SigFn fn, void* ud) {
	if (obj_alive(o)) drop_handlers(o, key, fn, ud, JS_UNDEFINED, NULL, false);
}
void obj_connect_js(QObj* o, int key, JSValueConst fn, QObj* owner) {
	hand_new(o, key, H_JS, JS_DupValue(js, fn), JS_UNDEFINED, owner);
}
void obj_disconnect_js(QObj* o, int key, JSValueConst fn, QObj* owner) {
	if (obj_alive(o)) drop_handlers(o, key, NULL, NULL, fn, owner, true);
}
bool sig_connected(const QObj* o, int key) {
	for (Handler* h = o->hands; h; h = h->next)
		if (h->key == key && !h->dead) return true;
	return false;
}
static JSValue no_params;
static JSValue signal_params(QObj* o, int key, int argc, JSValueConst* argv) { // {name: value} for handler bodies
	const char* p = key >= SIG_BASE && key < GRP_BASE ? o->shape->sigs.d[key - SIG_BASE]->params : NULL;
	if (!p || !*p || !argc) return JS_DupValue(js, no_params);
	JSValue r = JS_NewObjectProto(js, JS_NULL);
	for (int i = 0; i < argc && *p; i++) {
		const char* e = strchrnul(p, ',');
		JSAtom a = JS_NewAtomLen(js, p, (size_t) (e - p));
		JS_SetProperty(js, r, a, JS_DupValue(js, argv[i]));
		JS_FreeAtom(js, a);
		p = *e ? e + 1 : e;
	}
	return r;
}
void emit(QObj* o, int key, int argc, JSValueConst* argv) {
	if (!o->hands || o->fl & OF_DEAD) return;
	if (o->emitting > 100) {
		warn("%s: signal recursion stopped", o->type->name);
		return;
	}
	obj_ref(o);
	o->emitting++;
	Watch* save = cur_watch;
	cur_watch = NULL;
	Handler* last = o->hands; // handlers connected during the emission don't run
	while (last->next) last = last->next;
	for (Handler* h = o->hands; h; h = h->next) {
		if (h->key == key && !h->dead) {
			if (h->owner && h->kind == H_JS && !obj_alive(h->owner)) h->dead = true;
			else if (h->kind == H_C) h->cb(h->ud, o, argc, argv);
			else {
				JSValue self = obj_js(h->owner);
				JSValue r;
				if (h->kind == H_EXPR) {
					JSValue ps = signal_params(o, key, argc, argv);
					JSValueConst a[2] = {h->scope, ps};
					r = js_callv(h->fn, self, 2, a);
					JS_FreeValue(js, ps);
				} else if (h->kind == H_FUNCLIT) {
					JSValueConst sc = h->scope;
					JSValue f = js_callv(h->fn, self, 1, &sc);
					r = JS_IsFunction(js, f) ? js_callv(f, self, argc, argv) : JS_UNDEFINED;
					JS_FreeValue(js, f);
				} else r = js_callv(h->fn, self, argc, argv);
				JS_FreeValue(js, r);
				JS_FreeValue(js, self);
			}
		}
		if (h == last) break;
	}
	cur_watch = save;
	if (--o->emitting == 0) sweep_handlers(o);
	obj_unref(o);
}
void emit_name(QObj* o, const char* sig, int argc, JSValueConst* argv) {
	int k = sig_find(o, sig);
	if (k >= 0) emit(o, k, argc, argv);
}

// ---- Scope objects ----------------------------------------------------------------
typedef struct { QObj* o; Ctx* c; } ScopeRef;
JSValueConst obj_scope(QObj* o, Ctx* ctx) {
	for (int i = 0; i < o->nlv; i++)
		if (o->lv[i].ctx == ctx) {
			if (JS_IsUndefined(o->lv[i].scope)) {
				o->lv[i].scope = wrap(cls_scope, &(ScopeRef) {o, ctx_ref(ctx)}, sizeof(ScopeRef), o);
			}
			return o->lv[i].scope;
		}
	obj_extend(o, o->shape, ctx);
	return obj_scope(o, ctx);
}
JSValue js_scope_new(QObj* o, Ctx* c) { return wrap(cls_scope, &(ScopeRef) {o, ctx_ref(c)}, sizeof(ScopeRef), o); }
typedef enum { R_NONE, R_OBJ, R_MEM, R_JS } RKind;
typedef struct { RKind k; Target t; JSValue v; } Res;
// The object whose code looked up a name last, which is the running one: requests end with the object
// that made them. Weak, as tests play the caller themselves.
__attribute__((weak)) QObj* js_caller(void) { return obj_alive(last_scope) ? last_scope : NULL; }
static Res scope_resolve(ScopeRef* s, JSAtom a) {
	Res r = {0};
	last_scope = s->o;
	if (s->c->doc && atom_upper(a) && doc_ident(s->c, a, s->o, &r.v)) {
		r.k = R_JS;
		return r;
	}
	bool first = true;
	for (Ctx* c = s->c; c; c = c->parent, first = false) {
		QObj* id = ctx_id(c, a);
		if (id) return (Res) {.k = R_OBJ, .t.o = id};
		QObj* cand[3] = {c->vars, first ? s->o : NULL, c->root};
		for (int i = 0; i < 3; i++) {
			if (!obj_alive(cand[i])) continue;
			const Mem* m = shape_find(cand[i]->shape, a);
			if (m) return (Res) {.k = R_MEM, .t = {.o = cand[i], .m = m}};
		}
	}
	if (s->c->doc && doc_ident(s->c, a, s->o, &r.v)) r.k = R_JS;
	return r;
}
static int scope_has(JSContext* c, JSValueConst v, JSAtom a) {
	Res r = scope_resolve(JS_GetOpaque(v, cls_scope), a);
	if (r.k == R_JS) JS_FreeValue(js, r.v);
	return r.k != R_NONE;
}
static QObj* found_in; // where scope_get() found the last name; good until anything else runs
static JSValue scope_get(JSContext* c, JSValueConst v, JSAtom a, JSValueConst recv) {
	found_in = NULL;
	Res r = scope_resolve(JS_GetOpaque(v, cls_scope), a);
	switch (r.k) {
	case R_OBJ: return obj_js(r.t.o);
	case R_MEM: {
		JSValue x = mem_read(r.t.o, r.t.m);
		found_in = r.t.o;
		return x;
	}
	case R_JS: return r.v;
	default: return JS_UNDEFINED;
	}
}
static JSValue scope_this(JSContext* c, JSValueConst v) { // a function called by its bare name gets the object that has it
	QObj* o = JS_GetOpaque(v, cls_scope) ? found_in : NULL;
	found_in = NULL;
	return o && obj_alive(o) ? obj_js(o) : JS_UNDEFINED;
}
static int scope_set(JSContext* c, JSValueConst v, JSAtom a, JSValueConst val, JSValueConst recv, int fl) {
	Res r = scope_resolve(JS_GetOpaque(v, cls_scope), a);
	if (r.k == R_MEM) return target_write(&r.t, val) ? 1 : -1;
	if (r.k == R_JS) JS_FreeValue(js, r.v);
	JS_ThrowReferenceError(js, "Invalid write to \"%s\"", atom_str(a));
	return -1;
}
static int scope_own(JSContext* c, JSPropertyDescriptor* d, JSValueConst v, JSAtom a) {
	Res r = scope_resolve(JS_GetOpaque(v, cls_scope), a);
	if (r.k == R_NONE) return 0;
	if (!d) {
		if (r.k == R_JS) JS_FreeValue(js, r.v);
		return 1;
	}
	d->flags = JS_PROP_C_W_E;
	d->getter = d->setter = JS_UNDEFINED;
	d->value = r.k == R_JS ? r.v : r.k == R_OBJ ? obj_js(r.t.o) : mem_read(r.t.o, r.t.m);
	return 1;
}
static void scope_fin(JSRuntime* r, JSValueConst v) {
	ScopeRef* s = JS_GetOpaque(v, cls_scope);
	if (!s) return;
	obj_unref(s->o);
	ctx_unref(s->c);
	free(s);
}

// ---- Object wrappers -----------------------------------------------------------------
static JSValue obj_proto_get(JSAtom a) {
	JSValue p = JS_GetClassProto(js, cls_obj);
	JSValue v = JS_GetProperty(js, p, a);
	JS_FreeValue(js, p);
	return v;
}
static JSValue qobj_get(JSContext* c, JSValueConst v, JSAtom a, JSValueConst recv) {
	QObj* o = JS_GetOpaque(v, cls_obj);
	if (!obj_alive(o)) return JS_UNDEFINED;
	const Mem* m = shape_find(o->shape, a);
	if (m) return mem_read(o, m);
	const char* s = atom_str(a);
	if (isupper((unsigned char) s[0])) {
		TypeDef* t = attached_type(a);
		if (t) return obj_js(attached_get(o, t, true));
	}
	if (!strcmp(s, "objectName")) return js_str("");
	size_t n = strlen(s);
	if (n > 7 && !strcmp(s + n - 7, "Changed")) { // `widthChanged.connect(...)`
		int k = sig_find(o, s);
		if (k >= 0) return wrap(cls_signal, &(SignalRef) {o, k}, sizeof(SignalRef), o);
	}
	return obj_proto_get(a);
}
static int qobj_set(JSContext* c, JSValueConst v, JSAtom a, JSValueConst val, JSValueConst recv, int fl) {
	QObj* o = JS_GetOpaque(v, cls_obj);
	if (!obj_alive(o)) return js_throw("Cannot write to a destroyed object"), -1;
	const Mem* m = shape_find(o->shape, a);
	if (!m) return js_throw("Cannot assign to non-existent property \"%s\"", atom_str(a)), -1;
	Target t = {.o = o, .m = m};
	if (m->k == K_GROUP) t = (Target) {.o = o, .g = m->grp};
	return target_write(&t, val) ? 1 : -1;
}
static int qobj_has(JSContext* c, JSValueConst v, JSAtom a) {
	QObj* o = JS_GetOpaque(v, cls_obj);
	return obj_alive(o) && shape_find(o->shape, a);
}
static int qobj_own(JSContext* c, JSPropertyDescriptor* d, JSValueConst v, JSAtom a) {
	if (!qobj_has(c, v, a)) return 0;
	if (d) {
		d->flags = JS_PROP_C_W_E;
		d->getter = d->setter = JS_UNDEFINED;
		d->value = qobj_get(c, v, a, v);
	}
	return 1;
}
static int qobj_names(JSContext* c, JSPropertyEnum** tab, uint32_t* n, JSValueConst v) {
	QObj* o = JS_GetOpaque(v, cls_obj);
	Vec(JSAtom) names = {0};
	for (const Shape* s = obj_alive(o) ? o->shape : NULL; s; s = s->super)
		for (int i = 0; i < s->m.n; i++) {
			bool dup = false;
			for (int k = 0; k < names.n && !dup; k++) dup = names.d[k] == s->m.d[i].name;
			if (!dup) vec_push(&names, s->m.d[i].name);
		}
	*tab = js_malloc(js, sizeof(JSPropertyEnum) * (size_t) MAX(names.n, 1));
	for (int i = 0; i < names.n; i++) (*tab)[i] = (JSPropertyEnum) {.is_enumerable = true, .atom = JS_DupAtom(js, names.d[i])};
	*n = (uint32_t) names.n;
	vec_free(&names);
	return 0;
}
static void qobj_fin(JSRuntime* r, JSValueConst v) { obj_unref(JS_GetOpaque(v, cls_obj)); }

static bool group_mem(GroupRef* g, JSAtom a, Target* t) {
	*t = (Target) {.o = g->o, .g = g->g};
	return obj_alive(g->o) && target_step(t, a);
}
static JSValue group_get(JSContext* c, JSValueConst v, JSAtom a, JSValueConst recv) {
	Target t;
	return group_mem(JS_GetOpaque(v, cls_group), a, &t) ? target_read(&t) : obj_proto_get(a);
}
static int group_set(JSContext* c, JSValueConst v, JSAtom a, JSValueConst val, JSValueConst recv, int fl) {
	GroupRef* g = JS_GetOpaque(v, cls_group);
	Target t;
	if (!group_mem(g, a, &t)) return js_throw("Cannot assign to non-existent property \"%s.%s\"", g->g->name, atom_str(a)), -1;
	return target_write(&t, val) ? 1 : -1;
}
static int group_has(JSContext* c, JSValueConst v, JSAtom a) {
	Target t;
	return group_mem(JS_GetOpaque(v, cls_group), a, &t);
}
static int group_own_prop(JSContext* c, JSPropertyDescriptor* d, JSValueConst v, JSAtom a) {
	if (!group_has(c, v, a)) return 0;
	if (d) {
		d->flags = JS_PROP_C_W_E;
		d->getter = d->setter = JS_UNDEFINED;
		d->value = group_get(c, v, a, v);
	}
	return 1;
}
static int group_names(JSContext* c, JSPropertyEnum** tab, uint32_t* n, JSValueConst v) {
	GroupRef* g = JS_GetOpaque(v, cls_group);
	*tab = js_malloc(js, sizeof(JSPropertyEnum) * (size_t) MAX(g->g->m.n, 1));
	*n = (uint32_t) g->g->m.n;
	for (int i = 0; i < g->g->m.n; i++) (*tab)[i] = (JSPropertyEnum) {.is_enumerable = true, .atom = JS_DupAtom(js, g->g->m.d[i].name)};
	return 0;
}
// GroupRef, MethodRef, SignalRef and AnchorRef all start with the object.
#define REF_FIN(name, id) \
	static void name(JSRuntime* r, JSValueConst v) { \
		QObj** p = JS_GetOpaque(v, id); \
		if (p) { \
			obj_unref(*p); \
			free(p); \
		} \
	}
REF_FIN(group_fin, cls_group)
REF_FIN(method_fin, cls_method)
REF_FIN(signal_fin, cls_signal)
REF_FIN(anchor_fin, cls_anchor)
static void bindfn_fin(JSRuntime* r, JSValueConst v) {
	JSValue* p = JS_GetOpaque(v, cls_bind);
	if (p) {
		JS_FreeValueRT(r, *p);
		free(p);
	}
}
static void bindfn_mark(JSRuntime* r, JSValueConst v, JS_MarkFunc* f) {
	JSValue* p = JS_GetOpaque(v, cls_bind);
	if (p) JS_MarkValue(r, *p, f);
}

static JSValue method_call(JSContext* c, JSValueConst f, JSValueConst self, int argc, JSValueConst* argv, int fl) {
	MethodRef* m = JS_GetOpaque(f, cls_method);
	if (!obj_alive(m->o)) return js_throw("Cannot call method '%s' of a destroyed object", m->m->name);
	return m->m->fn(m->o, argc, argv);
}
static JSValue signal_call(JSContext* c, JSValueConst f, JSValueConst self, int argc, JSValueConst* argv, int fl) {
	SignalRef* s = JS_GetOpaque(f, cls_signal);
	if (obj_alive(s->o)) emit(s->o, s->key, argc, argv);
	return JS_UNDEFINED;
}
static JSValue signal_connect(JSContext* c, JSValueConst self, int argc, JSValueConst* argv, int disconnect) {
	SignalRef* s = JS_GetOpaque(self, cls_signal);
	if (!s || !obj_alive(s->o)) return JS_UNDEFINED;
	JSValueConst fn = argc > 1 ? argv[1] : ARG(0);
	QObj* owner = argc > 1 ? js_obj(argv[0]) : NULL;
	// Methods and signals are wrapped anew on each read, so match them by what they refer to.
	if (JS_GetClassID(fn) == cls_signal || JS_GetClassID(fn) == cls_method) owner = *(QObj**) JS_GetOpaque(fn, JS_GetClassID(fn));
	if (disconnect) obj_disconnect_js(s->o, s->key, fn, owner);
	else if (!JS_IsFunction(js, fn) && JS_GetClassID(fn) != cls_signal && JS_GetClassID(fn) != cls_method)
		return js_throw("Signal.connect: target is not a function");
	else obj_connect_js(s->o, s->key, fn, owner);
	return JS_UNDEFINED;
}

// ---- QtObject, ObjectModel -------------------------------------------------------------
static JSValue m_to_string(QObj* o, int argc, JSValueConst* argv) {
	char b[256];
	const char* n = o->shape->qml_name ? o->shape->qml_name : o->type->name;
	snprintf(b, sizeof b, "%s(%p)", n, (void*) o);
	return js_str(b);
}
typedef struct { Tmr t; QObj* o; } Doom;
static void doom_fire(void* ud) {
	Doom* d = ud;
	obj_delete_later(d->o);
	obj_unref(d->o);
	free(d);
}
static JSValue m_destroy(QObj* o, int argc, JSValueConst* argv) {
	if (o->fl & OF_DELEGATE) return JS_ThrowPlainError(js, "Invalid attempt to destroy() an indestructible object");
	int ms = js_int(ARG(0));
	if (ms > 0) {
		Doom* d = xcalloc(1, sizeof *d);
		d->o = obj_ref(o);
		timer_start(&d->t, ms, 0, doom_fire, d);
	} else obj_delete_later(o);
	return JS_UNDEFINED;
}
static JSValue m_as(QObj* o, int argc, JSValueConst* argv) {
	extern bool js_instance_of(QObj*, JSValueConst);
	return js_instance_of(o, ARG(0)) ? obj_js(o) : JS_NULL;
}
static const MethodDef object_methods[] = {{"toString", m_to_string, 0}, {"destroy", m_destroy, 1}, {"__as", m_as, 1}};
TypeDef t_object = {.name = "QtObject", .module = "QtQml", .size = sizeof(QObj), .nslots = 0,
    METHODS(object_methods)};

void mwatch_add(Watchers* l, ModelWatch* w) {
	w->seq = l->seq;
	l->edits++;
	vec_push(l, w);
}
void mwatch_del(Watchers* l, ModelWatch* w) {
	for (int i = 0; i < l->n; i++)
		if (l->d[i] == w) {
			l->edits++;
			vec_del(l, i);
			return;
		}
}
void mwatch_note(Watchers* l, int what, int at, int n) {
	l->seq++;
	l->last = (typeof(l->last)) {what, at, n};
}
void mwatch_tell(Watchers* l) {
	for (int k = 0; k < l->n;) {
		ModelWatch* w = l->d[l->fwd ? k : l->n - 1 - k];
		k++;
		if (w->seq == l->seq) continue;
		w->seq = l->seq;
		typeof(l->last) c = l->last;
		unsigned edits = l->edits;
		void (*f)(void*, int, int) = c.what == MC_INSERTED ? w->inserted : c.what == MC_REMOVED ? w->removed : c.what == MC_MOVED ? w->moved : c.what == MC_CHANGED ? w->changed : NULL;
		if (f) f(w->ud, c.at, c.n);
		else if (c.what == MC_RESET && w->reset) w->reset(w->ud);
		if (l->edits != edits) k = 0;
	}
}

// `values` and `post`: what the signals still owe
typedef struct { QObj o; Vec(QObj*) items; Watchers w; bool values; struct { QObj* item; int which, at; } post; } Model;
enum { MODEL_VALUES, MODEL_NSLOTS };
static JSValue model_values(QObj* o, int slot) {
	Model* m = (Model*) o;
	JSValue a = JS_NewArray(js);
	for (int i = 0; i < m->items.n; i++) JS_SetPropertyUint32(js, a, (uint32_t) i, obj_js(m->items.d[i]));
	return a;
}
static JSValue model_indexof(QObj* o, int argc, JSValueConst* argv) { return JS_NewInt32(js, model_index(o, js_obj(ARG(0)))); }
static void model_destroy(QObj* o) {
	Model* m = (Model*) o;
	for (int i = 0; i < m->items.n; i++) obj_unref(m->items.d[i]);
	vec_free(&m->items);
	vec_free(&m->w);
	if (m->post.item) obj_unref(m->post.item);
	m->post.item = NULL;
}
static const PropDef model_props[] = {{MODEL_VALUES, "values", T_VAR, PF_RO, .js_get = model_values}};
static const MethodDef model_methods[] = {{"indexOf", model_indexof, 1}};
static const SigDef model_sigs[] = {{"objectInsertedPre", "object,index"}, {"objectInsertedPost", "object,index"},
    {"objectRemovedPre", "object,index"}, {"objectRemovedPost", "object,index"}};
TypeDef t_objmodel = {.name = "ObjectModel", .module = "Quickshell", .size = sizeof(Model), .nslots = MODEL_NSLOTS, PROPS(model_props),
    METHODS(model_methods), SIGS(model_sigs), .fl = TF_UNCREATABLE, .destroy = model_destroy};
QObj* model_new(QObj* parent) {
	QObj* o = obj_new(&t_objmodel, parent);
	((Model*) o)->w.fwd = true;
	return o;
}
int model_count(const QObj* m) { return ((Model*) m)->items.n; }
QObj* model_at(const QObj* m, int i) { return i >= 0 && i < model_count(m) ? ((Model*) m)->items.d[i] : NULL; }
int model_index(const QObj* m, const QObj* item) {
	for (int i = 0; i < model_count(m); i++)
		if (((Model*) m)->items.d[i] == item) return i;
	return -1;
}
static void model_emit(QObj* m, int which, QObj* item, int i) {
	int k = SIG_BASE + t_objmodel.first_sig + which;
	if (!sig_connected(m, k)) return;
	JSValue a[2] = {obj_js(item), JS_NewInt32(js, i)};
	emit(m, k, 2, (JSValueConst*) a);
	JS_FreeValue(js, a[0]);
}
static bool model_settle(QObj* o) { // everyone hears of a change before the next one is made; false: the model is gone
	Model* m = (Model*) o;
	mwatch_tell(&m->w);
	if (obj_alive(o) && m->values) {
		m->values = false;
		slot_notify(o, MODEL_VALUES);
	}
	if (obj_alive(o) && m->post.item) {
		typeof(m->post) p = m->post;
		m->post.item = NULL;
		model_emit(o, p.which, p.item, p.at);
		obj_unref(p.item);
	}
	return obj_alive(o);
}
void model_insert(QObj* o, int at, QObj* item) {
	Model* m = (Model*) o;
	obj_ref(o), obj_ref(item);
	if (model_settle(o)) {
		if (at < 0 || at > m->items.n) at = m->items.n;
		model_emit(o, 0, item, at);
	}
	if (obj_alive(o)) {
		at = MIN(at, m->items.n);
		vec_ins(&m->items, at, obj_ref(item));
		m->values = true;
		m->post.item = obj_ref(item), m->post.which = 1, m->post.at = at;
		mwatch_note(&m->w, MC_INSERTED, at, 1);
		model_settle(o);
	}
	obj_unref(item), obj_unref(o);
}
void model_remove(QObj* o, QObj* item) {
	Model* m = (Model*) o;
	if (model_index(o, item) < 0) return;
	obj_ref(o), obj_ref(item);
	int at = model_settle(o) ? model_index(o, item) : -1;
	if (at >= 0) {
		model_emit(o, 2, item, at);
		at = obj_alive(o) ? model_index(o, item) : -1; // a handler may have been there
	}
	if (at >= 0) {
		vec_del(&m->items, at);
		m->values = true;
		m->post.item = item, m->post.which = 3, m->post.at = at; // with the model's own reference
		mwatch_note(&m->w, MC_REMOVED, at, 1);
		model_settle(o);
	}
	obj_unref(item), obj_unref(o);
}
void model_move(QObj* o, int from, int to) {
	Model* m = (Model*) o;
	obj_ref(o);
	if (model_settle(o) && from != to && from >= 0 && to >= 0 && from < m->items.n && to < m->items.n) {
		QObj* x = m->items.d[from];
		vec_del(&m->items, from);
		vec_ins(&m->items, to, x);
		m->values = true;
		mwatch_note(&m->w, MC_MOVED, from, to);
		model_settle(o);
	}
	obj_unref(o);
}
void model_watch(QObj* m, ModelWatch* w) { mwatch_add(&((Model*) m)->w, w); }
void model_unwatch(QObj* o, ModelWatch* w) {
	if (obj_alive(o)) mwatch_del(&((Model*) o)->w, w);
}

static void new_class(JSClassID* id, const char* name, const JSClassExoticMethods* ex, JSClassFinalizer* fin, JSClassCall* call, JSClassGCMark* mark) {
	JS_NewClassID(rt, id);
	JSClassDef d = {name, .finalizer = fin, .gc_mark = mark, .call = call, .exotic = (JSClassExoticMethods*) ex};
	JS_NewClass(rt, *id, &d);
}
void engine_init(void) {
	rt = JS_NewRuntime();
	JS_SetMaxStackSize(rt, 4u << 20);
	JS_SetGCThreshold(rt, 4u << 20);
	js = JS_NewContext(rt);
	static const JSClassExoticMethods scope_ex = {.get_own_property = scope_own, .has_property = scope_has, .get_property = scope_get, .set_property = scope_set};
	static const JSClassExoticMethods obj_ex = {.get_own_property = qobj_own, .get_own_property_names = qobj_names, .has_property = qobj_has, .get_property = qobj_get, .set_property = qobj_set};
	static const JSClassExoticMethods group_ex = {.get_own_property = group_own_prop, .get_own_property_names = group_names, .has_property = group_has, .get_property = group_get, .set_property = group_set};
	new_class(&cls_obj, "QObject", &obj_ex, qobj_fin, NULL, NULL);
	new_class(&cls_scope, "QmlScope", &scope_ex, scope_fin, NULL, NULL);
	js_with_this = scope_this;
	new_class(&cls_group, "QmlGroup", &group_ex, group_fin, NULL, NULL);
	new_class(&cls_anchor, "AnchorLine", NULL, anchor_fin, NULL, NULL);
	new_class(&cls_method, "Method", NULL, method_fin, method_call, NULL);
	new_class(&cls_signal, "Signal", NULL, signal_fin, signal_call, NULL);
	new_class(&cls_bind, "QmlBinding", NULL, bindfn_fin, NULL, bindfn_mark);
	no_params = JS_NewObjectProto(js, JS_NULL);
	JSValue g = JS_GetGlobalObject(js);
	JSValue O = JS_GetPropertyStr(js, g, "Object"), F = JS_GetPropertyStr(js, g, "Function");
	JSValue op = JS_GetPropertyStr(js, O, "prototype"), fp = JS_GetPropertyStr(js, F, "prototype");
	JS_SetClassProto(js, cls_obj, JS_DupValue(js, op));
	JS_SetClassProto(js, cls_group, JS_DupValue(js, op));
	JS_SetClassProto(js, cls_scope, JS_NULL);
	JS_SetClassProto(js, cls_anchor, JS_DupValue(js, op));
	JS_SetClassProto(js, cls_bind, JS_DupValue(js, op));
	JS_SetClassProto(js, cls_method, JS_DupValue(js, fp));
	JSValue sp = JS_NewObjectProto(js, fp);
	JS_SetPropertyStr(js, sp, "connect", JS_NewCFunctionMagic(js, signal_connect, "connect", 1, JS_CFUNC_generic_magic, 0));
	JS_SetPropertyStr(js, sp, "disconnect", JS_NewCFunctionMagic(js, signal_connect, "disconnect", 1, JS_CFUNC_generic_magic, 1));
	JS_SetClassProto(js, cls_signal, sp);
	list_setup(g);
	JS_FreeValue(js, op);
	JS_FreeValue(js, fp);
	JS_FreeValue(js, O);
	JS_FreeValue(js, F);
	JS_FreeValue(js, g);
	type_register(&t_object);
	type_register(&t_objmodel);
	extern void loader_init(void);
	loader_init();
	js_qt_init();
}
void engine_shutdown(void) {
	orphans_sweep(true);
	engine_closing = true;
	loop_drain();
	for (int i = singles.n - 1; i >= 0; i--) obj_destroy(singles.d[i].o);
	vec_free(&singles);
	loop_drain();
	docs_free();
	for (Dep* d = dep_pool; d;) {
		Dep* n = d->wnext;
		free(d);
		d = n;
	}
	dep_pool = NULL;
	vec_free(&queue);
	extern void model_shutdown(void) __attribute__((weak));
	if (model_shutdown) model_shutdown();
	extern void js_qt_free(void);
	js_qt_free();
	JS_FreeValue(js, no_params);
	JS_FreeValue(js, list_proto);
	JS_FreeAtom(js, at_home);
	JS_RunGC(rt);
	for (int i = 0; i < atab_cap; i++)
		if (atab[i].s) JS_FreeAtom(js, atab[i].a);
	JS_FreeContext(js);
	js = NULL;
	JS_FreeRuntime(rt);
	rt = NULL;
}
