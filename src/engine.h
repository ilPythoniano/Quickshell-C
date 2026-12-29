// engine: reactive QML object model on top of QuickJS.
//
// An object (QObj) has a Shape describing its members and one Val slot per property. Native types are
// described by static TypeDef tables; QML files add members by extending shapes. Everything runs on the
// main thread.
#pragma once
#include "base.h"
#include "quickjs.h"

typedef struct QObj QObj;
typedef struct Ctx Ctx;
typedef struct Shape Shape;
typedef struct TypeDef TypeDef;
typedef struct Doc Doc;

extern JSRuntime* rt;
extern JSContext* js;

// ---- Values ---------------------------------------------------------------
typedef enum {
	T_NONE,
	T_BOOL,
	T_INT,   // also enums and flags
	T_REAL,
	T_STR,
	T_URL,   // stored as string; relative paths are resolved against the document
	T_COLOR, // 0xAARRGGBB, not premultiplied
	T_VAR,   // any JS value
	T_OBJ,   // weak object reference; reads as null once the object is destroyed
	T_LIST,  // list of objects (append-only from QML)
	T_ANCHOR // anchor line: object + edge
} VType;

typedef struct ObjList { QObj** d; int n, cap; } ObjList;
typedef struct Val {
	union { bool b; int i; double d; Str* s; uint32_t c; QObj* o; ObjList* l; uint64_t raw; };
	int32_t aux; // T_VAR: JS tag. T_ANCHOR: edge
	uint8_t t;
} Val;

static inline Val v_bool(bool b) { return (Val) {.b = b, .t = T_BOOL}; }
static inline Val v_int(int i) { return (Val) {.i = i, .t = T_INT}; }
static inline Val v_real(double d) { return (Val) {.d = d, .t = T_REAL}; }
static inline Val v_color(uint32_t c) { return (Val) {.c = c, .t = T_COLOR}; }
static inline Val v_str(Str* s) { return (Val) {.s = s, .t = T_STR}; } // takes the reference
static inline Val v_obj(QObj* o) { return (Val) {.o = o, .t = T_OBJ}; }
Val v_js(JSValue v); // takes the reference
JSValue val_js(const Val* v); // borrowed view of a T_VAR
Val val_dup(Val v);
void val_free(Val* v);
bool val_eq(const Val* a, const Val* b);
JSValue val_to_js(const Val* v); // new reference
double val_num(const Val* v);
// Converts to `t`; false when not convertible. `doc` resolves T_URL (may be NULL).
bool val_from_js(JSValueConst j, VType t, Doc* doc, Val* out);
bool color_parse(const char* s, uint32_t* out); // #rgb #rrggbb #aarrggbb and SVG names
uint32_t color_rgba(double r, double g, double b, double a);
bool js_to_color(JSValueConst v, uint32_t* out);

// ---- Native type description ---------------------------------------------
enum {
	PF_RO = 1,     // read-only from QML
	PF_COMP = 2,   // Component-typed: an object literal is wrapped, not instantiated
	PF_RESET = 4,  // accepts `undefined`: calls `set` with v == NULL
	PF_SILENT = 8  // changes are not signalled
};
typedef struct PropDef {
	int slot;          // from the type's slot enum
	const char* name;  // "x", or grouped: "anchors.left", "font.pixelSize", "anchor.rect.x"
	VType t;
	unsigned fl;
	double def;        // initial value for bool/int/real/color
	const char* sdef;  // initial value for T_STR
	// All optional:
	void (*changed)(QObj* o, int slot);       // after the slot changed, before notification
	void (*refresh)(QObj* o, int slot);       // before a read: bring the slot up to date (use slot_store)
	bool (*set)(QObj* o, int slot, const Val* v); // replaces the default store; false = rejected
	JSValue (*js_get)(QObj* o, int slot);     // replaces the default read from JS
	void (*append)(QObj* o, int slot, QObj* child); // T_LIST: replaces the default append
} PropDef;
typedef struct { const char* name; const char* params; } SigDef; // params: "x,y" or NULL
typedef JSValue (*MethodFn)(QObj* o, int argc, JSValueConst* argv);
typedef struct { const char* name; MethodFn fn; int nargs; } MethodDef;
typedef struct { const char* name; int v; } EnumDef;

enum {
	TF_SINGLETON = 1,
	TF_UNCREATABLE = 2,
	TF_ATTACHED_ONLY = 4,
	TF_GAPS = 32,    // types sharing one slot enum need not use every slot
	TF_ANYPROP = 16, // assigning an unknown property declares it (ListElement)
	TF_ENUM_TOSTRING = 8 // `Type.toString(v)` returns "Spaced Name" for its enum values
};
struct TypeDef {
	const char* name;
	const char* module;        // "QtQuick", "Quickshell.Io", ...; NULL = anonymous
	TypeDef* super;            // &t_object if NULL
	size_t size;               // struct size; the first member must be the super struct (QObj at the base)
	int nslots;                // total including super: the type's XXX_NSLOTS
	const PropDef* props; int nprops;
	const SigDef* sigs; int nsigs;       // "fooChanged" exists implicitly for every property
	const MethodDef* methods; int nmethods;
	const EnumDef* enums; int nenums;    // reachable as TypeName.Value
	const char* default_prop;  // inherited when NULL
	unsigned fl;
	void (*init)(QObj* o);     // after default values, super first
	void (*complete)(QObj* o); // all bindings evaluated, before Component.onCompleted; super first
	void (*destroy)(QObj* o);  // sub first
	TypeDef* attached;         // `Name.prop` on other objects creates one of these (parent = the object)
	// `NumberAnimation on x`, `Behavior on x`
	void (*set_target)(QObj* o, QObj* target, int slot);
	// runtime, zero-initialise:
	Shape* shape;
	int first_sig;
};
#define PROPS(a) .props = (a), .nprops = LEN(a)
#define SIGS(a) .sigs = (a), .nsigs = LEN(a)
#define METHODS(a) .methods = (a), .nmethods = LEN(a)
#define ENUMS(a) .enums = (a), .nenums = LEN(a)
void type_register(TypeDef* t); // registers supers and the attached type too
void enum_register(const char* module, const char* name, const EnumDef* e, int n); // plain enum holder
extern TypeDef t_object;        // QtObject; slot count 0

struct QObj {
	const Shape* shape;
	TypeDef* type;
	Val* v;
	QObj* parent;
	QObj** kids; int nkids, capkids; // owned objects
	struct Level* lv; int nlv;
	struct Binding* binds;
	struct Handler* hands;
	struct Dep** deps;
	struct Guard* guards; // declared properties that hold this object
	QObj* att; QObj* att_next; // attached objects
	struct Icept* icepts;
	JSValue jsv;
	uint32_t refs;
	uint16_t fl;
	uint16_t emitting;
};
enum { OF_DEAD = 1, OF_COMPLETE = 2, OF_DOOMED = 4, OF_DESTROYING = 8, OF_DELEGATE = 16, OF_ORPHAN = 32 }; // ORPHAN: in the list of orphan_add(); DELEGATE: made by a view or by C code, scripts may not destroy it

// ---- Objects --------------------------------------------------------------
// Creates and completes a native object. The parent owns it (NULL: caller destroys it).
QObj* obj_new(TypeDef* t, QObj* parent);
QObj* obj_alloc(const Shape* s, QObj* parent); // without completing; loader internals
void obj_complete(QObj* o);
void obj_destroy(QObj* o);        // immediately, children first
void obj_delete_later(QObj* o);   // at the end of the current loop iteration
QObj* obj_ref(QObj* o);           // keeps the header (not the object) alive
void obj_unref(QObj* o);
static inline bool obj_alive(const QObj* o) { return o && !(o->fl & OF_DEAD); }
static inline bool obj_dying(const QObj* o) { return o->fl & (OF_DEAD | OF_DESTROYING); } // takes no children or anchors any more
bool obj_isa(const QObj* o, const TypeDef* t);
void obj_set_parent(QObj* o, QObj* parent); // ownership only, not the visual parent
QObj* singleton(TypeDef* t);      // the shared instance, created on first use
JSValue obj_js(QObj* o);          // new reference; null for NULL/dead
QObj* js_obj(JSValueConst v);     // NULL if not a live object
Ctx* obj_ctx(QObj* o);

// ---- Properties -----------------------------------------------------------
// C code reads slots directly (o->v[SLOT].d) and writes through these. Writes notify when the value
// changes. They keep any QML binding on the slot (only QML assignments remove bindings).
void set_val(QObj* o, int slot, Val v); // takes v's reference (objects are borrowed)
static inline void set_bool(QObj* o, int s, bool v) { set_val(o, s, v_bool(v)); }
static inline void set_int(QObj* o, int s, int v) { set_val(o, s, v_int(v)); }
static inline void set_real(QObj* o, int s, double v) { set_val(o, s, v_real(v)); }
static inline void set_color(QObj* o, int s, uint32_t v) { set_val(o, s, v_color(v)); }
static inline void set_str(QObj* o, int s, const char* v) { set_val(o, s, v_str(str_new(v))); }
static inline void set_obj(QObj* o, int s, QObj* v) { set_val(o, s, v_obj(v)); }
static inline void set_js(QObj* o, int s, JSValue v) { set_val(o, s, v_js(v)); }
void slot_store(QObj* o, int slot, Val v);  // store without notifying; takes v (objects are borrowed)
void slot_notify(QObj* o, int slot);        // signal a change made behind the slot's back
void group_begin(void); // until group_end(), `centroidChanged` and the like wait, and come once
void group_end(void);
QObj* slot_obj(QObj* o, int slot);          // live object in a T_OBJ slot or NULL
const Val* slot_get(QObj* o, int slot);     // read like QML does: refresh + dependency tracking
int slot_find(const QObj* o, const char* name); // -1 if missing; accepts "font.pixelSize"
VType slot_type(const QObj* o, int slot);
bool slot_has_binding(const QObj* o, int slot);
void list_append(QObj* o, int slot, QObj* child);
void list_remove(QObj* o, int slot, QObj* child);
void list_insert(QObj* o, int slot, int at, QObj* child);

// Property access by name from C, with JS semantics (used by models, IPC, animations).
JSValue obj_get(QObj* o, const char* name);
bool obj_set(QObj* o, const char* name, JSValue v); // takes v; false + warning on failure
bool set_slot_js(QObj* o, int slot, JSValueConst v, bool from_qml); // converts; from_qml removes bindings

// ---- Signals --------------------------------------------------------------
// Keys: a property's change signal is its slot number; signals come from sig_find.
int sig_find(const QObj* o, const char* name); // "clicked", "widthChanged"; -1 if missing
void emit(QObj* o, int key, int argc, JSValueConst* argv);
static inline void emit0(QObj* o, int key) { emit(o, key, 0, NULL); }
void emit_name(QObj* o, const char* sig, int argc, JSValueConst* argv);
bool sig_connected(const QObj* o, int key);
typedef void (*SigFn)(void* ud, QObj* o, int argc, JSValueConst* argv);
void obj_connect(QObj* o, int key, SigFn fn, void* ud);
void obj_disconnect(QObj* o, int key, SigFn fn, void* ud); // key -1: all keys
void obj_connect_js(QObj* o, int key, JSValueConst fn, QObj* owner); // dropped when owner dies
void obj_disconnect_js(QObj* o, int key, JSValueConst fn, QObj* owner); // undefined fn: all of owner's

// Watch a slot from C. Cheaper than a signal; embedded in the watcher's struct.
typedef struct Watch Watch;
struct Watch { void (*fn)(Watch* w, QObj* o, int slot); struct Dep* deps; bool queued, is_binding; };
void watch_add(Watch* w, QObj* o, int slot);
void watch_clear(Watch* w); // must be called before the memory goes away

// ---- Calling into JS ------------------------------------------------------
// Report exceptions as warnings with file:line. Return JS_UNDEFINED after an exception.
JSValue js_callv(JSValueConst fn, JSValueConst self, int argc, JSValueConst* argv);
void js_report(const char* where);
JSValue js_str(const char* s);
JSValue js_strn(const char* s, size_t n); // tolerates invalid UTF-8
char* js_cstr(JSValueConst v);  // malloc'd; "" on failure
double js_num(JSValueConst v);  // NaN if not a number
int js_int(JSValueConst v);     // 0 if not a number
JSValue js_prop(JSValueConst o, const char* k);  // undefined when missing
double js_prop_num(JSValueConst o, const char* k, double def);
char* js_prop_str(JSValueConst o, const char* k); // NULL when missing/null
void js_set(JSValueConst o, const char* k, JSValue v); // takes v
JSValue js_array(void);
void js_push(JSValueConst arr, JSValue v); // takes v
int js_len(JSValueConst arr);
JSValue js_at(JSValueConst arr, int i);
JSValue js_json_parse(const char* s, size_t n); // undefined + no pending exception on error
JSValue js_bytes(const void* p, size_t n);      // ArrayBuffer copy
JSValue js_throw(const char* fmt, ...) PRINTF(1, 2); // for returning from methods
#define ARG(i) ((i) < argc ? argv[i] : JS_UNDEFINED)

// ---- Object models --------------------------------------------------------
// `ObjectModel` (Quickshell): a list of objects with `values`, used by services and by views.
extern TypeDef t_objmodel;
QObj* model_new(QObj* parent);
void model_insert(QObj* m, int at, QObj* item); // at < 0: append
void model_remove(QObj* m, QObj* item);
void model_move(QObj* m, int from, int to);
int model_count(const QObj* m);
QObj* model_at(const QObj* m, int i);
int model_index(const QObj* m, const QObj* item);
typedef struct ModelWatch { // structural changes, for views
	void (*inserted)(void* ud, int at, int n);
	void (*removed)(void* ud, int at, int n);
	void (*moved)(void* ud, int from, int to);
	void (*reset)(void* ud);
	void* ud;
	void (*changed)(void* ud, int at, int n); // row data; optional
	uint64_t seq;                             // the last change it was told about
} ModelWatch;
// The watchers of a model. A handler may change the model again before everyone has heard of the first change, so every
// change is made as: mwatch_tell (what is still owed), check the indexes again, change the rows, mwatch_note, mwatch_tell.
typedef struct Watchers {
	ModelWatch** d;
	int n, cap;
	uint64_t seq;
	unsigned edits; // of the list itself
	bool fwd;       // oldest first
	struct { int what, at, n; } last;
} Watchers;
enum { MC_INSERTED, MC_REMOVED, MC_MOVED /* at: from, n: to */, MC_RESET, MC_CHANGED };
void mwatch_add(Watchers* l, ModelWatch* w);
void mwatch_del(Watchers* l, ModelWatch* w);
void mwatch_note(Watchers* l, int what, int at, int n);
void mwatch_tell(Watchers* l);
void model_watch(QObj* m, ModelWatch* w);
void model_unwatch(QObj* m, ModelWatch* w);

void engine_init(void);
void engine_shutdown(void);
