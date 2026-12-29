// Quickshell.Io: JsonAdapter and JsonObject, QML properties stored as JSON through a FileView.
#include "adapter.h"
#include "engine_int.h"
#include <ctype.h>
#include <math.h>

#define INDENT "    "
#define MAX_DEPTH 1024 // same limit as Qt's parser
void reg_qs_json(void);

static TypeDef t_json_object = {.name = "JsonObject", .module = "Quickshell.Io", .size = sizeof(QObj)};
typedef struct {
	Adapter a;
	Watch w;          // on every declared slot, nested objects included
	Vec(QObj*) made;  // objects created while loading, deleted once a load leaves them unused
	unsigned gen;     // of the current load: a handler can start another one
	bool loading;
} Json;

// Path from the root to the value being visited: values made by scripts can be cyclic.
typedef struct Up { const struct Up* up; const void* p; int depth; } Up;
static bool enter(Up* u, const Up* up, const void* p) {
	*u = (Up) {up, p, up ? up->depth + 1 : 1};
	if (u->depth > MAX_DEPTH) return false;
	for (; up; up = up->up)
		if (up->p == p) return false;
	return true;
}
static bool is_json(const QObj* o) { return obj_alive(o) && obj_isa(o, &t_json_object); }
static JSValue quiet(JSValue v) {
	if (!JS_IsException(v)) return v;
	JS_FreeValue(js, JS_GetException(js));
	return JS_NULL;
}

// ---- Writing --------------------------------------------------------------
static void put_num(Buf* b, double d) {
	if (!isfinite(d)) {
		buf_puts(b, "null");
		return;
	}
	if (d == trunc(d) && fabs(d) < 0x1p63) {
		buf_printf(b, "%lld", (long long) d);
		return;
	}
	char s[40], dig[20];
	for (int p = 0; p < 17; p++) {
		snprintf(s, sizeof s, "%.*e", p, fabs(d));
		if (strtod(s, NULL) == fabs(d)) break;
	}
	char* e = strchr(s, 'e');
	int x = atoi(e + 1), n = 0;
	for (char* c = s; c < e; c++)
		if (isdigit((unsigned char) *c)) dig[n++] = *c;
	int point = x + 1; // digits before the decimal point
	int plain = point <= 0 ? n + 2 - point : point >= n ? point : n + 1;
	int expo = n + (n > 1) + (abs(x) > 99 ? 5 : 4);
	if (d < 0) buf_putc(b, '-');
	if (expo < plain) {
		buf_putc(b, dig[0]);
		if (n > 1) buf_printf(b, ".%.*s", n - 1, dig + 1);
		buf_printf(b, "e%c%02d", x < 0 ? '-' : '+', abs(x));
	} else if (point <= 0) {
		buf_puts(b, "0.");
		for (; point < 0; point++) buf_putc(b, '0');
		buf_add(b, dig, (size_t) n);
	} else if (point >= n) {
		buf_add(b, dig, (size_t) n);
		for (; n < point; n++) buf_putc(b, '0');
	} else buf_printf(b, "%.*s.%.*s", point, dig, n - point, dig + point);
}
static void put_str(Buf* b, const char* s, size_t n) {
	buf_putc(b, '"');
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char) s[i];
		const char* e = c ? strchr("\"\"\\\\\bb\ff\nn\rr\tt", c) : NULL;
		if (c == '"' || c == '\\') buf_printf(b, "\\%c", c);
		else if (c < 0x20 && e) buf_printf(b, "\\%c", e[1]);
		else if (c < 0x20) buf_printf(b, "\\u%04x", c);
		else if (c == 0xed && i + 2 < n && (unsigned char) s[i + 1] >= 0xa0) { // unpaired surrogate
			buf_printf(b, "\\u%04x", 0xd000 | (s[i + 1] & 0x3f) << 6 | (s[i + 2] & 0x3f));
			i += 2;
		} else buf_putc(b, (char) c);
	}
	buf_putc(b, '"');
}
static void put_url(Buf* b, const char* s) {
	Buf u = {0};
	buf_puts(&u, "");
	for (; *s; s++) {
		unsigned char c = (unsigned char) *s;
		if (c <= 0x20 || c >= 0x7f || strchr("\"<>\\^`{|}", c)) buf_printf(&u, "%%%02X", c);
		else buf_putc(&u, *s);
	}
	put_str(b, u.d, u.n);
	buf_free(&u);
}
static void put_color(Buf* b, uint32_t c) {
	if (c >> 24 == 0xff) buf_printf(b, "\"#%06x\"", c & 0xffffff);
	else buf_printf(b, "\"#%08x\"", c);
}
static void newline(Buf* b, int depth) {
	buf_putc(b, '\n');
	while (depth-- > 0) buf_puts(b, INDENT);
}
static void put_js(Buf* b, JSValueConst v, const Up* up);

static bool is_date(JSValueConst v) {
	static JSClassID id;
	if (!id) {
		JSValue d = JS_NewDate(js, 0);
		id = JS_GetClassID(d);
		JS_FreeValue(js, d);
	}
	return JS_GetClassID(v) == id;
}
typedef struct { const char* s; size_t n; JSAtom a; } Key;
static int key_cmp(const void* a, const void* b) {
	const Key *x = a, *y = b;
	int r = memcmp(x->s, y->s, MIN(x->n, y->n));
	return r ? r : (x->n > y->n) - (x->n < y->n);
}
static void put_map(Buf* b, JSValueConst v, const Up* up) {
	JSPropertyEnum* tab = NULL;
	uint32_t n = 0, m = 0;
	if (JS_GetOwnPropertyNames(js, &tab, &n, v, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY)) {
		quiet(JS_EXCEPTION);
		buf_puts(b, "null");
		return;
	}
	Key* k = xcalloc(n + 1, sizeof *k);
	for (uint32_t i = 0; i < n; i++) {
		k[m].a = tab[i].atom;
		k[m].s = JS_AtomToCStringLen(js, &k[m].n, tab[i].atom);
		if (k[m].s) m++;
		else quiet(JS_EXCEPTION);
	}
	qsort(k, m, sizeof *k, key_cmp);
	buf_putc(b, '{');
	for (uint32_t i = 0; i < m; i++) {
		if (i) buf_putc(b, ',');
		newline(b, up->depth);
		put_str(b, k[i].s, k[i].n);
		buf_puts(b, ": ");
		JSValue e = quiet(JS_GetProperty(js, v, k[i].a));
		put_js(b, e, up);
		JS_FreeValue(js, e);
		JS_FreeCString(js, k[i].s);
	}
	newline(b, up->depth - 1);
	buf_putc(b, '}');
	free(k);
	for (uint32_t i = 0; i < n; i++) JS_FreeAtom(js, tab[i].atom);
	js_free(js, tab);
}
typedef struct { const char* name; int slot; } Decl;
static int decl_cmp(const void* a, const void* b) {
	const Decl *x = a, *y = b;
	int r = strcmp(x->name, y->name);
	return r ? r : y->slot - x->slot;
}
static void put_slot(Buf* b, QObj* o, int slot, const Up* up) {
	const Val* v = slot_get(o, slot);
	switch ((int) v->t) {
	case T_BOOL: buf_puts(b, v->b ? "true" : "false"); break;
	case T_INT: buf_printf(b, "%d", v->i); break;
	case T_REAL: put_num(b, v->d); break;
	case T_STR: put_str(b, str_c(v->s), (size_t) str_len(v->s)); break;
	case T_URL: put_url(b, str_c(v->s)); break;
	case T_COLOR: put_color(b, v->c); break;
	case T_VAR: case T_OBJ: {
		JSValue j = val_to_js(v);
		put_js(b, j, up);
		JS_FreeValue(js, j);
		break;
	}
	default: buf_puts(b, "null");
	}
}
static void put_obj(Buf* b, QObj* o, const Up* up) {
	Vec(Decl) d = {0};
	for (int i = 0; i < o->shape->slots.n; i++) {
		const SlotInfo* si = o->shape->slots.d[i];
		if (si->qml) vec_push(&d, ((Decl) {si->cname, i}));
	}
	if (d.n) qsort(d.d, (size_t) d.n, sizeof *d.d, decl_cmp);
	obj_ref(o);
	buf_putc(b, '{');
	for (int i = 0; i < d.n; i++) {
		if (i && !strcmp(d.d[i].name, d.d[i - 1].name)) continue; // hidden by a derived type's property
		if (i) buf_putc(b, ',');
		newline(b, up->depth);
		put_str(b, d.d[i].name, strlen(d.d[i].name));
		buf_puts(b, ": ");
		if (obj_alive(o)) put_slot(b, o, d.d[i].slot, up);
		else buf_puts(b, "null");
	}
	newline(b, up->depth - 1);
	buf_putc(b, '}');
	obj_unref(o);
	vec_free(&d);
}
static void put_js(Buf* b, JSValueConst v, const Up* up) {
	if (JS_IsBool(v)) buf_puts(b, JS_ToBool(js, v) ? "true" : "false");
	else if (JS_IsNumber(v)) put_num(b, js_num(v));
	else if (JS_IsString(v)) {
		size_t n;
		const char* s = JS_ToCStringLen(js, &n, v);
		put_str(b, s ? s : "", s ? n : 0);
		if (s) JS_FreeCString(js, s);
		else quiet(JS_EXCEPTION);
	} else if (!JS_IsObject(v) || JS_IsFunction(js, v)) buf_puts(b, "null");
	else if (JS_GetClassID(v) == cls_color) {
		uint32_t c = 0;
		js_to_color(v, &c);
		put_color(b, c);
	} else if (is_date(v)) {
		JSValue f = js_prop(v, "toISOString"), s = quiet(JS_Call(js, f, v, 0, NULL));
		if (JS_IsString(s)) put_js(b, s, up);
		else buf_puts(b, "null");
		JS_FreeValue(js, s);
		JS_FreeValue(js, f);
	} else {
		QObj* o = js_obj(v);
		Up u;
		if (JS_GetClassID(v) == cls_obj && !is_json(o)) buf_puts(b, "null");
		else if (!enter(&u, up, JS_VALUE_GET_PTR(v))) {
			warn("JsonAdapter: a cyclic or too deeply nested value is written as null");
			buf_puts(b, "null");
		} else if (o) put_obj(b, o, &u);
		else if (JS_IsArray(v)) {
			buf_putc(b, '[');
			for (int i = 0, n = js_len(v); i < n; i++) {
				if (i) buf_putc(b, ',');
				newline(b, u.depth);
				JSValue e = quiet(js_at(v, i));
				put_js(b, e, &u);
				JS_FreeValue(js, e);
			}
			newline(b, u.depth - 1);
			buf_putc(b, ']');
		} else put_map(b, v, &u);
	}
}
static void json_save(QObj* o, Buf* out) {
	Watch* w = cur_watch;
	cur_watch = NULL;
	Up u;
	enter(&u, NULL, o);
	put_obj(out, o, &u);
	buf_putc(out, '\n');
	cur_watch = w;
}

// ---- Change tracking ------------------------------------------------------
typedef Vec(QObj*) Objs;
static void track(Json* j, QObj* o, const Up* up, Objs* seen);
static void track_js(Json* j, JSValueConst v, const Up* up, Objs* seen) {
	QObj* k = js_obj(v);
	if (is_json(k)) track(j, k, up, seen);
}
static void track(Json* j, QObj* o, const Up* up, Objs* seen) {
	Up u;
	if (!enter(&u, up, o)) return;
	if (up) vec_push(seen, o);
	for (int i = 0; i < o->shape->slots.n; i++) {
		if (!o->shape->slots.d[i]->qml) continue;
		watch_add(&j->w, o, i);
		const Val* v = &o->v[i];
		if (v->t == T_OBJ && is_json(v->o)) track(j, v->o, &u, seen);
		if (v->t != T_VAR) continue;
		JSValue l = val_js(v);
		if (JS_IsArray(l))
			for (int k = 0, n = js_len(l); k < n; k++) {
				JSValue e = quiet(js_at(l, k));
				track_js(j, e, &u, seen);
				JS_FreeValue(js, e);
			}
		else track_js(j, l, &u, seen);
	}
}
static int ptr_cmp(const void* a, const void* b) {
	uintptr_t x = (uintptr_t) * (QObj* const*) a, y = (uintptr_t) * (QObj* const*) b;
	return (x > y) - (x < y);
}
static void rewatch(Json* j, bool sweep) {
	Objs seen = {0};
	watch_clear(&j->w);
	track(j, &j->a.o, NULL, &seen);
	if (sweep && j->made.n) {
		if (seen.n) qsort(seen.d, (size_t) seen.n, sizeof *seen.d, ptr_cmp);
		int n = 0;
		for (int i = 0; i < j->made.n; i++) {
			QObj* o = j->made.d[i];
			if (seen.n && bsearch(&o, seen.d, (size_t) seen.n, sizeof *seen.d, ptr_cmp)) j->made.d[n++] = o;
			else {
				if (obj_alive(o)) obj_delete_later(o);
				obj_unref(o);
			}
		}
		j->made.n = n;
	}
	vec_free(&seen);
}
static void on_change(Watch* w, QObj* o, int slot) {
	Json* j = container_of(w, Json, w);
	if (j->loading || !obj_alive(&j->a.o)) return;
	rewatch(j, false); // new objects may have been assigned
	emit_name(&j->a.o, "adapterUpdated", 0, NULL);
}

// ---- Loading --------------------------------------------------------------
typedef struct { Json* j; unsigned gen; } Load;
static bool going(const Load* l) { return obj_alive(&l->j->a.o) && l->gen == l->j->gen; }
static void load_obj(Load* l, JSValueConst json, QObj* o);

static const char* kind(JSValueConst v) {
	return JS_IsNull(v) ? "null" : JS_IsBool(v) ? "bool" : JS_IsNumber(v) ? "number" : JS_IsString(v) ? "string" :
	    JS_IsArray(v) ? "list" : "object";
}
static bool is_map(JSValueConst v) { return JS_IsObject(v) && !JS_IsArray(v); }
static bool same(JSValueConst a, JSValueConst b) {
	Buf x = {0}, y = {0};
	put_js(&x, a, NULL);
	put_js(&y, b, NULL);
	bool r = x.n == y.n && !memcmp(x.d, y.d, x.n);
	buf_free(&x);
	buf_free(&y);
	return r;
}
static bool parse_num(const char* s, bool integer, double* d) {
	while (isspace((unsigned char) *s)) s++;
	size_t n = strspn(s, integer ? "+-0123456789" : "+-.eE0123456789");
	char* end;
	*d = strtod(s, &end);
	if (!n || end != s + n) return false;
	while (isspace((unsigned char) *end)) end++;
	return !*end;
}
// Follows QVariant's conversions, which are stricter than those of JS assignments.
static bool convert(JSValueConst j, VType t, Val* out) {
	*out = (Val) {.t = (uint8_t) t};
	if (JS_IsNull(j) && t == T_STR) return true;
	bool str = JS_IsString(j), num = JS_IsNumber(j) || JS_IsBool(j);
	if (!str && !num) return false;
	double d = num ? js_num(JS_IsBool(j) ? JS_NewInt32(js, JS_ToBool(js, j)) : j) : 0;
	char* s = str ? js_cstr(j) : NULL;
	bool ok = true;
	switch ((int) t) {
	case T_BOOL: out->b = str ? *s && strcmp(s, "0") && strcasecmp(s, "false") : d != 0; break;
	case T_INT:
		if (str) ok = parse_num(s, true, &d);
		d = round(d);
		out->i = d >= INT32_MAX ? INT32_MAX : d <= INT32_MIN ? INT32_MIN : (int) d;
		break;
	case T_REAL:
		if (str) ok = parse_num(s, false, &d);
		out->d = d;
		break;
	case T_STR:
		if (str) {
			size_t n;
			const char* c = JS_ToCStringLen(js, &n, j);
			if (c) out->s = str_newn(c, n), JS_FreeCString(js, c);
			else quiet(JS_EXCEPTION);
		} else if (JS_IsBool(j)) out->s = str_new(d != 0 ? "true" : "false");
		else {
			Buf b = {0};
			put_num(&b, d);
			out->s = str_new(b.d);
			buf_free(&b);
		}
		break;
	case T_URL:
		ok = str;
		if (ok) out->s = str_new(s);
		break;
	case T_COLOR: ok = str && color_parse(s, &out->c); break;
	default: ok = false;
	}
	free(s);
	return ok;
}
static Doc* slot_doc(const QObj* o, int slot) { // where the property is declared, so its type name makes sense there
	const Shape* s = o->shape;
	while (s->super && slot < s->super->slots.n) s = s->super;
	return s->doc;
}
static bool json_type(Doc* d, const char* name, TypeRef* out) {
	if (!d || !doc_type(d, name, out)) return false;
	TypeRef t = *out;
	for (int i = 0; t.comp; i++) {
		TypeRef base;
		if (i > 64 || !doc_type(t.comp->doc, t.comp->node->type, &base)) return false;
		t = base;
	}
	for (TypeDef* n = t.native; n; n = n->super)
		if (n == &t_json_object) return true;
	return false;
}
static QObj* make(Load* l, const TypeRef* t) { // NULL when it failed or the load is over
	Json* j = l->j;
	char* e = NULL;
	QObj* o = t->comp ? comp_create(t->comp, NULL, &j->a.o, NULL, JS_UNDEFINED, &e) : obj_new(t->native, &j->a.o);
	if (e) warn("JsonAdapter: %s", e);
	free(e);
	if (!going(l)) return NULL; // still owned by the adapter
	if (o) vec_push(&j->made, obj_ref(o));
	return o;
}
static void mismatch(const SlotInfo* si, const char* want, JSValueConst got) {
	warn("Failed to deserialize property %s: expected %s but got %s", si->cname, want, kind(got));
}
static void load_objects(Load* l, QObj* o, int slot, const SlotInfo* si, const TypeRef* t, JSValueConst v) {
	JSValue old = val_to_js(&o->v[slot]), arr = js_array();
	int had = JS_IsArray(old) ? js_len(old) : 0, n = JS_IsArray(v) ? js_len(v) : 0;
	bool changed = n != had || !JS_IsArray(old);
	for (int i = 0; i < n && going(l); i++) {
		JSValue e = js_at(v, i), was = i < had ? quiet(js_at(old, i)) : JS_NULL;
		QObj* k = js_obj(was);
		if (!is_json(k)) k = NULL;
		if (is_map(e)) {
			QObj* use = k ? k : make(l, t);
			if (use) load_obj(l, e, use);
			changed |= use != k;
			js_push(arr, obj_js(use));
		} else {
			if (!JS_IsNull(e)) {
				mismatch(si, "a list of objects", e);
				js_push(arr, JS_DupValue(js, was));
			} else {
				changed |= k != NULL;
				js_push(arr, JS_NULL);
			}
		}
		JS_FreeValue(js, was);
		JS_FreeValue(js, e);
	}
	if (changed && going(l) && obj_alive(o)) set_js(o, slot, arr);
	else JS_FreeValue(js, arr);
	JS_FreeValue(js, old);
}
static VType scalar(const char* n) {
	static const struct { const char* n; VType t; } map[] = {{"int", T_INT}, {"real", T_REAL}, {"double", T_REAL},
	    {"bool", T_BOOL}, {"string", T_STR}, {"color", T_COLOR}, {"url", T_URL}};
	for (int i = 0; i < LEN(map); i++)
		if (!strcmp(n, map[i].n)) return map[i].t;
	return T_VAR;
}
static void load_var(QObj* o, int slot, JSValue v) { // takes v
	JSValue old = val_to_js(&o->v[slot]);
	// Assigning an object always notifies, so equal contents are left alone.
	if (JS_IsUndefined(old) || !same(old, v)) set_js(o, slot, v);
	else JS_FreeValue(js, v);
	JS_FreeValue(js, old);
}
static void load_list(Load* l, QObj* o, int slot, const SlotInfo* si, JSValueConst v) {
	const char* type = si->decl->type;
	TypeRef t;
	if (json_type(slot_doc(o, slot), type, &t)) {
		if (JS_IsArray(v) || JS_IsNull(v)) load_objects(l, o, slot, si, &t, v);
		else mismatch(si, "a list of objects", v);
		return;
	}
	const char* dot = strrchr(type, '.');
	if (!JS_IsArray(v) || isupper((unsigned char) (dot ? dot[1] : type[0]))) {
		mismatch(si, "a list", v);
		return;
	}
	VType et = scalar(type);
	JSValue arr = js_array();
	for (int i = 0, n = js_len(v); i < n; i++) {
		JSValue e = js_at(v, i);
		Val x;
		if (et == T_VAR) js_push(arr, JS_DupValue(js, e));
		else if (convert(e, et, &x)) {
			js_push(arr, val_to_js(&x));
			val_free(&x);
		} else warn("Failed to deserialize list member %d of property %s: expected %s but got %s", i, si->cname, type, kind(e));
		JS_FreeValue(js, e);
	}
	load_var(o, slot, arr);
}
static void load_slot(Load* l, QObj* o, int slot, const SlotInfo* si, JSValueConst v) {
	const char* type = si->decl->type;
	slot_get(o, slot); // a binding that has not run yet would replace the loaded value
	if (!going(l) || !obj_alive(o)) return;
	if (si->js_list) load_list(l, o, slot, si, v);
	else if (si->t == T_OBJ) {
		TypeRef t;
		QObj* k = slot_obj(o, slot);
		if (!json_type(slot_doc(o, slot), type, &t)) {
			if (!JS_IsNull(v)) mismatch(si, type, v); // null is how such objects are written
		} else if (JS_IsNull(v)) set_obj(o, slot, NULL);
		else if (!is_map(v)) mismatch(si, type, v);
		else if (is_json(k)) load_obj(l, v, k);
		else if ((k = make(l, &t))) {
			obj_ref(k);
			load_obj(l, v, k);
			if (going(l) && obj_alive(o) && obj_alive(k)) set_obj(o, slot, k);
			obj_unref(k);
		}
	} else if (si->t == T_VAR) {
		if (!strcmp(type, "date") && !JS_IsNull(v)) {
			JSValue g = JS_GetGlobalObject(js), c = js_prop(g, "Date");
			JSValue d = JS_IsString(v) ? quiet(JS_CallConstructor(js, c, 1, &v)) : JS_NULL;
			double ms = NAN;
			if (is_date(d) && !JS_ToFloat64(js, &ms, d) && !isnan(ms)) load_var(o, slot, d);
			else {
				mismatch(si, type, v);
				JS_FreeValue(js, d);
			}
			JS_FreeValue(js, c);
			JS_FreeValue(js, g);
		} else if (JS_IsNull(v) && strcmp(type, "var") && strcmp(type, "variant")) mismatch(si, type, v);
		else load_var(o, slot, JS_DupValue(js, v));
	} else {
		Val x;
		if (convert(v, si->t, &x)) set_val(o, slot, x);
		else mismatch(si, type, v);
	}
}
static void load_obj(Load* l, JSValueConst json, QObj* o) {
	obj_ref(o);
	for (int i = 0; i < o->shape->slots.n && going(l) && obj_alive(o); i++) {
		const SlotInfo* si = o->shape->slots.d[i];
		if (!si->qml || si->decl->readonly) continue;
		JSPropertyDescriptor d; // own properties only: "constructor" is a valid name
		int has = JS_GetOwnProperty(js, &d, json, si->name);
		if (has < 0) quiet(JS_EXCEPTION);
		if (has <= 0) continue;
		load_slot(l, o, i, si, d.value);
		JS_FreeValue(js, d.value);
		JS_FreeValue(js, d.getter);
		JS_FreeValue(js, d.setter);
	}
	obj_unref(o);
}
static bool too_deep(const char* d, size_t n) {
	bool str = false;
	int depth = 0;
	for (size_t i = 0; i < n; i++) {
		if (str) {
			if (d[i] == '\\') i++;
			else if (d[i] == '"') str = false;
		} else if (d[i] == '"') str = true;
		else if (d[i] == '[' || d[i] == '{') {
			if (++depth > MAX_DEPTH) return true;
		} else if (d[i] == ']' || d[i] == '}') depth--;
	}
	return false;
}
// Qt's parser takes what JSON does not allow: control characters in strings, needless escapes, digits missing
// after a point. A settings file it reads must not count as broken here: the defaults would be saved over it.
static char* json_strict(const char* d, size_t n, size_t* len) {
	Buf b = {0};
	bool str = false;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char) d[i];
		if (!str) {
			str = c == '"';
			buf_putc(&b, (char) c);
			if (c == '.' && i && isdigit((unsigned char) d[i - 1]) && !(i + 1 < n && isdigit((unsigned char) d[i + 1]))) buf_putc(&b, '0');
			continue;
		}
		if (c == '\\' && i + 1 < n) {
			c = (unsigned char) d[++i];
			if (strchr("\"\\/bfnrtu", c) && c) {
				buf_putc(&b, '\\');
				buf_putc(&b, (char) c);
				continue;
			}
		} else if (c == '"') str = false;
		if (c < 0x20) buf_printf(&b, "\\u%04x", c);
		else buf_putc(&b, (char) c);
	}
	buf_putc(&b, 0);
	*len = b.n - 1;
	return b.d;
}
static void json_load(QObj* o, const char* d, size_t n) {
	Json* j = (Json*) o;
	if (!n) return;
	if (n >= 3 && !memcmp(d, "\xef\xbb\xbf", 3)) d += 3, n -= 3;
	if (too_deep(d, n)) {
		warn("Failed to deserialize json: too deeply nested");
		return;
	}
	char* s = xmalloc(n + 1);
	memcpy(s, d, n);
	s[n] = 0;
	JSValue v = JS_ParseJSON(js, s, n, "<json>");
	if (JS_IsException(v)) {
		JSValue e = JS_GetException(js);
		size_t sn;
		char* strict = json_strict(d, n, &sn);
		v = JS_ParseJSON(js, strict, sn, "<json>");
		free(strict);
		if (JS_IsException(v)) { // the first message is about the real text
			JS_FreeValue(js, JS_GetException(js));
			JS_Throw(js, e);
		} else JS_FreeValue(js, e);
	}
	free(s);
	if (JS_IsException(v)) {
		JSValue e = JS_GetException(js);
		char* m = js_prop_str(e, "message");
		warn("Failed to deserialize json: %s", m ? m : "parse error");
		free(m);
		JS_FreeValue(js, e);
		return;
	}
	if (!is_map(v)) {
		warn("Failed to deserialize json: not an object");
		JS_FreeValue(js, v);
		return;
	}
	Watch* w = cur_watch;
	cur_watch = NULL;
	obj_ref(o);
	Load l = {j, ++j->gen};
	j->loading = true;
	watch_clear(&j->w);
	load_obj(&l, v, o);
	if (going(&l)) {
		j->loading = false;
		rewatch(j, true);
	}
	obj_unref(o);
	cur_watch = w;
	JS_FreeValue(js, v);
}

static void json_init(QObj* o) {
	Json* j = (Json*) o;
	j->a.load = json_load;
	j->a.save = json_save;
	j->w.fn = on_change;
}
static void json_complete(QObj* o) { rewatch((Json*) o, false); }
static void json_destroy(QObj* o) {
	Json* j = (Json*) o;
	watch_clear(&j->w);
	for (int i = 0; i < j->made.n; i++) obj_unref(j->made.d[i]);
	vec_free(&j->made);
}
static TypeDef t_json = {.name = "JsonAdapter", .module = "Quickshell.Io", .super = &t_adapter, .size = sizeof(Json),
    .init = json_init, .complete = json_complete, .destroy = json_destroy};

void reg_qs_json(void) {
	type_register(&t_json_object);
	type_register(&t_json);
}
