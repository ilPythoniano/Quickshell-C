// qml_parse: QML source → AST. JavaScript is not parsed, only delimited and lightly rewritten.
#pragma once
#include "base.h"

typedef struct QNode QNode;
typedef enum { V_NONE, V_SCRIPT, V_NUM, V_STR, V_BOOL, V_NULL, V_OBJ, V_LIST } ValKind;
typedef struct {
	ValKind kind;
	int line;
	double num;    // V_NUM, V_BOOL
	char* str;     // V_STR: decoded text; V_SCRIPT: rewritten JS source
	bool is_stmt;  // V_SCRIPT: statement/block rather than an expression
	bool is_func;  // V_SCRIPT: a function literal (handlers call it with the signal arguments)
	QNode* obj;    // V_OBJ
	Vec(QNode*) list; // V_LIST of object literals
	int fn;        // index into the document's compiled function table, -1 if none
} QValue;

typedef enum { M_BIND, M_PROP, M_ALIAS, M_SIGNAL, M_FUNC, M_CHILD, M_ENUM, M_COMP, M_REQUIRED } MemKind;
typedef struct { char* name; char* type; } QParam;
typedef struct {
	MemKind kind;
	int line;
	char* name;    // dotted for bindings: "anchors.left", "Component.onCompleted"
	char* type;    // M_PROP: type name; M_FUNC: return type (may be NULL)
	bool is_default, readonly, required, is_list;
	Vec(QParam) params;       // M_SIGNAL, M_FUNC
	Vec(double) evals;        // M_ENUM values, names in params
	QValue val;               // M_BIND, M_PROP, M_ALIAS (str = path), M_FUNC (source)
	QNode* obj;               // M_CHILD, M_COMP
} QMember;

struct QNode {
	char* type;    // possibly qualified: "Controls.Button"
	char* on;      // "Behavior on <prop>"
	char* id;
	int line;
	Vec(QMember) mem;
	void* compiled; // owned by qml_load
};

typedef struct { char* uri; char* as; bool is_path; int line; } QImport;
typedef struct {
	Vec(QImport) imports;
	Vec(char*) pragmas;
	QNode* root;
	char* error;   // "line: message" when parsing failed
	int error_line;
} QDoc;

QDoc* qml_parse(const char* src, size_t len);
void qml_doc_free(QDoc* d);
// Rewrites one JS file: strips ".pragma"/".import" and type annotations; collects top-level names.
typedef Vec(char*) NameList;
char* js_prepare_file(const char* src, size_t len, NameList* names, bool* is_library, QDoc* imports); // its `.import` lines are added to `imports`
