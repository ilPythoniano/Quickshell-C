// dump_types: prints every type the program registers, one member per line, tab-separated and sorted.
//
//   type   ID MODULE NAME BASE_ID ATTACHED_ID KIND(native|qml) FLAGS
//   prop   ID NAME TYPE rw|ro
//   signal ID NAME PARAMS
//   method ID NAME NARGS
//   enum   ID NAME VALUE
//
// Only a type's own members are listed; follow BASE_ID for the inherited ones. The registration list is
// main.c's own (reg_all), so nothing has to be kept in step here. `all_types` is static in engine.c: link a
// copy of engine.o made with `objcopy --globalize-symbol=all_types`.
#define main qs_main
#include "../src/main.c"
#undef main

extern struct { TypeDef** d; int n, cap; } all_types;
typedef struct { const char* path; const unsigned char* data; size_t len; } EmbedFile;
extern const EmbedFile embed_files[];

static Vec(char*) lines;
static Vec(struct { const void* key; char* id; }) ids; // TypeDef* or Doc*
static void line(const char* fmt, ...) PRINTF(1, 2);
static void line(const char* fmt, ...) {
	va_list ap;
	char* s;
	va_start(ap, fmt);
	if (vasprintf(&s, fmt, ap) < 0) abort();
	va_end(ap);
	vec_push(&lines, s);
}
static const char* id_get(const void* key) {
	if (!key) return "-";
	for (int i = 0; i < ids.n; i++)
		if (ids.d[i].key == key) return ids.d[i].id;
	return "?";
}
static void id_add(const void* key, const char* module, const char* name) { // anonymous types may share a name
	char* id = xasprintf("%s/%s", module ? module : "-", name ? name : "-");
	for (int n = 2, again = 1; again; n++) {
		again = 0;
		for (int i = 0; i < ids.n; i++) again |= !strcmp(ids.d[i].id, id);
		if (!again) break;
		free(id);
		id = xasprintf("%s/%s#%d", module ? module : "-", name ? name : "-", n);
	}
	typeof(*ids.d) x = {key, id};
	vec_push(&ids, x);
}
static const char* vtype(VType t, unsigned fl) {
	static const char* const names[] = {"none", "bool", "int", "real", "string", "url", "color", "var", "object", "list", "anchor"};
	return fl & PF_COMP ? "component" : (int) t < LEN(names) ? names[t] : "?";
}
static void native(TypeDef* t) {
	const char* id = id_get(t);
	line("type\t%s\t%s\t%s\t%s\t%s\tnative\t%s%s%s%s", id, t->module ? t->module : "-", t->name ? t->name : "-", id_get(t->super), id_get(t->attached),
	    t->fl & TF_SINGLETON ? "singleton " : "", t->fl & TF_UNCREATABLE ? "uncreatable " : "", t->fl & TF_ATTACHED_ONLY ? "attached " : "", t->fl & TF_ANYPROP ? "anyprop" : "");
	for (int i = 0; i < t->nprops; i++) line("prop\t%s\t%s\t%s\t%s", id, t->props[i].name, vtype(t->props[i].t, t->props[i].fl), t->props[i].fl & PF_RO ? "ro" : "rw");
	for (int i = 0; i < t->nsigs; i++) line("signal\t%s\t%s\t%s", id, t->sigs[i].name, t->sigs[i].params ? t->sigs[i].params : "");
	for (int i = 0; i < t->nmethods; i++) line("method\t%s\t%s\t%d", id, t->methods[i].name, t->methods[i].nargs);
	for (int i = 0; i < t->nenums; i++) line("enum\t%s\t%s\t%d", id, t->enums[i].name, t->enums[i].v);
	if (t->fl & TF_ENUM_TOSTRING) line("method\t%s\ttoString\t1", id);
}
static char* params(const QMember* m) {
	char* s = xstrdup("");
	for (int i = 0; i < m->params.n; i++) {
		char* n = xasprintf("%s%s%s", s, i ? "," : "", m->params.d[i].name);
		free(s);
		s = n;
	}
	return s;
}
static void qml_file(Doc* d, const char* module, const char* name) {
	const char* id = id_get(d);
	QNode* r = d->ast->root;
	TypeRef base = {0};
	bool known = r && doc_type(d, r->type, &base);
	line("type\t%s\t%s\t%s\t%s\t-\tqml\t", id, module, name, !known ? "?" : base.native ? id_get(base.native) : id_get(base.comp->doc));
	for (int i = 0; r && i < r->mem.n; i++) {
		QMember* m = &r->mem.d[i];
		char* p = m->kind == M_SIGNAL ? params(m) : NULL;
		if (m->name && starts_with(m->name, "__")) {} // private by convention
		else if (m->kind == M_PROP) line("prop\t%s\t%s\t%s%s\t%s", id, m->name, m->is_list ? "list:" : "qml:", m->type, m->readonly ? "ro" : "rw");
		else if (m->kind == M_ALIAS) line("prop\t%s\t%s\talias\trw", id, m->name);
		else if (m->kind == M_SIGNAL) line("signal\t%s\t%s\t%s", id, m->name, p);
		else if (m->kind == M_FUNC) line("method\t%s\t%s\t%d", id, m->name, m->params.n);
		else if (m->kind == M_ENUM)
			for (int k = 0; k < m->params.n; k++) line("enum\t%s\t%s\t%g", id, m->params.d[k].name, k < m->evals.n ? m->evals.d[k] : 0);
		free(p);
	}
}
static void js_global(const char* name, const char* expr) { // `Qt` and `Locale` are plain JS objects, not registered types
	char* probe = xasprintf("(o => { const r = new Set(); for (let p = o; p && p !== Object.prototype; p = Object.getPrototypeOf(p)) Object.getOwnPropertyNames(p).forEach(k => k !== 'constructor' && r.add(k));"
	    "return [...r].map(k => k + '\\t' + typeof o[k] + '\\t' + (typeof o[k] === 'function' ? o[k].length : o[k])).join('\\n') })(%s)", expr);
	JSValue v = JS_Eval(js, probe, strlen(probe), "<dump>", JS_EVAL_TYPE_GLOBAL);
	free(probe);
	if (JS_IsException(v)) js_report(name);
	char *s = js_cstr(v), *save;
	JS_FreeValue(js, v);
	line("type\tQtQml/%s\tQtQml\t%s\t-\t-\tjs\tsingleton ", name, name);
	for (char* l = strtok_r(s, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
		char *k = strsep(&l, "\t"), *t = strsep(&l, "\t");
		if (!t || !l) continue;
		if (!strcmp(t, "function")) line("method\tQtQml/%s\t%s\t%s", name, k, l);
		else if (!strcmp(t, "number")) line("enum\tQtQml/%s\t%s\t%s", name, k, l);
		else line("prop\tQtQml/%s\t%s\tvar\tro", name, k);
	}
	free(s);
}
static void value_types(void) { // point, color, ...: plain JS objects here, listed as value/NAME
	static const char probe[] =
	    "Object.entries({color: Qt.rgba(1, 0, 0, 1), point: Qt.point(1, 2), size: Qt.size(1, 2), rect: Qt.rect(1, 2, 3, 4), vector2d: Qt.vector2d(1, 2),"
	    "vector3d: Qt.vector3d(1, 2, 3), vector4d: Qt.vector4d(1, 2, 3, 4), quaternion: Qt.quaternion(1, 0, 0, 0), matrix4x4: Qt.matrix4x4()}).map(([t, v]) => {"
	    "const r = [t]; for (let o = v; o && o !== Object.prototype; o = Object.getPrototypeOf(o))"
	    "for (const k of Object.getOwnPropertyNames(o)) if (k !== 'constructor') r.push((typeof v[k] === 'function' ? 'm:' : 'p:') + k);"
	    "return r.join('\\t')}).join('\\n')";
	JSValue v = JS_Eval(js, probe, sizeof probe - 1, "<dump>", JS_EVAL_TYPE_GLOBAL);
	if (JS_IsException(v)) js_report("value types");
	char *s = js_cstr(v), *save;
	JS_FreeValue(js, v);
	for (char* l = strtok_r(s, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
		char* t = strsep(&l, "\t");
		line("type\tvalue/%s\tvalue\t%s\t-\t-\tjs\t", t, t);
		for (char* k; (k = strsep(&l, "\t"));)
			if (*k == 'm') line("method\tvalue/%s\t%s\t0", t, k + 2);
			else line("prop\tvalue/%s\t%s\tvar\trw", t, k + 2);
	}
	free(s);
}
static int cmp(const void* a, const void* b) { return strcmp(*(char* const*) a, *(char* const*) b); }

int main(void) {
	log_out = stderr; // stdout is the dump
	shell.config = xstrdup("/dump/shell.qml");
	shell.dir = xstrdup("/dump");
	loop_init();
	engine_init();
	reg_all();
	for (int i = 0; i < all_types.n; i++) id_add(all_types.d[i], all_types.d[i]->module, all_types.d[i]->name);
	Vec(struct { Doc* d; char *module, *name; }) docs = {0};
	int bad = 0;
	for (const EmbedFile* f = embed_files; f->path; f++) {
		if (!ends_with(f->path, ".qml") || starts_with(f->path, "Quickshell/Internal/")) continue;
		char *path = xasprintf("builtin:%s", f->path), *e = NULL, *module = xstrdup(f->path);
		Doc* d = doc_load(path, &e);
		if (!d) fprintf(stderr, "dump_types: %s: %s\n", f->path, e ? e : "not loaded"), bad = 1;
		char* slash = strrchr(module, '/');
		*slash = 0;
		char* name = xstrndup(slash + 1, strlen(slash + 1) - 4);
		for (char* c = module; *c; c++)
			if (*c == '/') *c = '.';
		if (d) {
			typeof(*docs.d) x = {d, module, name};
			id_add(d, module, name);
			vec_push(&docs, x);
		}
		free(path);
	}
	for (int i = 0; i < all_types.n; i++) native(all_types.d[i]);
	for (int i = 0; i < docs.n; i++) qml_file(docs.d[i].d, docs.d[i].module, docs.d[i].name);
	js_global("Qt", "Qt");
	js_global("Locale", "Locale");
	js_global("Locale", "Qt.locale()"); // the reference describes both under one name
	value_types();
	qsort(lines.d, (size_t) lines.n, sizeof *lines.d, cmp);
	for (int i = 0; i < lines.n; i++)
		if (!i || strcmp(lines.d[i], lines.d[i - 1])) puts(lines.d[i]);
	fflush(stdout);
	_exit(bad); // nothing was started that needs shutting down
}
