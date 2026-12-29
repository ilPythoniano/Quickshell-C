// engine_int: engine internals shared with the loader and the Qt-like core types.
#pragma once
#include "engine.h"
#include "qml_parse.h"

typedef enum { K_PROP, K_GROUP, K_SIGNAL, K_METHOD, K_FUNC, K_ALIAS } MKind;
typedef struct Group Group;
typedef struct Mem {
	JSAtom name;
	MKind k;
	int idx;         // slot, or signal key; for K_FUNC the slot caching the closure
	const MethodDef* meth;
	Group* grp;
	int fn;          // K_FUNC: index in the document's function table
	QMember* decl;   // K_FUNC, K_SIGNAL: declaration (parameter types, for IPC)
	struct SigInfo* sig;
} Mem;
struct Group { char* name; Vec(Mem) m; };
#define T_ALIAS 32
typedef struct SlotInfo {
	JSAtom name;
	const char* cname;
	VType t;
	unsigned fl;
	const PropDef* def;
	bool required, qml, js_list;
	int8_t value; // `property point p`: value_kind() + 1; -1 date, -2 font
	QMember* decl;
} SlotInfo;
typedef struct SigInfo { JSAtom name; const char* cname; const char* params; } SigInfo;
struct Shape {
	const Shape* super;
	TypeDef* type;
	Vec(Mem) m;
	uint16_t* hash; int hcap;
	Vec(SlotInfo*) slots;   // flattened, including super's
	Vec(SigInfo*) sigs;     // likewise
	JSAtom def;             // default property
	Doc* doc;               // declaring document, NULL for native shapes
	struct { char* name; const char** names; double* vals; int n; }* enums; int nenums;
	const char* qml_name;
};
#define SIG_BASE 0x10000
#define GRP_BASE 0x40000000 // + atom of a group: `fontChanged` for any of `font.*`

typedef struct Level { const Shape* shape; Ctx* ctx; JSValue scope; } Level;
struct Dep { struct Dep *onext, **oprev, *wnext; Watch* w; };
typedef struct Dep Dep;

typedef enum { H_EXPR, H_FUNCLIT, H_JS, H_C } HKind;
typedef struct Handler {
	struct Handler* next;
	int key;
	HKind kind;
	bool dead;
	JSValue fn, scope;
	QObj* owner; // H_JS: dropped with it. H_EXPR/H_FUNCLIT: `this`
	SigFn cb;
	void* ud;
} Handler;

typedef struct Binding {
	Watch w;
	struct Binding* next;
	QObj* o;         // target
	int slot;        // or -1 for a whole group
	Group* grp;
	JSValue fn, scope;
	QObj* self;
	bool pending, evaluating, dead, plain_fn;
	bool held; // its tree is still being built: ids are missing, reads get the default value
	int evals; uint32_t epoch;
	Doc* doc;
} Binding;

typedef struct Icept {
	struct Icept* next;
	int slot;
	QObj* by;
	bool (*fn)(QObj* by, QObj* o, int slot, const Val* v);
} Icept;

struct Ctx {
	int refs;
	Ctx* parent;
	Doc* doc;
	QObj* root;
	QObj* vars;      // context properties (index, modelData, roles)
	Vec(struct { JSAtom name; QObj* o; }) ids;
	Vec(struct { Doc *script, *by; JSAtom as; JSValue ns; }) scripts; // what this instance's own copies of imported scripts declare
	bool part;       // the body of a Component: shares the scripts of the document around it
};
Ctx* ctx_new(Ctx* parent, Doc* doc);
Ctx* ctx_ref(Ctx* c);
void ctx_unref(Ctx* c);
void ctx_set_root(Ctx* c, QObj* o);
void ctx_set_vars(Ctx* c, QObj* o);
void ctx_add_id(Ctx* c, JSAtom name, QObj* o);
QObj* ctx_id(Ctx* c, JSAtom name);
void ctx_drop_scripts(Ctx* c);

Shape* shape_new(const Shape* super, Doc* doc);
SlotInfo* shape_add_prop(Shape* s, const char* name, VType t, unsigned fl); // name must outlive the shape
SigInfo* shape_add_sig(Shape* s, const char* name, const char* params);
Mem* shape_add_mem(Shape* s, JSAtom name, MKind k, int idx);
const Mem* shape_find(const Shape* s, JSAtom a);
Shape* type_shape(TypeDef* t);
void obj_extend(QObj* o, const Shape* s, Ctx* ctx); // adds a level and its slots
JSValueConst obj_scope(QObj* o, Ctx* ctx);

typedef struct { QObj* o; const Mem* m; Group* g; } Target; // m NULL and g NULL: the object itself
bool target_step(Target* t, JSAtom a);
bool target_path(Target* t, const char* dotted);
bool target_settle(Target* t); // follow aliases until a real member
JSValue target_read(const Target* t);
bool target_write(const Target* t, JSValueConst v); // from QML: replaces bindings; throws on failure
void alias_init(QObj* o, int slot, QObj* target, const char* path);

enum { SET_QML = 1, SET_DIRECT = 2 /* bypass Behaviors */ };
bool set_slot(QObj* o, int slot, Val v, int how);
Binding* bind_new(QObj* o, int slot, Group* g, JSValue fn, JSValueConst scope, QObj* self, Doc* doc, bool plain);
void bind_eval(Binding* b);
void bind_remove(QObj* o, int slot, Group* g);
Binding* bind_take(QObj* o, int slot);
void bind_put(QObj* o, Binding* b);
void bind_drop(Binding* b);
bool group_assign(QObj* o, Group* g, JSValueConst v);
Handler* hand_new(QObj* o, int key, HKind k, JSValue fn, JSValueConst scope, QObj* owner);
int handler_key(const Shape* s, const char* on_name); // "onClicked" → key or -1
void icept_add(QObj* o, int slot, QObj* by, bool (*fn)(QObj*, QObj*, int, const Val*));
void icept_remove(QObj* o, QObj* by);
JSValue mem_read(QObj* o, const Mem* m);
const SlotInfo* slot_info(const QObj* o, int slot);
QObj* attached_get(QObj* o, TypeDef* t, bool create);
TypeDef* attached_type(JSAtom name);
extern Watch* cur_watch; // binding being evaluated
JSValue js_call_quiet(JSValueConst fn, JSValueConst self, int argc, JSValueConst* argv); // exception left pending
JSAtom atom_of(const char* s); // interned forever
const char* atom_str(JSAtom a); // interned C string
bool atom_upper(JSAtom a);

// ---- Documents (qml_load.c) ------------------------------------------------
typedef struct TypeRef { TypeDef* native; struct Comp* comp; } TypeRef;
typedef struct Comp { // one instantiable component: a file's root, an inline `component`, or a Component body
	Doc* doc;
	QNode* node;
	bool singleton;
	QObj* instance;
	const char* name;
	struct Creation* in; // being built
} Comp;
struct Doc { // a QML file, a script or a qmldir
	char *path, *dir, *url;
	QDoc* ast;
	JSValue* fns; int nfns;
	Comp root;
	Vec(Comp*) inlines;
	struct { JSAtom a; uint8_t kind; TypeRef t; Doc* js; }* names; int ncap, ncount; // lookup cache
	Vec(struct ImpNs { JSAtom as; const char* uri; char* dir; Doc* js; }*) imps;
	enum { DOC_QML, DOC_SCRIPT, DOC_DIR } kind;
	bool lib;            // script: one instance for everybody
	JSValue fn, ns;      // script: its text as a function; the names of a library
	Ctx* ctx;            // library: where it runs
	Vec(struct { char *name, *file; int ver; }) map; // qmldir
	bool failed;
	bool gone; // about to be freed: nothing is created from it any more
};
bool doc_type(Doc* d, const char* name, TypeRef* out); // "Rectangle", "Controls.Button"
// Identifier lookup for scope objects: types, namespaces, JS imports. False if unknown to the document.
bool doc_ident(Ctx* c, JSAtom a, QObj* scope, JSValue* out);
Doc* doc_load(const char* path, char** error);
typedef struct { const char* name; JSValue v; } InitProp;
// Instantiates a component. `vars` becomes the context's variables. Properties are applied before bindings run.
QObj* comp_create(Comp* c, Ctx* outer, QObj* parent, QObj* vars, JSValueConst props, char** error);
// Split form for views: begin leaves bindings unevaluated so the caller can parent/size it first.
typedef struct Creation Creation;
// Objects made from QML that nobody owns live until their documents go.
void orphan_add(QObj* o, Doc* d); // does nothing if it has an owner
void orphans_sweep(bool all);     // destroys those of documents that are gone, or all of them at exit
extern bool engine_closing;       // nothing is created any more
Creation* comp_begin(Comp* c, Ctx* outer, QObj* parent, QObj* vars, JSValueConst props, QObj** out);
void comp_finish(Creation* c);
extern TypeDef t_component;
enum { COMPONENT_URL, COMPONENT_STATUS, COMPONENT_PROGRESS, COMPONENT_NSLOTS };
typedef struct { QObj o; Comp* comp; Ctx* ctx; } Component;
QObj* component_new(Comp* c, Ctx* ctx, QObj* parent);
QObj* component_create(QObj* comp, QObj* parent, QObj* vars, JSValueConst props);
bool enum_extra(const char* type, const char* name, int* v); // the long tail: enums_extra.h
extern QObj* comp_extra; // set just before component_begin(): more sources for `required` properties, invisible as names
Creation* component_begin(QObj* comp, QObj* parent, QObj* vars, JSValueConst props, QObj** out);
QObj* component_from_url(const char* url, Doc* rel, QObj* parent); // cached per path
int docs_count(void);
void docs_free(void);
void* docs_stash(void); // reloading: puts the current documents aside
void docs_restore(void* stash);
void docs_drop(void* stash); // destroys their orphans too
extern bool (*hook_preproc)(const char* code, char** error); // evaluates `//@ if` conditions
JSValue js_scope_new(QObj* o, Ctx* c);
QObj* type_instance(JSValueConst type_ref); // singleton behind a type name, or NULL
bool js_instance_of(QObj* o, JSValueConst type_ref);
TypeDef* type_find(const char* module, const char* name);
bool module_exists(const char* module);
void component_run_completed(QObj* o);
extern char* shell_root; // directory of shell.qml, for `qs.` imports
void docs_each_file(void (*fn)(void* ud, const char* path), void* ud); // files loaded so far, for reload watching
void js_qt_init(void);
extern TypeDef t_connections;
// Old-style `onFoo: ...` inside Connections; the target is not known while loading.
void connections_add(QObj* o, const char* name, JSValueConst fn, bool lit, Ctx* ctx);
JSValue js_make_color(uint32_t c);
// values.c
JSValue value_new(int kind, const double* d);
int value_kind(const char* type);
bool value_homed(JSValueConst j);
JSValue value_adopt(int kind, JSValueConst from, QObj* home, int slot);
bool value_equal(JSContext* c, JSValueConst a, JSValueConst b);
bool value_lives(JSValueConst j, const QObj* o, int slot);
JSValue value_blank(int kind, QObj* home, int slot);
void values_init(const char* src, size_t n);
JSValue font_new(void);
void values_free(void);
JSValue js_blank(bool date); // an invalid Date, or the application's font
JSValue js_make_point(double x, double y);
JSValue js_make_size(double w, double h);
JSValue js_make_rect(double x, double y, double w, double h);
extern JSClassID cls_obj, cls_scope, cls_group, cls_anchor, cls_method, cls_signal, cls_color, cls_bind, cls_type;
