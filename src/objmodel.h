// objmodel: models that bring their own delegates (ObjectModel, DelegateModel), as seen by the views.
#pragma once
#include "model.h"

typedef struct RowHooks { // set by reg_objmodel; every call takes the model of an attached Rows
	const Rows* (*via)(RowModel* m, int* i);              // where the data of row *i lives; NULL: in the model itself
	QObj* (*delegate)(RowModel* m, QObj* own);            // non-NULL when rows can be created
	QObj* (*take)(RowModel* m, int i, QObj** vars);       // an object the row already has
	void (*made)(RowModel* m, int i, QObj* o, QObj* vars); // created, its bindings not evaluated yet
	bool (*keep)(QObj* o);                                // the view is done with `o`: true when the model still needs it
} RowHooks;
extern const RowHooks* row_hooks;
// set by reg_models_extra: resolves a DelegateChooser against a row's context (its index, row, column and roles); NULL: no choice fits
extern QObj* (*row_choose)(QObj* delegate, QObj* vars);
QObj* rows_delegate(const Rows* r, QObj* own); // what a view passes to rows_create, whose own delegate is `own`
void rows_release(QObj* o, QObj* vars);        // deletes the delegate unless it belongs to the model (no vars) or the model keeps it
