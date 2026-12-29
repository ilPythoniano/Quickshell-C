// table: what TableView needs to know about TableModel and TreeModel.
#pragma once
#include "flick.h"
#include "objmodel.h"
#include <math.h>

#define NROLES 14
extern const char* const role_names[NROLES];
enum { GM_COLUMNS = RM_NSLOTS, GM_ROWS, GM_ROWCOUNT, GM_COLCOUNT, GM_NSLOTS };
typedef struct { RowModel m; bool ready, edit; /* a reset that keeps the other rows */ } Grid;
extern TypeDef t_tablemodel, t_treemodel;
// The value of a role; idx makes the argument of roles given as functions.
JSValue grid_get(QObj* g, JSValueConst row, int r, int c, int role, JSValue (*idx)(void*, int, int), void* ud);
bool grid_set(QObj* g, JSValueConst row, int top, JSValueConst index, int c, int role, JSValueConst val); // top: the row in a table, -1 in a tree
JSValue plain_index(void* model, int r, int c);
JSValue same_index(void* index, int r, int c);
JSValue kids_of(JSValueConst row); // the array of child rows, or undefined without any
// Model indexes: objects with row, column, parent, valid and model.
JSValue index_new(QObj* m, int row, int col); // models_extra.c
JSValue tree_index(QObj* model, int row, int col, JSValue parent); // takes parent
JSValue no_index(void);
int index_row(JSValueConst v); // -1 for anything that is not a valid index
int index_col(JSValueConst v);
void reg_tablemodel(void);
