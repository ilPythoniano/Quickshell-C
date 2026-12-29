// model: one interface over everything a view accepts as `model`: numbers, arrays, single objects,
// Quickshell object models and row models (ListModel, ScriptModel, FolderListModel).
#pragma once
#include "scene.h"

// Base of the row models. A row is a JS value; with `roles` it is an object whose keys become role names.
typedef struct RowModel { QObj o; Vec(JSValue) rows; Watchers w; Vec(JSAtom) names; const Shape* shape; bool roles, quiet, deep; /* row_diff compares objects by structure */ int count2; /* another slot holding the row count, or 0 */ } RowModel;
enum { RM_COUNT, RM_NSLOTS };
extern TypeDef t_rowmodel;
void row_insert(RowModel* m, int at, JSValue v); // takes v
void row_remove(RowModel* m, int at, int n);
void row_move(RowModel* m, int from, int to, int n);
void row_changed(RowModel* m, int at);
void row_role(RowModel* m, const char* name); // declares a role before any row has it
void row_reset(RowModel* m, JSValue* v, int n); // takes the values
// For models that change `rows` themselves: after mwatch_tell(&m->w), the change, then row_note, then mwatch_tell and row_counted if the count changed.
void row_note(RowModel* m, int what, int at, int n);
void row_counted(RowModel* m); // signals only; row_note has stored the count
// Turns the current rows into `v` with inserts, moves and removals. `key`: property identifying a row, or NULL.
void row_diff(RowModel* m, JSValue* v, int n, const char* key);

typedef struct Rows {
	JSValue v;
	QObj* m;        // observed model object, or NULL
	int n;          // rows when v is a number or an array
	ModelWatch w;
	bool attached;
	// Rows built through a DelegateChooser: a row whose choice changes with its data is shown again. `w` keeps track and passes on to `out`.
	ModelWatch out;
	QObj* chooser;
	Vec(QObj*) picks;  // compared, never followed
	int hide;          // 1 + the row a view is being told about as removed
	bool torn;         // the model changed meanwhile
} Rows;
// The watch callbacks run after the change. `changed` may be NULL.
void rows_init(Rows* r, const ModelWatch* cb);
bool rows_set(Rows* r, JSValueConst v); // false: equivalent to the old one, nothing to rebuild
void rows_clear(Rows* r);
int rows_count(const Rows* r);
JSValue rows_data(const Rows* r, int i); // modelData
JSValue rows_role(const Rows* r, int i, const char* role); // section.property and friends
QObj* rows_vars(const Rows* r, int i);   // index, modelData, model and roles for one delegate; caller owns it
void rows_refresh(const Rows* r, int i, QObj* vars); // the row or its position changed
// Creates delegate `i` with its context. Returns NULL on failure. `vars` ends up owned by the new object.
QObj* rows_create(const Rows* r, int i, QObj* delegate, QObj* parent, Item* visual, QObj** vars);
