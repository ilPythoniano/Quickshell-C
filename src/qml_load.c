// qml_load: documents, imports, type resolution and component instantiation.
#include "enums_extra.h"
#include "engine_int.h"
#include "loop.h"
#include <stdarg.h>
#include <ctype.h>
#include <dirent.h>
#include <limits.h>

typedef struct { const char* path; const unsigned char* data; size_t len; } EmbedFile;
extern const EmbedFile embed_files[];
char* shell_root;
// Errors are logged, and the first one also explains why a component could not be created.
static char* why;
static void PRINTF(1, 2) load_err(const char* fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	char* s = NULL;
	if (vasprintf(&s, fmt, ap) < 0) s = NULL;
	va_end(ap);
	err("%s", s ? s : fmt);
	if (why) free(s);
	else why = s;
}
#undef err
#define err(...) load_err(__VA_ARGS__)
typedef Vec(Doc*) DocList;
static DocList docs; // every file read so far
enum { FILE_MAX = 16 << 20 };
static Doc* script_load(const char* path, char** error);

// Per-node results, cached on the AST.
typedef struct NodeInfo {
	TypeRef base;
	const Shape* shape;
	bool own;      // the node declares members, so it has its own shape
	bool failed, busy;
	Comp* comp;    // when the node is used as a Component body
} NodeInfo;

static const EmbedFile* embed_find(const char* path) {
	for (const EmbedFile* f = embed_files; f->path; f++)
		if (!strcmp(f->path, path)) return f;
	return NULL;
}
static bool embed_dir(const char* prefix) {
	size_t n = strlen(prefix);
	for (const EmbedFile* f = embed_files; f->path; f++)
		if (!strncmp(f->path, prefix, n) && f->path[n] == '/') return true;
	return false;
}

// ---- JS compilation ----------------------------------------------------------------
// All scripts of a document become one array literal, each function on its original line, so one parse
// compiles everything and stack traces carry real line numbers.
typedef struct { Buf b; int line, n; } Gen;
static void gen_fn(Gen* g, QValue* v, int kind) { // 0 expression, 1 handler, 2 method
	while (g->line < v->line) {
		buf_putc(&g->b, '\n');
		g->line++;
	}
	v->fn = g->n++;
	const char *s = v->str, *last = strrchr(s, '\n');
	const char* nl = strstr(last ? last : s, "//") ? "\n" : ""; // the code may end with a comment
	if (kind == 2 || v->is_func || !v->is_stmt) {
		if (kind == 1 && !v->is_func) buf_printf(&g->b, "function($s,$p){with($s){with($p){return (%s%s)}}},", s, nl);
		else buf_printf(&g->b, "function($s){with($s){return (%s%s)}},", s, nl);
	} else {
		// `var x = 1` right inside a `with` would write to a property x of the object: such code gets a function of its own.
		const char *in = strstr(s, "var") ? "return(()=>{" : "", *out = *in ? "})()" : "";
		if (kind == 1 && strstr(s, "arguments")) in = "return(function(){", out = "}).apply(this,Object.values($p))";
		buf_printf(&g->b, kind == 1 ? "function($s,$p){with($s){with($p){%s%s%s%s}}}," : "function($s){with($s){%s%s%s%s}},", in, s, nl, out);
	}
	for (const char* c = s; *c; c++) g->line += *c == '\n';
	g->line += *nl != 0;
}
static bool is_handler(const char* name) {
	const char* l = strrchr(name, '.');
	l = l ? l + 1 : name;
	return l[0] == 'o' && l[1] == 'n' && (isupper((unsigned char) l[2]) || l[2] == '_');
}
static void gen_node(Gen* g, QNode* n) {
	for (int i = 0; i < n->mem.n; i++) {
		QMember* m = &n->mem.d[i];
		if (m->kind == M_ALIAS) continue;
		if (m->val.kind == V_SCRIPT) gen_fn(g, &m->val, m->kind == M_FUNC ? 2 : m->kind == M_BIND && is_handler(m->name));
		if (m->val.obj) gen_node(g, m->val.obj);
		for (int k = 0; k < m->val.list.n; k++) gen_node(g, m->val.list.d[k]);
		if (m->obj) gen_node(g, m->obj);
	}
}
static bool doc_compile(Doc* d, char** error) {
	Gen g = {.line = 1};
	buf_puts(&g.b, "[");
	gen_node(&g, d->ast->root);
	buf_puts(&g.b, "]");
	JSValue a = JS_Eval(js, g.b.d, g.b.n, d->path, JS_EVAL_TYPE_GLOBAL);
	buf_free(&g.b);
	if (JS_IsException(a)) {
		JSValue e = JS_GetException(js);
		char *m = js_cstr(e), *st = js_prop_str(e, "stack");
		if (error) *error = xasprintf("%s: %s %s", d->path, m, st ? st : "");
		free(m);
		free(st);
		JS_FreeValue(js, e);
		return false;
	}
	d->nfns = g.n;
	d->fns = xcalloc((size_t) g.n, sizeof *d->fns);
	for (int i = 0; i < g.n; i++) d->fns[i] = js_at(a, i);
	JS_FreeValue(js, a);
	// The text lives on only as bytecode.
	return true;
}
static void drop_sources(QNode* n) {
	for (int i = 0; i < n->mem.n; i++) {
		QMember* m = &n->mem.d[i];
		if (m->val.kind == V_SCRIPT) {
			free(m->val.str);
			m->val.str = NULL;
		}
		if (m->val.obj) drop_sources(m->val.obj);
		for (int k = 0; k < m->val.list.n; k++) drop_sources(m->val.list.d[k]);
		if (m->obj) drop_sources(m->obj);
	}
}

// ---- Documents -----------------------------------------------------------------------
static void collect_inlines(Doc* d, QNode* n) {
	for (int i = 0; i < n->mem.n; i++) {
		QMember* m = &n->mem.d[i];
		if (m->kind == M_COMP) {
			Comp* c = xcalloc(1, sizeof *c);
			*c = (Comp) {.doc = d, .node = m->obj, .name = m->name};
			vec_push(&d->inlines, c);
		}
		if (m->val.obj) collect_inlines(d, m->val.obj);
		for (int k = 0; k < m->val.list.n; k++) collect_inlines(d, m->val.list.d[k]);
		if (m->obj) collect_inlines(d, m->obj);
	}
}
static void doc_imports(Doc* d, char** error) {
	for (int i = 0; i < d->ast->imports.n && !d->failed; i++) {
		QImport* im = &d->ast->imports.d[i];
		typeof(*d->imps.d) n = xcalloc(1, sizeof *n);
		n->as = im->as ? atom_of(im->as) : 0;
		const char* u = im->uri;
		char* bad = NULL;
		if (im->is_path) {
			char* p = url_to_path(u);
			char* full = p ? p : path_join(d->dir, u);
			n->dir = path_norm(full);
			free(full);
			if (ends_with(u, ".js") || ends_with(u, ".mjs")) {
				char* e = NULL;
				if (!(n->js = script_load(n->dir, &e))) bad = xasprintf("Script %s unavailable: %s", u, e ? e : "it did not load");
				free(e);
			} else if (d->path[0] == '/' && !is_dir(n->dir)) bad = xasprintf("\"%s\": no such directory", u);
		} else if (!strcmp(u, "qs") || starts_with(u, "qs.")) {
			char* rel = xstrdup(u[2] ? u + 3 : "");
			for (char* c = rel; *c; c++)
				if (*c == '.') *c = '/';
			char* full = path_join(shell_root ? shell_root : d->dir, rel);
			n->dir = path_norm(full);
			free(full);
			free(rel);
			if (!is_dir(n->dir)) bad = xasprintf("module \"%s\" is not installed", u);
		} else {
			if (starts_with(u, "QtQuick.Controls.") && strcmp(u, "QtQuick.Controls.impl")) u = "QtQuick.Controls"; // styles
			if (!strcmp(u, "QtQuick.Window")) u = "QtQuick"; // its types moved there long ago
			n->uri = u;
			char* rel = xstrdup(u);
			for (char* c = rel; *c; c++)
				if (*c == '.') *c = '/';
			if (!embed_dir(rel)) {
				char* dirs[] = {getenv("QML_IMPORT_PATH"), getenv("QML2_IMPORT_PATH"), shell_root};
				for (int k = 0; k < LEN(dirs) && !n->dir; k++) {
					char* list = xstrdup(dirs[k]);
					for (char *save, *t = strtok_r(list, ":", &save); t && !n->dir; t = strtok_r(NULL, ":", &save)) {
						char* p = path_join(t, rel);
						if (is_dir(p)) n->dir = p;
						else free(p);
					}
					free(list);
				}
				if (!n->dir && !module_exists(u) && !starts_with(u, "QtQml.")) warn("%s:%d: module \"%s\" is not available", d->path, im->line, u);
			}
			free(rel);
		}
		vec_push(&d->imps, n);
		if (!bad) continue;
		if (error && !*error) *error = xasprintf("%s:%d: %s", d->path, im->line, bad);
		free(bad);
		d->failed = true;
	}
}
static Doc* doc_from_source(const char* path, const char* src, size_t len, char** error) {
	Doc* d = xcalloc(1, sizeof *d);
	d->path = xstrdup(path);
	d->dir = path_dir(path);
	d->url = path[0] == '/' ? xasprintf("file://%s", path) : xstrdup(path);
	d->ast = qml_parse(src, len);
	if (d->ast->error) {
		if (error) *error = xasprintf("%s:%d: %s", path, d->ast->error_line, d->ast->error);
		d->failed = true;
		return d;
	}
	d->root = (Comp) {.doc = d, .node = d->ast->root, .name = NULL};
	char* base = xstrdup(path_base(path));
	char* dot = strrchr(base, '.');
	if (dot) *dot = 0;
	d->root.name = base;
	for (int i = 0; i < d->ast->pragmas.n; i++)
		if (!strcmp(d->ast->pragmas.d[i], "Singleton")) d->root.singleton = true;
	collect_inlines(d, d->ast->root);
	doc_imports(d, error);
	if (d->failed) return d;
	if (!doc_compile(d, error)) d->failed = true;
	drop_sources(d->ast->root);
	return d;
}
bool (*hook_preproc)(const char* code, char** error);
static char* preprocess(char* src) { // blanks what `//@ if CONDITION` ... `//@ endif` excludes, keeping line numbers
	Vec(bool) on = {0};
	bool masked = false;
	int line = 0;
	char* bad = NULL;
	for (char *p = src, *next; *p && !bad; p = next) {
		next = p + strcspn(p, "\n");
		char *end = next, *s = p;
		if (*next) next++;
		line++;
		while (s < end && (*s == ' ' || *s == '\t')) s++;
		if (starts_with(s, "//@ if ")) {
			char *code = xasprintf("%.*s", (int) (end - s - 7), s + 7), *e = NULL;
			bool yes = masked || !hook_preproc || hook_preproc(code, &e);
			if (e) bad = xasprintf("%d: Evaluating if: %s", line, e);
			free(e);
			free(code);
			vec_push(&on, masked || yes);
			if (!yes) masked = true;
			else if (masked) on.d[on.n - 1] = true;
		} else if (starts_with(s, "//@ endif")) {
			if (!on.n) bad = xasprintf("%d: endif without matching if", line);
			else if (!on.d[--on.n]) masked = false;
		} else if (masked) memset(p, ' ', (size_t) (end - p));
	}
	if (!bad && on.n) bad = xasprintf("%d: unclosed if", line);
	vec_free(&on);
	return bad;
}
static Doc* doc_known(const char* path, int kind) {
	for (int i = 0; i < docs.n; i++)
		if ((int) docs.d[i]->kind == kind && !strcmp(docs.d[i]->path, path)) return docs.d[i];
	return NULL;
}
static Doc* doc_blank(const char* path, int kind) { // neither has a tree of objects
	Doc* d = xcalloc(1, sizeof *d);
	d->kind = kind;
	d->path = xstrdup(path);
	d->dir = path_dir(path);
	d->ast = qml_parse("", 0);
	d->fn = d->ns = JS_UNDEFINED;
	vec_push(&docs, d);
	return d;
}
static Doc* doc_load_norm(const char* path, char** error) {
	Doc* known = doc_known(path, DOC_QML);
	if (known) {
		if (known->failed && error) *error = xasprintf("%s failed to load", path);
		return known->failed ? NULL : known;
	}
	size_t len;
	Doc* d;
	if (starts_with(path, "builtin:")) {
		const EmbedFile* f = embed_find(path + 8);
		if (!f) return NULL;
		d = doc_from_source(path, (const char*) f->data, f->len, error);
	} else {
		char* src = read_regular(path, FILE_MAX, &len);
		if (!src) {
			if (error) *error = xasprintf("%s: %m", path);
			return NULL;
		}
		char* bad = NULL;
		if (strstr(src, "//@ if ") || strstr(src, "//@ endif")) bad = preprocess(src);
		if (bad) { // still a document, so that the file is watched
			doc_blank(path, DOC_QML)->failed = true;
			if (error) *error = xasprintf("%s:%s", path, bad);
			free(bad);
			free(src);
			return NULL;
		}
		d = doc_from_source(path, src, len, error);
		free(src);
	}
	vec_push(&docs, d);
	return d->failed ? NULL : d;
}
Doc* doc_load(const char* path, char** error) { // one document per file, however its path is written
	if (*path != '/') return doc_load_norm(path, error);
	char* p = path_norm(path);
	Doc* d = doc_load_norm(p, error);
	free(p);
	return d;
}
void docs_each_file(void (*fn)(void* ud, const char* path), void* ud) {
	for (int i = 0; i < docs.n; i++)
		if (docs.d[i]->path[0] == '/') fn(ud, docs.d[i]->path);
}
int docs_count(void) { return docs.n; }

// ---- Type lookup -----------------------------------------------------------------------
static bool broken; // the last lookup found a file, but it does not load: no other one may take its place
static bool comp_from_file(const char* path, TypeRef* out) {
	char* e = NULL;
	Doc* d = doc_load(path, &e);
	if (e) {
		err("%s", e);
		free(e);
	}
	if (!d) return broken = true, false;
	*out = (TypeRef) {.comp = &d->root};
	return true;
}
static Doc* qmldir_load(const char* dir) { // NULL: there is none
	char* p = path_join(dir, "qmldir");
	Doc* d = doc_known(p, DOC_DIR);
	char* s = d ? NULL : read_regular(p, 1 << 20, NULL);
	if (s) d = doc_blank(p, DOC_DIR);
	free(p);
	for (char *save, *l = s ? strtok_r(s, "\n", &save) : NULL; l; l = strtok_r(NULL, "\n", &save)) { // [singleton|internal] Name [1.0] File.qml
		l[strcspn(l, "#")] = 0;
		char *w[4] = {0}, *sv2;
		int n = 0;
		for (char* t = strtok_r(l, " \t\r", &sv2); t && n < 4; t = strtok_r(NULL, " \t\r", &sv2)) w[n++] = t;
		int o = n && (!strcmp(w[0], "singleton") || !strcmp(w[0], "internal"));
		if (n < 2 + o || n > 3 + o || !isupper((unsigned char) *w[o]) || !(ends_with(w[n - 1], ".qml") || ends_with(w[n - 1], ".js") || ends_with(w[n - 1], ".mjs"))) continue;
		int major = 0, minor = 0;
		if (n == 3 + o) sscanf(w[1 + o], "%5d.%5d", &major, &minor);
		typeof(*d->map.d) e = {xstrdup(w[o]), xstrdup(w[n - 1]), n == 3 + o ? major * 100000 + minor : INT_MAX};
		vec_push(&d->map, e);
	}
	free(s);
	return d;
}
static const char* dir_map(const char* dir, const char* name) { // the file a qmldir gives for a type, the newest version of it
	Doc* d = qmldir_load(dir);
	int best = -1;
	for (int i = 0; d && i < d->map.n; i++)
		if (!strcmp(d->map.d[i].name, name) && (best < 0 || d->map.d[i].ver > d->map.d[best].ver)) best = i;
	return best < 0 ? NULL : d->map.d[best].file;
}
static bool dir_type(const char* dir, const char* name, TypeRef* out) {
	if (starts_with(dir, "builtin:")) {
		char* p = xasprintf("%s/%s.qml", dir, name);
		bool ok = embed_find(p + 8) && comp_from_file(p, out);
		free(p);
		return ok;
	}
	const char* file = dir_map(dir, name);
	if (file && !ends_with(file, ".qml")) return false;
	char* p = file ? path_join(dir, file) : xasprintf("%s/%s.qml", dir, name);
	bool ok = (file || file_exists(p)) && comp_from_file(p, out);
	free(p);
	return ok;
}
static bool module_type(const char* uri, const char* name, TypeRef* out) {
	TypeDef* t = type_find(uri, name);
	if (!t && (starts_with(uri, "QtQuick") || starts_with(uri, "QtQml."))) t = type_find("QtQml", name); // QtQuick re-exports QtQml
	if (!t && !strcmp(uri, "QtQml.Models")) t = type_find("QtQuick", name);
	if (t) {
		*out = (TypeRef) {.native = t};
		return true;
	}
	char* rel = xstrdup(uri);
	for (char* c = rel; *c; c++)
		if (*c == '.') *c = '/';
	char* p = xasprintf("builtin:%s/%s.qml", rel, name);
	bool ok = embed_find(p + 8) && comp_from_file(p, out);
	free(p);
	free(rel);
	return ok;
}
static bool imp_type(typeof(*((Doc*) 0)->imps.d) im, const char* name, TypeRef* out) {
	if (im->js) return false;
	if (im->uri && module_type(im->uri, name, out)) return true;
	return im->dir && dir_type(im->dir, name, out);
}
static bool file_inline(const TypeRef* file, const char* name, TypeRef* out) { // `File.InlineComponent`
	Doc* d = file->comp ? file->comp->doc : NULL;
	for (int i = 0; d && i < d->inlines.n; i++)
		if (!strcmp(d->inlines.d[i]->name, name)) return *out = (TypeRef) {.comp = d->inlines.d[i]}, true;
	return false;
}
bool doc_type(Doc* d, const char* name, TypeRef* out) {
	broken = false;
	const char* dot = strchr(name, '.');
	if (dot) {
		char ns[128], file[128];
		snprintf(ns, sizeof ns, "%.*s", (int) (dot - name), name);
		const char* in = strchr(dot + 1, '.'); // `Alias.File.InlineComponent`
		snprintf(file, sizeof file, "%.*s", (int) strcspn(dot + 1, "."), dot + 1);
		JSAtom a = atom_of(ns);
		TypeRef outer;
		for (int i = d->imps.n - 1; i >= 0 && !broken; i--)
			if (d->imps.d[i]->as == a && imp_type(d->imps.d[i], file, &outer)) return in ? file_inline(&outer, in + 1, out) : (*out = outer, true);
		return !broken && doc_type(d, ns, &outer) && file_inline(&outer, dot + 1, out);
	}
	for (int i = 0; i < d->inlines.n; i++)
		if (!strcmp(d->inlines.d[i]->name, name)) return *out = (TypeRef) {.comp = d->inlines.d[i]}, true;
	for (int i = d->imps.n - 1; i >= 0 && !broken; i--) // later imports win
		if (!d->imps.d[i]->as && imp_type(d->imps.d[i], name, out)) return true;
	// The document's own directory is imported implicitly, with the lowest precedence.
	return !broken && dir_type(d->dir, name, out);
}
static bool comp_base(const Comp* c, TypeRef* out) { return doc_type(c->doc, c->node->type, out); }

// ---- Scripts ------------------------------------------------------------------------------
static Doc* script_load(const char* path, char** error) {
	Doc* d = doc_known(path, DOC_SCRIPT);
	if (d) {
		if (d->failed) *error = xasprintf("%s failed to load", path);
		return d->failed ? NULL : d;
	}
	d = doc_blank(path, DOC_SCRIPT);
	size_t len;
	char* src = read_regular(path, FILE_MAX, &len);
	if (!src) {
		*error = xasprintf("%s: %m", path);
		d->failed = true;
		return NULL;
	}
	NameList names = {0};
	char* body = js_prepare_file(src, len, &names, &d->lib, d->ast);
	free(src);
	Buf b = {0};
	buf_puts(&b, "(function($s,$x){with($s){(()=>{$x.ns={"); // first of all: it may end with an exception
	for (int i = 0; i < names.n; i++) buf_printf(&b, "get %s(){return %s},set %s($v){%s=$v},", names.d[i], names.d[i], names.d[i], names.d[i]);
	buf_puts(&b, "};");
	buf_puts(&b, body);
	buf_puts(&b, "\n})()}})");
	for (int i = 0; i < names.n; i++) free(names.d[i]);
	vec_free(&names);
	free(body);
	d->fn = JS_Eval(js, b.d, b.n, path, JS_EVAL_TYPE_GLOBAL);
	buf_free(&b);
	if (JS_IsException(d->fn)) {
		JSValue e = JS_GetException(js);
		char *m = js_cstr(e), *st = js_prop_str(e, "stack");
		*error = xasprintf("%s: %s %s", path, m, st ? st : "");
		free(m);
		free(st);
		JS_FreeValue(js, e);
		d->fn = JS_UNDEFINED;
		d->failed = true;
	} else doc_imports(d, error);
	return d->failed ? NULL : d;
}
static JSValue script_names(Doc* s, Ctx* c, JSAtom as) { // what a script declares, for the instance of the document that `c` belongs to; `M.Tools` and `Tools` are two copies (as: M)
	Doc* by = c->doc; // every script that imports another has a copy of its own
	while ((c->part || !c->root) && c->parent) c = c->parent;
	if (s->lib && s->ctx) return JS_DupValue(js, s->ns); // undefined while it runs for the first time
	for (int i = 0; !s->lib && i < c->scripts.n; i++)
		if (c->scripts.d[i].script == s && c->scripts.d[i].by == by && c->scripts.d[i].as == as) return JS_DupValue(js, c->scripts.d[i].ns);
	if (!s->lib && c->root && !obj_alive(c->root)) return JS_UNDEFINED;
	// A library sees nothing of its users; other scripts see the ids and properties around them, and the imports unless they have their own.
	Ctx* in = s->lib ? ctx_new(NULL, s) : ctx_new(c, s->imps.n ? s : c->doc);
	if (s->lib) s->ctx = ctx_ref(in);
	else {
		typeof(*c->scripts.d) e = {s, by, as, JS_UNDEFINED};
		vec_push(&c->scripts, e);
	}
	ctx_ref(c);
	JSValue a[2] = {js_scope_new(NULL, in), JS_NewObject(js)};
	ctx_unref(in);
	JS_FreeValue(js, js_callv(s->fn, JS_UNDEFINED, 2, (JSValueConst*) a));
	JSValue r = js_prop(a[1], "ns");
	JS_FreeValue(js, a[0]);
	JS_FreeValue(js, a[1]);
	if (s->lib) s->ns = JS_DupValue(js, r);
	for (int i = 0; !s->lib && i < c->scripts.n; i++) // unless the instance went away meanwhile
		if (c->scripts.d[i].script == s && c->scripts.d[i].by == by && c->scripts.d[i].as == as) c->scripts.d[i].ns = JS_DupValue(js, r);
	ctx_unref(c);
	return r;
}
static void scripts_run(Ctx* c) { // as in Qt when the document is instantiated, used or not
	for (int i = 0; i < c->doc->imps.n; i++)
		if (c->doc->imps.d[i]->js) JS_FreeValue(js, script_names(c->doc->imps.d[i]->js, c, 0));
}
static Doc* dir_script(const char* dir, const char* name) { // named in a qmldir
	const char* file = starts_with(dir, "builtin:") ? NULL : dir_map(dir, name);
	if (!file || ends_with(file, ".qml")) return NULL;
	char *p = path_join(dir, file), *n = path_norm(p), *e = NULL;
	Doc* d = script_load(n, &e);
	if (e) err("%s", e);
	free(e);
	free(n);
	free(p);
	return d;
}

// ---- Type names as JS values --------------------------------------------------------------
typedef struct { QObj* scope; TypeRef t; Doc* doc; JSAtom ns; Ctx* ctx; } TypeJs; // ctx: of a namespace, whose scripts belong to an instance
static JSValue type_js(TypeRef t, QObj* scope, Doc* doc, JSAtom ns) {
	TypeJs* r = xmalloc(sizeof *r);
	*r = (TypeJs) {obj_ref(scope), t, doc, ns, NULL};
	JSValue v = JS_NewObjectClass(js, cls_type);
	JS_SetOpaque(v, r);
	return v;
}
static QObj* comp_instance(Comp* c) {
	if (!c->instance) {
		static int depth;
		if (++depth > 64) {
			depth--;
			return NULL;
		}
		char* e = NULL;
		Creation* cr = comp_begin(c, NULL, NULL, NULL, JS_UNDEFINED, &c->instance); // visible to itself while loading
		if (c->instance) c->instance->fl |= OF_DELEGATE; // not for scripts to destroy
		if (cr) comp_finish(cr);
		else err("cannot create singleton %s", c->name);
		free(e);
		depth--;
	}
	return c->instance;
}
static bool comp_has_enums(const Comp* c) {
	TypeRef b = {.comp = (Comp*) c};
	for (int depth = 0; b.comp && depth < 100; depth++) {
		c = b.comp;
		for (int i = 0; i < c->node->mem.n; i++)
			if (c->node->mem.d[i].kind == M_ENUM) return true;
		if (!comp_base(c, &b)) break;
	}
	return false;
}
QObj* type_instance(JSValueConst v) {
	TypeJs* t = JS_GetOpaque(v, cls_type);
	if (!t || t->ns) return NULL;
	if (t->t.native) return t->t.native->fl & TF_SINGLETON ? singleton(t->t.native) : NULL;
	return t->t.comp && t->t.comp->singleton ? comp_instance(t->t.comp) : NULL;
}
static JSValue type_value(TypeRef t, QObj* scope, Doc* d) {
	if (t.native && t.native->fl & TF_SINGLETON && !t.native->nenums) return obj_js(singleton(t.native));
	if (t.comp && t.comp->singleton && !comp_has_enums(t.comp)) return obj_js(comp_instance(t.comp));
	return type_js(t, scope, d, 0);
}
enum { N_EMPTY, N_NONE, N_TYPE, N_NS, N_JS };
bool doc_ident(Ctx* ctx, JSAtom a, QObj* scope, JSValue* out) {
	Doc* d = ctx->doc;
	if (d->ncount * 2 >= d->ncap) {
		typeof(d->names) old = d->names;
		int oc = d->ncap;
		d->ncap = oc ? oc * 2 : 32;
		d->names = xcalloc((size_t) d->ncap, sizeof *d->names);
		for (int i = 0; i < oc; i++)
			if (old[i].kind) {
				int h = (int) (old[i].a * 2654435761u >> 16) & (d->ncap - 1);
				while (d->names[h].kind) h = (h + 1) & (d->ncap - 1);
				d->names[h] = old[i];
			}
		free(old);
	}
	int h = (int) (a * 2654435761u >> 16) & (d->ncap - 1);
	while (d->names[h].kind && d->names[h].a != a) h = (h + 1) & (d->ncap - 1);
	if (!d->names[h].kind) {
		typeof(*d->names) e = {.a = a, .kind = N_NONE};
		for (int i = 0; i < d->imps.n; i++)
			if (d->imps.d[i]->as == a && a) {
				e.js = d->imps.d[i]->js;
				e.kind = e.js ? N_JS : N_NS;
			}
		if (e.kind == N_NONE && atom_upper(a)) {
			if (doc_type(d, atom_str(a), &e.t)) e.kind = N_TYPE;
			for (int i = d->imps.n - 1; i >= -1 && e.kind == N_NONE; i--) {
				const char* dir = i < 0 ? d->dir : d->imps.d[i]->as || d->imps.d[i]->js ? NULL : d->imps.d[i]->dir;
				if (dir && (e.js = dir_script(dir, atom_str(a)))) e.kind = N_JS;
			}
		}
		// Loading types may have grown this very table.
		h = (int) (a * 2654435761u >> 16) & (d->ncap - 1);
		while (d->names[h].kind && d->names[h].a != a) h = (h + 1) & (d->ncap - 1);
		if (!d->names[h].kind) d->ncount++;
		d->names[h] = e;
	}
	switch (d->names[h].kind) {
	case N_TYPE: *out = type_value(d->names[h].t, scope, d); return true;
	case N_NS:
		*out = type_js((TypeRef) {0}, scope, d, a);
		((TypeJs*) JS_GetOpaque(*out, cls_type))->ctx = ctx_ref(ctx);
		return true;
	case N_JS: *out = script_names(d->names[h].js, ctx, 0); return true;
	default: return false;
	}
}
static const char* find_line(const char* at, const char* end, char first, const char* name) { // "\n" first name, then what follows it
	size_t n = strlen(name);
	while ((at = memchr(at, '\n', (size_t) (end - at))) && ++at < end)
		if ((!first || *at == first) && !strncmp(at + !!first, name, n) && (at[!!first + n] == ' ' || at[!!first + n] == '\n')) return at + !!first + n;
	return NULL;
}
bool enum_extra(const char* type, const char* name, int* v) {
	const char *all = enums_extra + sizeof enums_extra - 1, *at = isupper((unsigned char) *name) ? find_line(enums_extra, all, '#', type) : NULL;
	const char* hit = at ? find_line(at, strstr(at, "\n#"), 0, name) : NULL;
	return hit && (*v = atoi(hit), true);
}
static bool find_enum(TypeRef t, const char* name, int* v) {
	for (int depth = 0; t.comp && depth < 100; depth++) {
		const char* file = strrchr(t.comp->doc->path, '/');
		if (file && starts_with(t.comp->doc->path, "builtin:") && t.comp == &t.comp->doc->root) {
			char type[64];
			snprintf(type, sizeof type, "%.*s", (int) strcspn(file + 1, "."), file + 1);
			if (enum_extra(type, name, v)) return true;
		}
		QNode* n = t.comp->node;
		for (int i = 0; i < n->mem.n; i++)
			if (n->mem.d[i].kind == M_ENUM)
				for (int k = 0; k < n->mem.d[i].params.n; k++)
					if (!strcmp(n->mem.d[i].params.d[k].name, name)) return *v = (int) n->mem.d[i].evals.d[k], true;
		TypeRef b;
		if (!comp_base(t.comp, &b)) return false;
		t = b;
	}
	for (TypeDef* n = t.native; n; n = n->super) {
		for (int i = 0; i < n->nenums; i++)
			if (!strcmp(n->enums[i].name, name)) return *v = n->enums[i].v, true;
		if (enum_extra(n->name, name, v)) return true;
	}
	return false;
}
static JSValue enum_group(TypeRef t, const char* name) { // `Type.EnumName` for QML enums
	for (int depth = 0; t.comp && depth < 100; depth++) {
		QNode* n = t.comp->node;
		for (int i = 0; i < n->mem.n; i++)
			if (n->mem.d[i].kind == M_ENUM && !strcmp(n->mem.d[i].name, name)) {
				JSValue o = JS_NewObject(js);
				for (int k = 0; k < n->mem.d[i].params.n; k++) js_set(o, n->mem.d[i].params.d[k].name, JS_NewInt32(js, (int) n->mem.d[i].evals.d[k]));
				return o;
			}
		TypeRef b;
		if (!comp_base(t.comp, &b)) break;
		t = b;
	}
	return JS_UNDEFINED;
}
static JSValue enum_to_string(JSContext* c, JSValueConst self, int argc, JSValueConst* argv, int magic, JSValueConst* data) {
	TypeJs* t = JS_GetOpaque(data[0], cls_type);
	int v = js_int(ARG(0));
	for (int i = 0; t && t->t.native && i < t->t.native->nenums; i++)
		if (t->t.native->enums[i].v == v) {
			Buf b = {0};
			for (const char* s = t->t.native->enums[i].name; *s; s++) {
				if (b.n && isupper((unsigned char) *s) && islower((unsigned char) s[-1])) buf_putc(&b, ' ');
				buf_putc(&b, *s);
			}
			JSValue r = js_strn(b.d, b.n);
			buf_free(&b);
			return r;
		}
	return js_str("Unknown");
}
bool js_instance_of(QObj* o, JSValueConst v) {
	TypeJs* t = JS_GetOpaque(v, cls_type);
	if (!t || !obj_alive(o)) return false;
	if (t->t.native) return obj_isa(o, t->t.native);
	for (int i = 0; i < o->nlv; i++)
		if (o->lv[i].ctx->root == o && t->t.comp && o->lv[i].ctx->doc == t->t.comp->doc) {
			NodeInfo* ni = t->t.comp->node->compiled;
			if (ni && (!ni->own || o->lv[i].shape == ni->shape)) return true;
		}
	return false;
}
static JSValue has_instance(JSContext* c, JSValueConst self, int argc, JSValueConst* argv) { return JS_NewBool(js, js_instance_of(js_obj(ARG(0)), self)); }
static JSAtom at_hasinst, at_tostring;
static bool type_member(TypeJs* t, JSAtom a, Target* out) {
	QObj* o = NULL;
	if (t->t.native && t->t.native->fl & TF_SINGLETON) o = singleton(t->t.native);
	else if (t->t.native && t->t.native->attached && obj_alive(t->scope)) o = attached_get(t->scope, t->t.native, true);
	else if (t->t.comp && t->t.comp->singleton) o = comp_instance(t->t.comp);
	else if (t->t.comp && &t->t.comp->doc->root == t->t.comp && starts_with(t->t.comp->doc->path, "builtin:") && obj_alive(t->scope)) { // a control written in QML, attached part in C
		const char* f = strrchr(t->t.comp->doc->path, '/') + 1;
		char name[64];
		snprintf(name, sizeof name, "%.*s", (int) strcspn(f, "."), f);
		TypeDef* at = attached_type(atom_of(name));
		if (at) o = attached_get(t->scope, at, true);
	}
	*out = (Target) {.o = o};
	return o && target_step(out, a);
}
static JSValue type_get(JSContext* c, JSValueConst v, JSAtom a, JSValueConst recv) {
	TypeJs* t = JS_GetOpaque(v, cls_type);
	if (!t) return JS_UNDEFINED;
	if (a == at_hasinst) return JS_NewCFunction(js, has_instance, "hasInstance", 1);
	const char* s = atom_str(a);
	if (t->ns) {
		for (int i = t->doc->imps.n - 1; i >= 0; i--) {
			TypeRef r;
			if (t->doc->imps.d[i]->as == t->ns && imp_type(t->doc->imps.d[i], s, &r)) return type_value(r, t->scope, t->doc);
		}
		for (int i = t->doc->imps.n - 1; i >= 0; i--) {
			struct ImpNs* im = t->doc->imps.d[i];
			Doc* f = im->as == t->ns && im->dir && !im->js && isupper((unsigned char) *s) ? dir_script(im->dir, s) : NULL;
			if (f) return script_names(f, t->ctx, t->ns);
		}
		return JS_UNDEFINED;
	}
	int e;
	if (isupper((unsigned char) s[0])) {
		if (find_enum(t->t, s, &e)) return JS_NewInt32(js, e);
		JSValue g = enum_group(t->t, s);
		if (!JS_IsUndefined(g)) return g;
		if (t->t.comp) // `File.Inline`
			for (int i = 0; i < t->t.comp->doc->inlines.n; i++)
				if (!strcmp(t->t.comp->doc->inlines.d[i]->name, s)) return type_js((TypeRef) {.comp = t->t.comp->doc->inlines.d[i]}, t->scope, t->doc, 0);
	}
	if (a == at_tostring && t->t.native && t->t.native->fl & TF_ENUM_TOSTRING) {
		bool own = false; // a type may bring its own version
		for (int i = 0; i < t->t.native->nmethods; i++) own |= !strcmp(t->t.native->methods[i].name, "toString");
		if (!own) return JS_NewCFunctionData(js, enum_to_string, 1, 0, 1, (JSValueConst*) &v);
	}
	Target m;
	if (type_member(t, a, &m)) return target_read(&m);
	if (t->t.native && t->t.native->nenums) // Quickshell groups enums under their type: `FileViewError.FileNotFound`, `Easing.Type.X`
		if (!strcmp(s, "Type")) return JS_DupValue(js, v);
	return JS_UNDEFINED;
}
static int type_set(JSContext* c, JSValueConst v, JSAtom a, JSValueConst val, JSValueConst recv, int fl) {
	TypeJs* t = JS_GetOpaque(v, cls_type);
	Target m;
	if (!t || t->ns || !type_member(t, a, &m)) return js_throw("Cannot assign to non-existent property \"%s\"", atom_str(a)), -1;
	return target_write(&m, val) ? 1 : -1;
}
static int type_has(JSContext* c, JSValueConst v, JSAtom a) {
	JSValue r = type_get(c, v, a, v);
	bool h = !JS_IsUndefined(r);
	JS_FreeValue(js, r);
	return h;
}
static int type_own(JSContext* c, JSPropertyDescriptor* d, JSValueConst v, JSAtom a) {
	JSValue r = type_get(c, v, a, v);
	if (JS_IsUndefined(r)) return 0;
	if (d) *d = (JSPropertyDescriptor) {JS_PROP_C_W_E, r, JS_UNDEFINED, JS_UNDEFINED};
	else JS_FreeValue(js, r);
	return 1;
}
static void type_fin(JSRuntime* r, JSValueConst v) {
	TypeJs* t = JS_GetOpaque(v, cls_type);
	if (t) obj_unref(t->scope), ctx_unref(t->ctx);
	free(t);
}
void type_class_init(void) {
	static const JSClassExoticMethods ex = {.get_own_property = type_own, .has_property = type_has, .get_property = type_get, .set_property = type_set};
	JSClassDef cd = {"QmlType", .finalizer = type_fin, .exotic = (JSClassExoticMethods*) &ex};
	JS_NewClassID(rt, &cls_type);
	JS_NewClass(rt, cls_type, &cd);
	JS_SetClassProto(js, cls_type, JS_NULL);
	JSValue g = JS_GetGlobalObject(js), S = JS_GetPropertyStr(js, g, "Symbol"), h = JS_GetPropertyStr(js, S, "hasInstance");
	at_hasinst = JS_ValueToAtom(js, h);
	at_tostring = atom_of("toString");
	JS_FreeValue(js, h);
	JS_FreeValue(js, S);
	JS_FreeValue(js, g);
}

// ---- Node compilation -----------------------------------------------------------------------
static VType decl_type(const char* t, bool* is_comp) {
	static const struct { const char* n; VType t; } map[] = {{"int", T_INT}, {"real", T_REAL}, {"double", T_REAL}, {"bool", T_BOOL},
	    {"string", T_STR}, {"color", T_COLOR}, {"url", T_URL}};
	for (int i = 0; i < LEN(map); i++)
		if (!strcmp(t, map[i].n)) return map[i].t;
	*is_comp = !strcmp(t, "Component");
	const char* l = strrchr(t, '.');
	return isupper((unsigned char) (l ? l[1] : t[0])) ? T_OBJ : T_VAR; // var, date, point, rect, font, ...
}
static NodeInfo* node_info(Doc* d, QNode* n) {
	NodeInfo* ni = n->compiled;
	if (ni) {
		if (ni->busy) {
			err("%s:%d: %s is instantiated recursively", d->path, n->line, n->type);
			return NULL;
		}
		return ni->failed ? NULL : ni;
	}
	ni = n->compiled = xcalloc(1, sizeof *ni);
	ni->busy = true;
	const Shape* base = NULL;
	if (!doc_type(d, n->type, &ni->base)) err(broken ? "%s:%d: Type %s unavailable" : "%s:%d: %s is not a type", d->path, n->line, n->type);
	else if (ni->base.native) base = type_shape(ni->base.native);
	else {
		NodeInfo* b = node_info(ni->base.comp->doc, ni->base.comp->node);
		if (b) base = b->shape;
	}
	ni->busy = false;
	if (!base) {
		ni->failed = true;
		return NULL;
	}
	Shape* s = NULL;
	for (int i = 0; i < n->mem.n; i++) {
		QMember* m = &n->mem.d[i];
		if (m->kind == M_BIND || m->kind == M_CHILD || m->kind == M_COMP || m->kind == M_ENUM) continue;
		if (!s) s = shape_new(base, d);
		if (m->kind == M_PROP) {
			bool comp = false;
			VType t = m->is_list ? T_VAR : decl_type(m->type, &comp);
			SlotInfo* si = shape_add_prop(s, m->name, t, comp ? PF_COMP : 0);
			si->qml = true;
			si->js_list = m->is_list;
			if (t == T_VAR && !m->is_list) si->value = (int8_t) (!strcmp(m->type, "date") ? -1 : !strcmp(m->type, "font") ? -2 : value_kind(m->type) + 1);
			si->required = m->required;
			si->decl = m;
			if (m->is_default) s->def = si->name;
		} else if (m->kind == M_ALIAS) {
			SlotInfo* si = shape_add_prop(s, m->name, (VType) T_ALIAS, 0);
			si->decl = m;
			if (m->is_default) s->def = si->name;
		} else if (m->kind == M_SIGNAL) {
			Buf b = {0};
			for (int k = 0; k < m->params.n; k++) buf_printf(&b, "%s%s", k ? "," : "", m->params.d[k].name);
			shape_add_sig(s, m->name, b.d);
			shape_add_mem(s, atom_of(m->name), K_SIGNAL, SIG_BASE + s->sigs.n - 1)->decl = m;
		} else if (m->kind == M_FUNC) {
			SlotInfo* si = xcalloc(1, sizeof *si); // hidden slot caching the closure
			*si = (SlotInfo) {.cname = m->name, .t = T_VAR, .fl = PF_SILENT};
			vec_push(&s->slots, si);
			Mem* e = shape_add_mem(s, atom_of(m->name), K_FUNC, s->slots.n - 1);
			e->fn = m->val.fn;
			e->decl = m;
		} else if (m->kind == M_REQUIRED) {
			const Mem* e = shape_find(s, atom_of(m->name));
			if (e && e->k == K_PROP) {
				SlotInfo* si = xmalloc(sizeof *si);
				*si = *s->slots.d[e->idx];
				si->required = true;
				s->slots.d[e->idx] = si;
			} else warn("%s:%d: required property \"%s\" does not exist", d->path, m->line, m->name);
		}
	}
	for (int i = 0; i < n->mem.n; i++) // most objects have no objectName, so only those that do carry the slot
		if (n->mem.d[i].kind == M_BIND && (!strcmp(n->mem.d[i].name, "objectName") || !strcmp(n->mem.d[i].name, "onObjectNameChanged")) && !shape_find(base, atom_of("objectName"))) {
			if (!s) s = shape_new(base, d);
			shape_add_prop(s, "objectName", T_STR, 0);
			break;
		}
	if (base->type && base->type->fl & TF_ANYPROP)
		for (int i = 0; i < n->mem.n; i++) {
			QMember* m = &n->mem.d[i];
			if ((m->kind != M_BIND && m->kind != M_CHILD) || !m->name || strchr(m->name, '.') || shape_find(s ? s : base, atom_of(m->name))) continue;
			if (!s) s = shape_new(base, d);
			shape_add_prop(s, m->name, T_VAR, 0);
		}
	if (s) s->qml_name = ni->base.comp ? ni->base.comp->name : n->type;
	ni->own = s != NULL;
	ni->shape = s ? s : base;
	return ni;
}

// ---- Instantiation ------------------------------------------------------------------------
struct Creation {
	Vec(QObj*) objs;
	Vec(QObj*) bound; // whatever got a binding, `objs` or something they own
	Vec(struct { QObj* o; int key; bool lit; JSValueConst fn; QObj* self; Ctx* ctx; }) hands;
	Vec(struct { QObj* o; int slot; }) given; // required properties that were set
	QObj* root;
	Doc* doc;
	bool failed;
};
static QObj* build(Creation* cr, Doc* d, QNode* n, Ctx* ctx, QObj* parent, bool root);

static JSValue literal(const QValue* v) {
	switch (v->kind) {
	case V_NUM: return JS_NewNumber(js, v->num);
	case V_BOOL: return JS_NewBool(js, v->num != 0);
	case V_STR: return js_str(v->str);
	default: return JS_NULL;
	}
}
static Comp* node_comp(Doc* d, QNode* n) {
	NodeInfo* ni = n->compiled;
	if (!ni && !(ni = node_info(d, n))) return NULL;
	if (!ni->comp) {
		ni->comp = xcalloc(1, sizeof(Comp));
		*ni->comp = (Comp) {.doc = d, .node = n};
	}
	return ni->comp;
}
static bool is_component_node(Doc* d, QNode* n) {
	TypeRef t;
	const char* l = strrchr(n->type, '.');
	l = l ? l + 1 : n->type;
	return (!strcmp(l, "Component") || !strcmp(l, "DelegateChooser")) && doc_type(d, n->type, &t) && t.native && (t.native == &t_component || t.native->super == &t_component);
}
// An object literal used as the value of `slot`, which may want a Component.
static QObj* build_value(Creation* cr, Doc* d, QNode* n, Ctx* ctx, QObj* owner, const SlotInfo* si) {
	if (si && si->fl & PF_COMP && !is_component_node(d, n)) {
		Comp* c = node_comp(d, n);
		return c ? component_new(c, ctx, owner) : NULL;
	}
	return build(cr, d, n, ctx, owner, false);
}
static void assign(Creation* cr, Doc* d, Ctx* ctx, QObj* self, Target t, const QValue* v, const char* name, bool decl) {
	if (!target_settle(&t)) {
		warn("%s:%d: cannot resolve \"%s\"", d->path, v->line, name);
		return;
	}
	if (t.m && t.m->k != K_PROP) {
		warn("%s:%d: Cannot assign to \"%s\"", d->path, v->line, name);
		return;
	}
	const SlotInfo* si = t.m ? slot_info(t.o, t.m->idx) : NULL;
	if (!si && !t.g) {
		warn("%s:%d: Cannot assign a value to object \"%s\"", d->path, v->line, name);
		return;
	}
	if (si && si->fl & PF_RO && !decl) {
		warn("%s:%d: \"%s\" is a read-only property", d->path, v->line, name);
		return;
	}
	bind_remove(t.o, si ? t.m->idx : -1, t.g);
	if (si && si->required) {
		typeof(*cr->given.d) g = {t.o, t.m->idx};
		vec_push(&cr->given, g);
	}
	switch (v->kind) {
	case V_NONE: return;
	case V_SCRIPT:
		bind_new(t.o, si ? t.m->idx : -1, t.g, JS_DupValue(js, d->fns[v->fn]), obj_scope(self, ctx), self, d, false)->held = true;
		if (!cr->bound.n || cr->bound.d[cr->bound.n - 1] != t.o) vec_push(&cr->bound, obj_ref(t.o));
		return;
	case V_OBJ: case V_LIST: {
		if (!si) break;
		int n = v->kind == V_OBJ ? 1 : v->list.n;
		// lists grow: every child of a default property, and what the base type listed, stays
		JSValue arr = !si->js_list ? JS_UNDEFINED : JS_IsArray(val_js(&t.o->v[t.m->idx])) ? JS_DupValue(js, val_js(&t.o->v[t.m->idx])) : JS_NewArray(js);
		for (int i = 0; i < n; i++) {
			QObj* k = build_value(cr, d, v->kind == V_OBJ ? v->obj : v->list.d[i], ctx, t.o, si);
			if (!k) continue;
			if (si->js_list) js_push(arr, obj_js(k));
			else if (si->t == T_LIST) list_append(t.o, t.m->idx, k);
			else if (si->t == T_VAR) set_slot(t.o, t.m->idx, v_js(obj_js(k)), SET_DIRECT);
			else set_slot(t.o, t.m->idx, v_obj(obj_ref(k)), SET_DIRECT);
		}
		if (si->js_list) set_slot(t.o, t.m->idx, v_js(arr), SET_DIRECT), slot_notify(t.o, t.m->idx);
		return;
	}
	default: {
		if (!si) break;
		JSValue j = literal(v);
		Val x;
		if (si->js_list && v->kind != V_NULL) {
			JSValue a = JS_NewArray(js);
			js_push(a, JS_DupValue(js, j));
			set_slot(t.o, t.m->idx, v_js(a), SET_DIRECT);
		} else if (val_from_js(j, si->t, d, &x)) set_slot(t.o, t.m->idx, x, SET_DIRECT);
		else warn("%s:%d: Invalid property assignment for \"%s\"", d->path, v->line, name);
		JS_FreeValue(js, j);
		return;
	}
	}
	warn("%s:%d: Invalid property assignment for \"%s\"", d->path, v->line, name);
}
// Members kept for later instead of being bound: PropertyChanges values, `script:` bodies (anim.c).
__attribute__((weak)) bool anim_member(QObj* o, QMember* m, Doc* d, Ctx* ctx) { return false; }
static void bind_member(Creation* cr, Doc* d, Ctx* ctx, QObj* o, QMember* m) {
	if (anim_member(o, m, d, ctx)) return;
	char buf[256];
	snprintf(buf, sizeof buf, "%s", m->name);
	Target t = {.o = o};
	char* rest = buf;
	TypeRef ns; // `Alias.Type.prop`: drop the import alias
	char* dot;
	if (isupper((unsigned char) buf[0]) && (dot = strchr(buf, '.'))) {
		char* dot2 = strchr(dot + 1, '.');
		if (dot2 && isupper((unsigned char) dot[1])) {
			*dot2 = 0;
			if (doc_type(d, buf, &ns)) rest = dot + 1;
			*dot2 = '.';
		}
	}
	char* last = strrchr(rest, '.');
	if (last) {
		*last = 0;
		if (!target_path(&t, rest)) {
			warn("%s:%d: Cannot assign to non-existent property \"%s\"", d->path, m->line, m->name);
			return;
		}
		last++;
	} else last = rest;
	if (is_handler(last)) {
		if (t.m) { // handler on an object held by a property: `anchor.onAnchoring`
			target_settle(&t);
			QObj* k = t.m && t.m->k == K_PROP && slot_type(t.o, t.m->idx) == T_OBJ ? slot_obj(t.o, t.m->idx) : NULL;
			t = (Target) {.o = k};
		}
		int key = -1;
		if (t.g) {
			char sig[128];
			snprintf(sig, sizeof sig, "%s", last + 2);
			char* first = sig + strspn(sig, "_");
			*first = (char) tolower((unsigned char) *first);
			Target s = t;
			size_t l = strlen(sig);
			if (target_step(&s, atom_of(sig)) && s.m && s.m->k == K_SIGNAL) key = s.m->idx;
			else if (l > 7 && !strcmp(sig + l - 7, "Changed")) {
				sig[l - 7] = 0;
				s = t;
				if (target_step(&s, atom_of(sig)) && s.m && s.m->k == K_PROP) key = s.m->idx;
			}
		} else if (t.o) key = handler_key(t.o->shape, last);
		if (key < 0 && o->type == &t_connections && t.o == o && m->val.kind == V_SCRIPT) {
			connections_add(o, last, d->fns[m->val.fn], m->val.is_func, ctx);
			return;
		}
		if (key < 0 || m->val.kind != V_SCRIPT) {
			if (m->val.kind == V_SCRIPT) warn("%s:%d: Cannot assign to non-existent signal handler \"%s\"", d->path, m->line, m->name);
			return;
		}
		typeof(*cr->hands.d) h = {t.o, key, m->val.is_func, d->fns[m->val.fn], o, ctx};
		vec_push(&cr->hands, h);
		return;
	}
	if (!target_step(&t, atom_of(last))) {
		warn("%s:%d: Cannot assign to non-existent property \"%s\"", d->path, m->line, m->name);
		return;
	}
	assign(cr, d, ctx, o, t, &m->val, m->name, false);
}
// `def`: a file that declares a default property still puts its own children into the one of its base type.
static void add_child(Creation* cr, Doc* d, Ctx* ctx, QObj* o, QMember* m, const Shape* base) { // base: the shape whose default property takes the child
	QNode* n = m->obj;
	JSAtom def = base->def;
	if (n->on) {
		QObj* k = build(cr, d, n, ctx, o, false);
		Target t = {.o = o};
		if (!k) return;
		if (!target_path(&t, n->on) || !target_settle(&t) || !t.m || t.m->k != K_PROP || !k->type->set_target)
			warn("%s:%d: cannot attach %s to \"%s\"", d->path, n->line, n->type, n->on);
		else k->type->set_target(k, t.o, t.m->idx);
		return;
	}
	Target t = {.o = o};
	const Mem* dm = def ? shape_find(base, def) : NULL; // looked up in `base`: the document may redeclare the name
	if (dm && dm->k != K_GROUP) t.m = dm;
	else if (!def || !target_step(&t, def)) {
		build(cr, d, n, ctx, o, false); // no default property: plain ownership (QtObject children)
		return;
	}
	QValue v = {.kind = V_OBJ, .obj = n, .line = n->line};
	assign(cr, d, ctx, o, t, &v, atom_str(def), false);
}
static bool alias_pending(QObj* o, const char* name) { // `padding: 6` next to `property alias padding: inner.padding`
	char head[128];
	snprintf(head, sizeof head, "%.*s", (int) (strchrnul(name, '.') - name), name);
	const Mem* m = shape_find(o->shape, atom_of(head));
	return m && m->k == K_ALIAS && !o->v[m->idx].raw;
}
static bool is_plain(const QMember* m) { return m->kind == M_BIND && (m->val.kind == V_NUM || m->val.kind == V_STR || m->val.kind == V_BOOL || m->val.kind == V_NULL); }
static void hands_connect(Creation* cr, int from, int bound) {
	if (from == cr->hands.n) return;
	for (int i = bound; i < cr->bound.n; i++) // the handlers may read what is not evaluated yet; the tree of their document is whole
		for (Binding* b = cr->bound.d[i]->binds; b; b = b->next) b->held = false;
	for (int i = from; i < cr->hands.n; i++) {
		typeof(*cr->hands.d)* h = &cr->hands.d[i];
		if (obj_alive(h->o) && obj_alive(h->self)) hand_new(h->o, h->key, h->lit ? H_FUNCLIT : H_EXPR, JS_DupValue(js, h->fn), obj_scope(h->self, h->ctx), h->self);
	}
	cr->hands.n = from;
}
static QObj* build(Creation* cr, Doc* d, QNode* n, Ctx* ctx, QObj* parent, bool root) {
	NodeInfo* ni = node_info(d, n);
	if (!ni) {
		cr->failed = true;
		return NULL;
	}
	QObj* o;
	if (ni->base.native) {
		TypeDef* t = ni->base.native;
		if (t->fl & (TF_UNCREATABLE | TF_ATTACHED_ONLY | TF_SINGLETON)) {
			err("%s:%d: %s cannot be created", d->path, n->line, n->type);
			cr->failed = true;
			return NULL;
		}
		o = obj_alloc(type_shape(t), parent);
		vec_push(&cr->objs, obj_ref(o));
	} else {
		Comp* c = ni->base.comp;
		if (c->singleton || c->in == cr) {
			err(c->singleton ? "%s:%d: Composite Singleton Type %s is not creatable." : "%s:%d: %s is instantiated recursively", d->path, n->line, n->type);
			cr->failed = true;
			return NULL;
		}
		Creation* was = c->in;
		c->in = cr;
		Ctx* inner = ctx_new(ctx, c->doc);
		int mark = cr->hands.n, bmark = cr->bound.n;
		o = build(cr, c->doc, c->node, inner, parent, true);
		ctx_unref(inner);
		c->in = was;
		if (!o) return NULL;
		hands_connect(cr, mark, bmark); // the type's own handlers hear about the values given here
	}
	obj_extend(o, ni->shape, ctx);
	if (root) {
		ctx_set_root(ctx, o);
		if (!cr->root) cr->root = o;
		if (!ctx->part) scripts_run(ctx);
	}
	if (n->id) ctx_add_id(ctx, atom_of(n->id), o);
	if (o->type == &t_component) {
		Component* c = (Component*) o;
		for (int i = 0; i < n->mem.n; i++)
			if (n->mem.d[i].kind == M_CHILD) {
				c->comp = node_comp(d, n->mem.d[i].obj);
				if (!c->comp) cr->failed = true;
			}
		c->ctx = ctx_ref(ctx);
		return o;
	}
	int slot = ni->own ? ni->shape->super->slots.n : 0;
	Vec(QMember*) late = {0};
	for (int i = n->mem.n; i--;) { // plain values first and the last one first: the order handlers of the type see in Qt
		QMember* m = &n->mem.d[i];
		if (is_plain(m) && !(root && alias_pending(o, m->name))) bind_member(cr, d, ctx, o, m);
	}
	for (int i = 0; i < n->mem.n; i++) {
		QMember* m = &n->mem.d[i];
		switch (m->kind) {
		case M_PROP: {
			if (m->val.kind != V_NONE) {
				Mem tmp = {.k = K_PROP, .idx = slot, .name = o->shape->slots.d[slot]->name};
				const Mem* real = shape_find(o->shape, tmp.name);
				Target t = {.o = o, .m = real && real->idx == slot ? real : &tmp};
				assign(cr, d, ctx, o, t, &m->val, m->name, true);
			}
			if (m->readonly) o->shape->slots.d[slot]->fl |= PF_RO;
			slot++;
			break;
		}
		case M_ALIAS: case M_FUNC: slot++; break;
		case M_BIND:
			if (root && alias_pending(o, m->name)) vec_push(&late, m);
			else if (!is_plain(m)) bind_member(cr, d, ctx, o, m);
			break;
		case M_CHILD: add_child(cr, d, ctx, o, m, ni->own ? ni->shape->super : ni->shape); break;
		default: break;
		}
	}
	// Aliases may name any id of the document, so they resolve once its whole tree exists.
	if (root) {
		for (int i = 0; i < cr->objs.n; i++) {
			QObj* k = cr->objs.d[i];
			if (k->fl & OF_DEAD) continue;
			for (int l = 0; l < k->nlv; l++) {
				if (k->lv[l].ctx != ctx || !k->lv[l].shape->super || k->lv[l].shape->doc != d) continue;
				const Shape* s = k->lv[l].shape;
				for (int j = s->super->slots.n; j < s->slots.n; j++) {
					SlotInfo* si = s->slots.d[j];
					if ((int) si->t != T_ALIAS || k->v[j].raw) continue;
					char id[128];
					const char* path = si->decl->val.str;
					const char* dot = strchrnul(path, '.');
					snprintf(id, sizeof id, "%.*s", (int) (dot - path), path);
					QObj* tgt = ctx_id(ctx, atom_of(id));
					if (tgt) alias_init(k, j, tgt, *dot ? dot + 1 : NULL);
					else warn("%s:%d: Invalid alias reference. Unable to find id \"%s\"", d->path, si->decl->line, id);
				}
			}
		}
		for (int i = 0; i < late.n; i++) bind_member(cr, d, ctx, o, late.d[i]);
	}
	vec_free(&late);
	return o;
}

static JSValue var_getter; // (vars, name) => () => vars[name]
QObj* comp_extra;
static bool refuse; // docs_clear() has seen enough
Creation* comp_begin(Comp* c, Ctx* outer, QObj* parent, QObj* vars, JSValueConst props, QObj** out) {
	if (c->doc->gone || refuse || engine_closing) {
		warn("%s: nothing can be created any more: %s", c->doc->path, engine_closing ? "shutting down" : "the configuration was reloaded");
		if (out) *out = NULL;
		return NULL;
	}
	Creation* cr = xcalloc(1, sizeof *cr);
	cr->doc = c->doc;
	Ctx* ctx = ctx_new(outer, c->doc);
	if (vars) ctx_set_vars(ctx, vars);
	ctx->part = c != &c->doc->root && !c->name && outer && outer->doc == c->doc;
	Creation* was = c->in;
	c->in = cr;
	QObj* o = build(cr, c->doc, c->node, ctx, parent, true);
	c->in = was;
	ctx_unref(ctx);
	if (out) *out = o;
	if (!o || cr->failed) {
		if (o) obj_destroy(o);
		if (out) *out = NULL;
		for (int i = 0; i < cr->objs.n; i++) obj_unref(cr->objs.d[i]);
		vec_free(&cr->objs);
		vec_free(&cr->hands);
		vec_free(&cr->given);
	for (int i = 0; i < cr->bound.n; i++) obj_unref(cr->bound.d[i]);
	vec_free(&cr->bound);
		free(cr);
		return NULL;
	}
	if (parent) orphan_add(o, c->doc); // the parent was being destroyed
	for (int i = 0; i < cr->bound.n; i++) // the ids are all there now
		for (Binding* b = cr->bound.d[i]->binds; b; b = b->next) b->held = false;
	QObj* extra = comp_extra;
	comp_extra = NULL;
	if (vars) // required properties of the root are fed from the context
		for (int i = 0; i < o->shape->slots.n; i++) {
			SlotInfo* si = o->shape->slots.d[i];
			QObj* from = shape_find(vars->shape, si->name) ? vars : extra && shape_find(extra->shape, si->name) ? extra : NULL;
			if (!si->required || !from) continue;
			if (JS_IsUndefined(var_getter)) {
				const char* src = "(function($v,$n){return function(){return $v[$n]}})";
				var_getter = JS_Eval(js, src, strlen(src), "<vars>", JS_EVAL_TYPE_GLOBAL);
			}
			JSValue a[2] = {obj_js(from), js_str(si->cname)};
			JSValue f = js_callv(var_getter, JS_UNDEFINED, 2, (JSValueConst*) a);
			JS_FreeValue(js, a[0]);
			JS_FreeValue(js, a[1]);
			bind_remove(o, i, NULL);
			bind_new(o, i, NULL, f, JS_UNDEFINED, o, c->doc, true);
			typeof(*cr->given.d) g = {o, i};
			vec_push(&cr->given, g);
			vec_push(&cr->bound, obj_ref(o));
		}
	if (JS_IsObject(props)) {
		JSPropertyEnum* tab;
		uint32_t n;
		if (JS_GetOwnPropertyNames(js, &tab, &n, props, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) == 0) {
			for (uint32_t i = 0; i < n; i++) {
				const char* k = atom_str(tab[i].atom);
				JSValue v = JS_GetProperty(js, props, tab[i].atom);
				obj_set(o, k, v);
				int s = slot_find(o, k);
				typeof(*cr->given.d) g = {o, s};
				if (s >= 0) vec_push(&cr->given, g);
			}
			JS_FreePropertyEnum(js, tab, n);
		}
	}
	return cr;
}
void component_run_completed(QObj* o) {
	QObj* c = attached_get(o, &t_component, false);
	if (c) emit_name(c, "completed", 0, NULL);
}
void comp_finish(Creation* cr) {
	hands_connect(cr, 0, cr->bound.n);
	for (int i = 0; i < cr->objs.n; i++) {
		QObj* o = cr->objs.d[i];
		if (o->fl & OF_DEAD) continue;
		for (int s = 0; s < o->shape->slots.n; s++) {
			if (!o->shape->slots.d[s]->required) continue;
			bool ok = false;
			for (int k = 0; k < cr->given.n && !ok; k++) ok = cr->given.d[k].o == o && cr->given.d[k].slot == s;
			if (!ok) warn("%s: Required property %s was not initialized", cr->doc->path, o->shape->slots.d[s]->cname);
		}
	}
	for (int i = 0; i < cr->bound.n; i++)
		for (bool again = true; again && !(cr->bound.d[i]->fl & OF_DEAD);) { // evaluating may add or drop bindings
			again = false;
			for (Binding* b = cr->bound.d[i]->binds; b; b = b->next)
				if (b->pending && !b->evaluating) {
					bind_eval(b);
					again = true;
					break;
				}
		}
	for (int i = cr->objs.n - 1; i >= 0; i--) obj_complete(cr->objs.d[i]);
	for (int i = 0; i < cr->objs.n; i++) {
		if (!(cr->objs.d[i]->fl & OF_DEAD)) component_run_completed(cr->objs.d[i]);
		obj_unref(cr->objs.d[i]);
	}
	vec_free(&cr->objs);
	vec_free(&cr->hands);
	vec_free(&cr->given);
	for (int i = 0; i < cr->bound.n; i++) obj_unref(cr->bound.d[i]);
	vec_free(&cr->bound);
	free(cr);
}
static QObj* finish_kept(Creation* cr, QObj* o);
QObj* comp_create(Comp* c, Ctx* outer, QObj* parent, QObj* vars, JSValueConst props, char** error) {
	QObj* o;
	free(why);
	why = NULL;
	Creation* cr = comp_begin(c, outer, parent, vars, props, &o);
	if (!cr) {
		if (error) *error = why ? xstrdup(why) : xasprintf("%s: could not be created", c->doc->path);
		return NULL;
	}
	return finish_kept(cr, o);
}

static QObj* finish_kept(Creation* cr, QObj* o) { // Component.onCompleted may destroy the new object
	obj_ref(o);
	comp_finish(cr);
	bool alive = obj_alive(o);
	obj_unref(o);
	return alive ? o : NULL;
}

// ---- Component --------------------------------------------------------------------------
QObj* component_new(Comp* c, Ctx* ctx, QObj* parent) {
	QObj* o = obj_alloc(type_shape(&t_component), parent);
	((Component*) o)->comp = c;
	((Component*) o)->ctx = ctx_ref(ctx);
	obj_complete(o);
	return o;
}
Creation* component_begin(QObj* comp, QObj* parent, QObj* vars, JSValueConst props, QObj** out) {
	Component* c = (Component*) comp;
	*out = NULL;
	return obj_alive(comp) && obj_isa(comp, &t_component) && c->comp ? comp_begin(c->comp, c->ctx, parent, vars, props, out) : NULL;
}
QObj* component_create(QObj* comp, QObj* parent, QObj* vars, JSValueConst props) {
	QObj* o;
	Creation* cr = component_begin(comp, parent, vars, props, &o);
	return cr ? finish_kept(cr, o) : o;
}
QObj* component_from_url(const char* url, Doc* rel, QObj* parent) {
	char* p = url_to_path(url);
	if (!p && !strstr(url, ":") && rel) p = path_join(rel->dir, url);
	if (!p) {
		warn("cannot load \"%s\": only local files are supported", url);
		return NULL;
	}
	char *np = path_norm(p), *e = NULL;
	Doc* d = doc_load(np, &e);
	if (e) err("%s", e);
	free(e);
	free(p);
	free(np);
	return d ? component_new(&d->root, NULL, parent) : NULL;
}
extern void item_set_visual_parent(QObj* item, QObj* parent); // no-op for non-items
static JSValue m_create(QObj* o, int argc, JSValueConst* argv) {
	QObj* parent = js_obj(ARG(0));
	QObj* k;
	Creation* cr = component_begin(o, parent, NULL, ARG(1), &k);
	if (!cr) return JS_NULL;
	orphan_add(k, ((Component*) o)->comp->doc);
	item_set_visual_parent(k, parent);
	k = finish_kept(cr, k);
	return k ? obj_js(k) : JS_NULL;
}
static JSValue m_incubate(QObj* o, int argc, JSValueConst* argv) {
	JSValue r = JS_NewObject(js);
	js_set(r, "object", m_create(o, argc, argv));
	js_set(r, "status", JS_NewInt32(js, 1));
	return r;
}
static JSValue m_errstr(QObj* o, int argc, JSValueConst* argv) { return js_str(((Component*) o)->comp ? "" : "Component could not be loaded"); }
static void comp_init(QObj* o) {
	o->v[COMPONENT_STATUS].i = 1;
	o->v[COMPONENT_PROGRESS].d = 1;
}
static void comp_destroy(QObj* o) { ctx_unref(((Component*) o)->ctx); }
static const PropDef comp_props[] = {{COMPONENT_URL, "url", T_STR, PF_RO}, {COMPONENT_STATUS, "status", T_INT, PF_RO}, {COMPONENT_PROGRESS, "progress", T_REAL, PF_RO}};
static const MethodDef comp_methods[] = {{"createObject", m_create, 2}, {"incubateObject", m_incubate, 2}, {"errorString", m_errstr, 0}};
static const EnumDef comp_enums[] = {{"Null", 0}, {"Ready", 1}, {"Loading", 2}, {"Error", 3}, {"PreferSynchronous", 0}, {"Asynchronous", 1}};
static const SigDef comp_sigs[] = {{"completed", NULL}, {"destruction", NULL}};
TypeDef t_component_att = {.name = "ComponentAttached", .size = sizeof(QObj), SIGS(comp_sigs), .fl = TF_ATTACHED_ONLY};
TypeDef t_component = {.name = "Component", .module = "QtQml", .size = sizeof(Component), .nslots = COMPONENT_NSLOTS, PROPS(comp_props),
    METHODS(comp_methods), ENUMS(comp_enums), .init = comp_init, .destroy = comp_destroy, .attached = &t_component_att};

static Vec(Shape*) dead_shapes; // shapes of other documents may still refer to them
static void info_free(QNode* n) {
	NodeInfo* ni = n->compiled;
	if (ni) {
		if (ni->own) {
			Shape* s = (Shape*) ni->shape;
			for (int i = 0; i < s->slots.n; i++)
				if (i >= s->super->slots.n || s->slots.d[i] != s->super->slots.d[i]) free(s->slots.d[i]); // `required` redeclares inherited ones
			for (int i = s->super->sigs.n; i < s->sigs.n; i++) {
				free((char*) s->sigs.d[i]->params);
				free(s->sigs.d[i]);
			}
			vec_push(&dead_shapes, s);
		}
		free(ni->comp);
		free(ni);
	}
	n->compiled = NULL;
	for (int i = 0; i < n->mem.n; i++) {
		QMember* m = &n->mem.d[i];
		if (m->val.obj) info_free(m->val.obj);
		for (int k = 0; k < m->val.list.n; k++) info_free(m->val.list.d[k]);
		if (m->obj) info_free(m->obj);
	}
}
// Every object made from the documents must already be gone, but for orphans and singletons.
static void docs_clear(DocList* l) {
	int was = l->n;
	for (int pass = 0, n = -1; n != l->n; pass++) { // what is destroyed may load further documents
		refuse = pass >= 100 || l->n - was > 1000;
		n = l->n;
		for (int i = 0; i < n; i++) l->d[i]->gone = true;
		orphans_sweep(false);
		for (int i = n - 1; i >= 0; i--) {
			obj_destroy(l->d[i]->root.instance);
			l->d[i]->root.instance = NULL;
		}
	}
	refuse = false;
	for (int i = 0; i < l->n; i++) {
		Doc* d = l->d[i];
		for (int k = 0; k < d->nfns; k++) JS_FreeValue(js, d->fns[k]);
		if (d->kind != DOC_SCRIPT) continue;
		JS_FreeValue(js, d->fn);
		JS_FreeValue(js, d->ns);
		if (d->ctx) ctx_drop_scripts(d->ctx);
		ctx_unref(d->ctx);
	}
	JS_RunGC(rt); // closures still name shapes and documents
	for (int i = 0; i < l->n; i++) {
		Doc* d = l->d[i];
		if (d->ast->root) info_free(d->ast->root);
	}
	for (int i = 0; i < dead_shapes.n; i++) {
		Shape* s = dead_shapes.d[i];
		vec_free(&s->slots);
		vec_free(&s->sigs);
		vec_free(&s->m);
		free(s->hash);
		free(s);
	}
	vec_free(&dead_shapes);
	for (int i = 0; i < l->n; i++) {
		Doc* d = l->d[i];
		for (int k = 0; k < d->imps.n; k++) {
			free(d->imps.d[k]->dir);
			free(d->imps.d[k]);
		}
		vec_free(&d->imps);
		for (int k = 0; k < d->inlines.n; k++) free(d->inlines.d[k]);
		vec_free(&d->inlines);
		for (int k = 0; k < d->map.n; k++) {
			free(d->map.d[k].name);
			free(d->map.d[k].file);
		}
		vec_free(&d->map);
		free((char*) d->root.name);
		qml_doc_free(d->ast);
		free(d->names);
		free(d->fns);
		free(d->path);
		free(d->dir);
		free(d->url);
		free(d);
	}
	vec_free(l);
}
void docs_free(void) {
	docs_clear(&docs);
	free(why);
	why = NULL;
	JS_FreeValue(js, var_getter);
	var_getter = JS_UNDEFINED;
}
// Reloading: the running generation's documents are put aside while the new ones load.
void* docs_stash(void) {
	DocList* l = xcalloc(1, sizeof *l);
	*l = docs;
	docs = (DocList) {0};
	return l;
}
void docs_restore(void* stash) { // the new generation failed
	docs_clear(&docs);
	docs = *(DocList*) stash;
	free(stash);
}
void docs_drop(void* stash) {
	docs_clear(stash);
	free(stash);
}
QObj* create_from_source(const char* src, const char* name, QObj* parent) { // Qt.createQmlObject
	char* e = NULL;
	Doc* d = doc_from_source(name, src, strlen(src), &e);
	vec_push(&docs, d);
	if (e) js_throw("%s", e);
	free(e);
	QObj* o = d->failed ? NULL : comp_create(&d->root, NULL, parent, NULL, JS_UNDEFINED, NULL);
	if (o) orphan_add(o, d);
	return o;
}
void loader_init(void) {
	var_getter = JS_UNDEFINED;
	type_class_init();
	type_register(&t_component);
}
