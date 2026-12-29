// Points, sizes, rectangles, vectors, quaternions and matrices in JavaScript. A value stored in a declared property
// (`property point p`) knows its place: writing `p.x` notifies like writing `p`.
#include "engine_int.h"
#include <math.h>
#define K_RECT 2
typedef struct Value { QObj* home; int slot; uint8_t kind; double d[]; } Value;
static const struct { const char* type; int n; bool single; const char* f[8]; } kinds[] = {
    {"point", 2, false, {"x", "y"}}, {"size", 2, false, {"width", "height"}}, {"rect", 4, false, {"x", "y", "width", "height", "left", "right", "top", "bottom"}},
    {"vector2d", 2, true, {"x", "y"}}, {"vector3d", 3, true, {"x", "y", "z"}}, {"vector4d", 4, true, {"x", "y", "z", "w"}}, {"quaternion", 4, true, {"scalar", "x", "y", "z"}}, {"matrix4x4", 16, true}};
static JSClassID cls_value;
static JSClassID cls_font; // an ordinary object that compares by value
static JSAtom names[LEN(kinds)][16];
static JSValue protos[LEN(kinds)];

static int field(int kind, JSAtom a) { // index, or -1
	int n = kind == K_RECT ? 8 : kinds[kind].n;
	for (int i = 0; i < n; i++)
		if (names[kind][i] == a) return i;
	return -1;
}
static double value_field(const Value* v, int i) {
	if (i < kinds[v->kind].n) return v->d[i];
	return i == 4 ? v->d[0] : i == 5 ? v->d[0] + v->d[2] : i == 6 ? v->d[1] : v->d[1] + v->d[3];
}
JSValue value_new(int kind, const double* d) { // NULL: the type's default
	Value* v = xcalloc(1, sizeof *v + sizeof(double) * (size_t) kinds[kind].n);
	v->kind = (uint8_t) kind;
	for (int i = 0; i < kinds[kind].n; i++) {
		double x = d ? d[i] : kind == 1 ? -1 : kind == 6 ? i == 0 : kind == 7 ? i % 5 == 0 : 0;
		v->d[i] = kinds[kind].single ? (float) x : x;
	}
	JSValue o = JS_NewObjectProtoClass(js, protos[kind], cls_value);
	JS_SetOpaque(o, v);
	return o;
}
int value_kind(const char* type) { // of a declared property, or -1
	for (int i = 0; i < LEN(kinds); i++)
		if (!strcmp(kinds[i].type, type)) return i;
	return -1;
}
bool value_homed(JSValueConst j) {
	Value* v = JS_GetOpaque(j, cls_value);
	return v && v->home;
}
// A copy of `from` that lives in the slot; exception when it cannot be converted.
JSValue value_adopt(int kind, JSValueConst from, QObj* home, int slot) {
	const Value* s = JS_GetOpaque(from, cls_value);
	double d[16] = {0};
	bool ok = JS_IsNull(from) || kind < 0;
	int n = kind < 0 ? 0 : kinds[kind].n;
	if (kind < 0) kind = s->kind, n = kinds[kind].n; // as it is
	if (s) ok = true, memcpy(d, s->d, sizeof(double) * (size_t) MIN(n, kinds[s->kind].n));
	else if (JS_IsString(from)) {
		char *t = js_cstr(from), *p = t;
		int i = 0;
		for (; i < n; i++) {
			char* e;
			d[i] = strtod(p, &e);
			if (e == p) break;
			p = e + strspn(e, " ");
			bool x = kind == 1 || (kind == K_RECT && i == 2);
			if (i < n - 1 && *p++ != (x ? 'x' : ',')) { i = 0; break; }
		}
		ok = i == n && !*p;
		free(t);
	} else if (JS_IsObject(from)) {
		for (int i = 0; i < n; i++) {
			JSValue e = JS_IsArray(from) ? JS_GetPropertyUint32(js, from, (uint32_t) i) : JS_GetProperty(js, from, names[kind][i]);
			ok |= !JS_IsUndefined(e);
			double x = JS_IsUndefined(e) ? 0 : js_num(e);
			d[i] = isnan(x) ? 0 : x;
			JS_FreeValue(js, e);
		}
	}
	if (!ok) return JS_EXCEPTION;
	JSValue o = value_new(kind, JS_IsNull(from) ? NULL : d);
	if (home) {
		Value* v = JS_GetOpaque(o, cls_value);
		v->home = obj_ref(home);
		v->slot = slot;
	}
	return o;
}
bool value_lives(JSValueConst j, const QObj* o, int slot) {
	const Value* v = JS_GetOpaque(j, cls_value);
	return v && v->home == o && v->slot == slot;
}
JSValue value_blank(int kind, QObj* home, int slot) { return value_adopt(kind, JS_NULL, home, slot); }
bool value_equal(JSContext* c, JSValueConst a, JSValueConst b) { // called by the script engine for == and === on different objects of one class
	const Value *x = JS_GetOpaque(a, cls_value), *y = JS_GetOpaque(b, cls_value);
	if (JS_GetClassID(a) == cls_font) { // both are
		static const char* const f[] = {"family", "pixelSize", "pointSize", "weight", "bold", "italic", "underline", "strikeout", "letterSpacing", "wordSpacing", "capitalization"};
		bool same = true;
		for (int i = 0; i < LEN(f) && same; i++) {
			JSValue p = js_prop(a, f[i]), q = js_prop(b, f[i]);
			same = JS_IsStrictEqual(c, p, q);
			JS_FreeValue(c, p);
			JS_FreeValue(c, q);
		}
		return same;
	}
	if (!x || !y || x->kind != y->kind) return false;
	for (int i = 0; i < kinds[x->kind].n; i++)
		if (x->d[i] != y->d[i]) return false;
	return true;
}

static int own_prop(JSContext* c, JSPropertyDescriptor* p, JSValueConst o, JSAtom a) {
	const Value* v = JS_GetOpaque(o, cls_value);
	int i = field(v->kind, a);
	if (i < 0) return 0;
	if (p) *p = (JSPropertyDescriptor) {.flags = JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE, .value = JS_NewNumber(js, value_field(v, i)), .getter = JS_UNDEFINED, .setter = JS_UNDEFINED};
	return 1;
}
static int own_names(JSContext* c, JSPropertyEnum** out, uint32_t* len, JSValueConst o) {
	const Value* v = JS_GetOpaque(o, cls_value);
	int n = v->kind == K_RECT ? 8 : kinds[v->kind].n;
	JSPropertyEnum* e = js_mallocz(c, sizeof *e * (size_t) n);
	if (!e) return -1;
	for (int i = 0; i < n; i++) e[i].atom = JS_DupAtom(c, names[v->kind][i]);
	*out = e;
	*len = (uint32_t) n;
	return 0;
}
static int set_prop(JSContext* c, JSValueConst o, JSAtom a, JSValueConst val, JSValueConst recv, int flags) {
	Value* v = JS_GetOpaque(o, cls_value);
	int i = field(v->kind, a);
	if (i < 0) return 1; // silently, like Qt
	if (i >= kinds[v->kind].n) return js_throw("Cannot assign to read-only property \"%s\"", atom_str(a)), -1;
	double d = js_num(val);
	if (isnan(d)) d = 0;
	if (kinds[v->kind].single) d = (float) d;
	QObj* h = v->home;
	bool lives = obj_alive(h) && h->v[v->slot].t == T_VAR && JS_VALUE_GET_TAG(val_js(&h->v[v->slot])) == JS_TAG_OBJECT && JS_VALUE_GET_PTR(val_js(&h->v[v->slot])) == JS_VALUE_GET_PTR(o);
	if (lives) bind_remove(h, v->slot, NULL);
	if (v->d[i] == d) return 1;
	v->d[i] = d;
	if (lives) slot_notify(h, v->slot);
	return 1;
}
static void value_fin(JSRuntime* r, JSValueConst o) {
	Value* v = JS_GetOpaque(o, cls_value);
	if (v) obj_unref(v->home);
	free(v);
}
JSValue font_new(void) { return JS_NewObjectClass(js, cls_font); }
static JSValue make(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) { // (kind, [numbers])
	double d[16] = {0};
	int k = js_int(ARG(0));
	if (k < 0 || k >= LEN(kinds)) return JS_UNDEFINED;
	for (int i = 0; i < kinds[k].n; i++) {
		JSValue e = JS_GetPropertyUint32(js, ARG(1), (uint32_t) i);
		d[i] = js_num(e);
		JS_FreeValue(js, e);
	}
	return value_new(k, d);
}
void values_init(const char* src, size_t n) { // src: a function of `make` that returns the prototypes
	static JSClassExoticMethods ex = {.get_own_property = own_prop, .get_own_property_names = own_names, .set_property = set_prop};
	static const JSClassDef def = {"QmlValue", .finalizer = value_fin, .exotic = &ex};
	JS_NewClassID(JS_GetRuntime(js), &cls_value);
	JS_NewClass(JS_GetRuntime(js), cls_value, &def);
	static const JSClassDef font = {"QmlFont"};
	JS_NewClassID(JS_GetRuntime(js), &cls_font);
	JS_NewClass(JS_GetRuntime(js), cls_font, &font);
	JSValue plain = JS_NewObject(js);
	JS_SetClassProto(js, cls_font, JS_GetPrototype(js, plain));
	JS_FreeValue(js, plain);
	JS_SetObjectEqual(JS_GetRuntime(js), value_equal);
	for (int k = 0; k < LEN(kinds); k++)
		for (int i = 0; i < 16; i++) {
			char m[4] = {'m', (char) ('1' + i / 4), (char) ('1' + i % 4)};
			const char* f = k == 7 ? m : i < 8 ? kinds[k].f[i] : NULL;
			names[k][i] = f ? JS_NewAtom(js, f) : JS_ATOM_NULL;
		}
	JSValue f = JS_Eval(js, src, n, "<values>", JS_EVAL_TYPE_GLOBAL), mk = JS_NewCFunction(js, make, "make", 2);
	JSValue p = JS_Call(js, f, JS_UNDEFINED, 1, (JSValueConst*) &mk);
	for (int k = 0; k < LEN(kinds); k++) protos[k] = JS_GetPropertyUint32(js, p, (uint32_t) k);
	JS_FreeValue(js, p);
	JS_FreeValue(js, mk);
	JS_FreeValue(js, f);
}
void values_free(void) {
	for (int k = 0; k < LEN(kinds); k++) {
		JS_FreeValue(js, protos[k]);
		protos[k] = JS_UNDEFINED;
		for (int i = 0; i < 16; i++) JS_FreeAtom(js, names[k][i]);
	}
}
