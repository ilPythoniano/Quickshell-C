// dialogs: QtQuick.Dialogs. FileDialog and FolderDialog are shown by the desktop portal
// (org.freedesktop.portal.FileChooser); MessageDialog and ColorDialog are QML on top of NativeDialog.
#include "dbus.h"
#include "loop.h"
#include "modules.h"
#include "scene.h"
#include "shared.h"
#include <ctype.h>
#include <sys/random.h>

#define MODULE "QtQuick.Dialogs"
#define PORTAL "org.freedesktop.portal.Desktop"
#define REQUEST "org.freedesktop.portal.Request"
#define REQUESTS "/org/freedesktop/portal/desktop/request"
#define MAX_URIS 4096
#define MAX_URI 16384
#define MAX_FILTERS 256
#define MAX_GLOBS 256

// ---- What all dialogs share -----------------------------------------------
enum { DG_TITLE, DG_MODALITY, DG_FLAGS, DG_VISIBLE, DG_RESULT, DG_POPUP, DG_WINDOW, DG_BY_ROLE, DG_DATA, DG_NSLOTS };
enum { REJECTED, ACCEPTED, NEITHER };
typedef struct Dialog Dialog;
struct Dialog {
	QObj o;
	bool want; // `visible: true` before the dialog is complete
	void (*show)(Dialog* d);
	void (*hide)(Dialog* d);
};

static void dlg_open(Dialog* d) {
	QObj* o = &d->o;
	if (!(o->fl & OF_COMPLETE)) { d->want = true; return; }
	if (o->v[DG_VISIBLE].b) return;
	slot_store(o, DG_RESULT, v_int(REJECTED)); // not signalled in Qt either
	slot_store(o, DG_VISIBLE, v_bool(true));
	obj_ref(o);
	if (d->show) d->show(d);
	else {
		JSValue on = JS_TRUE;
		emit_name(o, "wanted", 1, &on);
	}
	if (obj_alive(o)) slot_notify(o, DG_VISIBLE);
	obj_unref(o);
}
static void dlg_finish(Dialog* d, int how) {
	QObj* o = &d->o;
	if (!o->v[DG_VISIBLE].b) return;
	obj_ref(o);
	slot_store(o, DG_VISIBLE, v_bool(false));
	if (d->hide) d->hide(d);
	else {
		JSValue on = JS_FALSE;
		emit_name(o, "wanted", 1, &on);
	}
	if (obj_alive(o)) slot_notify(o, DG_VISIBLE);
	if (obj_alive(o) && how != NEITHER) emit_name(o, how == ACCEPTED ? "accepted" : "rejected", 0, NULL);
	obj_unref(o);
}
static void dlg_done(Dialog* d, int result, int how) {
	obj_ref(&d->o);
	set_int(&d->o, DG_RESULT, result);
	if (obj_alive(&d->o)) dlg_finish(d, how);
	obj_unref(&d->o);
}
static bool dlg_set_visible(QObj* o, int slot, const Val* v) {
	Dialog* d = (Dialog*) o;
	if (!(o->fl & OF_COMPLETE)) d->want = v->b;
	else if (v->b) dlg_open(d);
	else dlg_finish(d, REJECTED);
	return true;
}
static void dlg_complete(QObj* o) {
	Dialog* d = (Dialog*) o;
	o->fl |= OF_COMPLETE;
	if (d->want) dlg_open(d);
}
// A message dialog goes by the button that was pressed, so accept() without one rejects.
static JSValue m_done(QObj* o, int argc, JSValueConst* argv) {
	int r = js_int(ARG(0));
	dlg_done((Dialog*) o, r, r == ACCEPTED && !o->v[DG_BY_ROLE].b ? ACCEPTED : REJECTED);
	return JS_UNDEFINED;
}
static JSValue m_accept(QObj* o, int argc, JSValueConst* argv) {
	JSValue r = JS_NewInt32(js, ACCEPTED);
	return m_done(o, 1, &r);
}
static JSValue m_reject(QObj* o, int argc, JSValueConst* argv) {
	JSValue r = JS_NewInt32(js, REJECTED);
	return m_done(o, 1, &r);
}
static JSValue m_open(QObj* o, int argc, JSValueConst* argv) { return dlg_open((Dialog*) o), JS_UNDEFINED; }
static JSValue m_close(QObj* o, int argc, JSValueConst* argv) { return dlg_finish((Dialog*) o, REJECTED), JS_UNDEFINED; }
static JSValue m_pressed(QObj* o, int argc, JSValueConst* argv) { // button, role
	int role = js_int(ARG(1));
	dlg_done((Dialog*) o, js_int(ARG(0)), role == 0 || role == 5 ? ACCEPTED : role == 1 || role == 6 ? REJECTED : NEITHER);
	return JS_UNDEFINED;
}
static JSValue m_host(QObj* o, int argc, JSValueConst* argv) { // the item whose window shows the dialog
	for (QObj* p = o->parent; p; p = p->parent)
		if (as_item(p)) return obj_js(p);
	return JS_NULL;
}
static const PropDef dialog_props[] = {
	{DG_TITLE, "title", T_STR},
	{DG_MODALITY, "modality", T_INT, .def = 1},
	{DG_FLAGS, "flags", T_INT, .def = 3},
	{DG_VISIBLE, "visible", T_BOOL, .set = dlg_set_visible},
	{DG_RESULT, "result", T_INT},
	{DG_POPUP, "popupType", T_INT, .def = 1},
	{DG_WINDOW, "parentWindow", T_OBJ},
	{DG_BY_ROLE, "__byRole", T_BOOL},
	{DG_DATA, "data", T_LIST},
};
static const SigDef dialog_sigs[] = {{"accepted", NULL}, {"rejected", NULL}, {"wanted", "on"}};
static const MethodDef dialog_methods[] = {
	{"open", m_open, 0}, {"close", m_close, 0}, {"accept", m_accept, 0}, {"reject", m_reject, 0}, {"done", m_done, 1}, {"__pressed", m_pressed, 2}, {"__host", m_host, 0},
};
static const EnumDef dialog_enums[] = {{"Rejected", REJECTED}, {"Accepted", ACCEPTED}};
static TypeDef t_dialog = {
	.name = "NativeDialog", .module = "QtQuick.NativeDialogs", .size = sizeof(Dialog), .nslots = DG_NSLOTS, .default_prop = "data",
	PROPS(dialog_props), SIGS(dialog_sigs), METHODS(dialog_methods), ENUMS(dialog_enums), .complete = dlg_complete
};

// ---- Name filters: "Images (*.png *.jpg)" ---------------------------------
enum { FI_INDEX, FI_NAME, FI_EXTENSIONS, FI_GLOBS, FI_NSLOTS };
static const PropDef filter_props[] = {
	{FI_INDEX, "index", T_INT, .def = -1},
	{FI_NAME, "name", T_STR, PF_RO},
	{FI_EXTENSIONS, "extensions", T_VAR, PF_RO},
	{FI_GLOBS, "globs", T_VAR, PF_RO},
};
static void filter_init(QObj* o) {
	slot_store(o, FI_EXTENSIONS, v_js(js_array()));
	slot_store(o, FI_GLOBS, v_js(js_array()));
}
static TypeDef t_filter = {.name = "FileNameFilter", .size = sizeof(QObj), .nslots = FI_NSLOTS, PROPS(filter_props), .init = filter_init};

static char* filter_name(const char* f) {
	const char* p = strchr(f, '(');
	return !p ? xstrdup(f) : xstrndup(f, p > f ? (size_t) (p - f - 1) : 0);
}
static char* filter_patterns(const char* f) { // between the brackets; "" without them
	const char *a = strchr(f, '('), *b = a ? strchr(a, ')') : NULL;
	return b ? xstrndup(a + 1, (size_t) (b - a - 1)) : xstrdup("");
}
static void filter_show(QObj* f, const char* text) {
	JSValue globs = js_array(), exts = js_array();
	char *name = filter_name(text), *all = filter_patterns(text), *save;
	int n = 0;
	for (char* g = strtok_r(all, " ", &save); g && n < MAX_GLOBS; g = strtok_r(NULL, " ", &save), n++) {
		js_push(globs, js_str(g));
		js_push(exts, js_str(starts_with(g, "*.") ? g + 2 : g));
	}
	obj_ref(f);
	set_str(f, FI_NAME, name);
	if (obj_alive(f)) set_js(f, FI_EXTENSIONS, exts);
	else JS_FreeValue(js, exts);
	if (obj_alive(f)) set_js(f, FI_GLOBS, globs);
	else JS_FreeValue(js, globs);
	obj_unref(f);
	free(name);
	free(all);
}

// ---- File and folder dialogs ----------------------------------------------
enum { PK_FOLDER = DG_NSLOTS, PK_OPTIONS, PK_ACCEPT, PK_REJECT, PK_NSLOTS };
enum { FD_MODE = PK_NSLOTS, FD_SELECTED, FD_SELECTED_ALL, FD_CURRENT, FD_CURRENT_ALL, FD_FILTERS, FD_FILTER, FD_SUFFIX, FD_NSLOTS };
enum { FO_SELECTED = PK_NSLOTS, FO_NSLOTS };
enum { OPEN_FILE, OPEN_FILES, SAVE_FILE };
typedef struct Op Op;
typedef struct {
	Dialog d;
	Op* op;
	char* first; // file or folder to start with, a URL
	bool filters_set;
} Picker;
typedef Vec(char*) Strs;
static TypeDef t_file, t_folder;

struct Op { // one request; outlives its dialog until the portal has told what to close
	Op* next;
	Picker* p; // NULL: nobody waits any more
	sd_bus* b;
	sd_bus_slot *call, *match;
	BusWatch* watch;
	char token[40];
	char *handle, *sender; // from the reply
	bool failed;
};
static Op* ops;

static void strs_free(Strs* s) {
	for (int i = 0; i < s->n; i++) free(s->d[i]);
	vec_free(s);
}
static void op_end(void* ud);
static void op_free(Op* op) {
	for (Op** l = &ops; *l; l = &(*l)->next)
		if (*l == op) { *l = op->next; break; }
	if (op->p) op->p->op = NULL;
	sd_bus_slot_unref(op->call);
	sd_bus_slot_unref(op->match);
	bus_unwatch(op->watch);
	loop_defer_cancel(op_end, op);
	free(op->handle);
	free(op->sender);
	free(op);
}
static void op_close(Op* op) {
	bus_call(op->b, PORTAL, op->handle, REQUEST, "Close", NULL, NULL, NULL);
	op_free(op);
}
static void op_abandon(Op* op) {
	op->p->op = NULL;
	op->p = NULL;
	if (op->handle) op_close(op);
	else if (!op->call) op_free(op); // never sent
}
static void op_end(void* ud) { // without an answer
	Op* op = ud;
	Picker* p = op->p;
	op_free(op);
	if (p) dlg_finish(&p->d, REJECTED);
}
static void op_fail(Op* op, const char* why) {
	static bool told;
	if (!told) warn("dialogs: the desktop portal cannot show a file dialog: %s", why);
	told = true;
}

static char* checked_uri(const char* s) { // a local file in canonical form, or NULL
	if (strncmp(s, "file:///", 8) || strlen(s) > MAX_URI) return NULL;
	for (const char* c = s + 7; *c; c++) {
		if ((unsigned char) *c < 0x20 || *c == 0x7f || *c == '?' || *c == '#') return NULL;
		if (*c != '%') continue;
		if (!isxdigit((unsigned char) c[1]) || !isxdigit((unsigned char) c[2]) || (c[1] == '0' && c[2] == '0')) return NULL;
		c += 2;
	}
	char *path = url_decode(s + 7), *e = url_encode_path(path), *u = xasprintf("file://%s", e);
	free(path);
	free(e);
	return u;
}
static bool read_response(sd_bus_message* m, uint32_t* code, Strs* uris, char** filter) {
	const char *key, *s;
	if (!sd_bus_message_has_signature(m, "ua{sv}") || sd_bus_message_read(m, "u", code) <= 0) return false;
	if (sd_bus_message_enter_container(m, 'a', "{sv}") < 0) return false;
	int r, seen = 0;
	while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
		if (sd_bus_message_read(m, "s", &key) <= 0) return false;
		const char* sig;
		char t;
		if (sd_bus_message_peek_type(m, &t, &sig) <= 0 || t != 'v') return false;
		if (!strcmp(key, "uris") && !strcmp(sig, "as")) {
			if (sd_bus_message_enter_container(m, 'v', "as") <= 0 || sd_bus_message_enter_container(m, 'a', "s") < 0) return false;
			while ((r = sd_bus_message_read(m, "s", &s)) > 0) {
				if (seen++ >= MAX_URIS) continue;
				char* u = checked_uri(s);
				if (u) vec_push(uris, u);
			}
			if (r < 0 || sd_bus_message_exit_container(m) < 0 || sd_bus_message_exit_container(m) < 0) return false;
		} else if (!strcmp(key, "current_filter") && !strcmp(sig, "(sa(us))") && !*filter) {
			if (sd_bus_message_enter_container(m, 'v', "(sa(us))") <= 0 || sd_bus_message_enter_container(m, 'r', "sa(us)") <= 0 || sd_bus_message_read(m, "s", &s) <= 0) return false;
			*filter = xstrdup(s);
			if (sd_bus_message_skip(m, "a(us)") < 0 || sd_bus_message_exit_container(m) < 0 || sd_bus_message_exit_container(m) < 0) return false;
		} else if (sd_bus_message_skip(m, "v") < 0) return false;
		if (sd_bus_message_exit_container(m) < 0) return false;
	}
	if (seen > MAX_URIS) warn("dialogs: only the first %d of %d chosen files are used", MAX_URIS, seen);
	return r >= 0;
}

static char* parent_url(const char* url) {
	const char* e = strrchr(url, '/');
	return xstrndup(url, e - url > 7 ? (size_t) (e - url) : 8);
}
static void refresh_file(QObj* o, int slot) { // the first one, with the default suffix
	JSValue u = js_at(val_js(&o->v[slot == FD_SELECTED ? FD_SELECTED_ALL : FD_CURRENT_ALL]), 0);
	char *s = JS_IsUndefined(u) ? xstrdup("") : js_cstr(u), *dot = strrchr(s, '/');
	const char* x = str_c(o->v[FD_SUFFIX].s);
	if (*x && !ends_with(s, "/") && !strchr(dot ? dot : s, '.')) {
		char* w = xasprintf("%s.%s", s, x);
		free(s);
		s = w;
	}
	slot_store(o, slot, (Val) {.s = str_new(s), .t = T_URL});
	free(s);
	JS_FreeValue(js, u);
}
static void choose_filter(QObj* o, const char* label) {
	JSValueConst list = val_js(&o->v[FD_FILTERS]);
	QObj* f = slot_obj(o, FD_FILTER);
	for (int i = 0, n = MIN(js_len(list), MAX_FILTERS); f && label && i < n; i++) {
		JSValue v = js_at(list, i);
		char *s = js_cstr(v), *name = filter_name(s);
		bool same = !strcmp(name, label);
		if (same) {
			obj_ref(f);
			set_int(f, FI_INDEX, i);
			if (obj_alive(f)) filter_show(f, s);
			obj_unref(f);
		}
		free(s);
		free(name);
		JS_FreeValue(js, v);
		if (same) return;
	}
}
static void take_files(Picker* p, const Strs* uris, const char* label) {
	QObj* o = &p->d.o;
	obj_ref(o);
	free(p->first);
	p->first = xstrdup(uris->d[0]);
	if (obj_isa(o, &t_folder)) {
		bool same = !strcmp(uris->d[0], str_c(o->v[FO_SELECTED].s));
		slot_store(o, FO_SELECTED, (Val) {.s = str_new(uris->d[0]), .t = T_URL});
		if (!same) slot_notify(o, FO_SELECTED);
	} else {
		JSValue all = js_array();
		for (int i = 0, n = o->v[FD_MODE].i == OPEN_FILES ? uris->n : 1; i < n; i++) js_push(all, js_str(uris->d[i]));
		slot_store(o, FD_CURRENT_ALL, v_js(JS_DupValue(js, all)));
		slot_store(o, FD_SELECTED_ALL, v_js(all));
		refresh_file(o, FD_SELECTED);
		refresh_file(o, FD_CURRENT);
		for (int s = FD_SELECTED; s <= FD_CURRENT_ALL && obj_alive(o); s++) slot_notify(o, s);
		if (obj_alive(o)) choose_filter(o, label);
	}
	if (obj_alive(o)) {
		char* dir = parent_url(uris->d[0]);
		if (strcmp(dir, str_c(o->v[PK_FOLDER].s))) {
			slot_store(o, PK_FOLDER, (Val) {.s = str_new(dir), .t = T_URL});
			slot_notify(o, PK_FOLDER);
		}
		free(dir);
	}
	obj_unref(o);
}
static int on_response(sd_bus_message* m, void* ud, sd_bus_error* e) {
	Op* op = ud;
	const char *path = sd_bus_message_get_path(m), *from = sd_bus_message_get_sender(m);
	if (!path || !op->p || op->failed) return 0;
	if (strcmp(path_base(path), op->token) && (!op->handle || strcmp(path, op->handle))) return 0;
	if (op->sender && (!from || strcmp(from, op->sender))) return 0;
	uint32_t code = 2;
	Strs uris = {0};
	char* filter = NULL;
	bool ok = read_response(m, &code, &uris, &filter);
	if (!ok) warn("dialogs: the desktop portal sent a malformed answer");
	else if (!code && !uris.n) warn("dialogs: the desktop portal sent no usable file");
	Picker* p = op->p;
	QObj* o = &p->d.o;
	if (op->handle || !op->call) op_free(op);
	else p->op = NULL, op->p = NULL, op->failed = true; // the reply is still to come
	obj_ref(o);
	if (ok && !code && uris.n) {
		take_files(p, &uris, filter);
		if (obj_alive(o)) dlg_done(&p->d, ACCEPTED, ACCEPTED);
	} else dlg_finish(&p->d, REJECTED);
	obj_unref(o);
	strs_free(&uris);
	free(filter);
	return 0;
}
static int on_matched(sd_bus_message* m, void* ud, sd_bus_error* e) { return 0; } // the default would drop the connection
static void on_portal(void* ud, const char* owner) {
	Op* op = ud;
	if (*owner) return;
	op_fail(op, "it went away");
	op_end(op);
}
static int on_opened(sd_bus_message* m, void* ud, sd_bus_error* e) {
	Op* op = ud;
	const char* h = NULL;
	op->call = sd_bus_slot_unref(op->call);
	if (sd_bus_message_is_method_error(m, NULL)) {
		const sd_bus_error* x = sd_bus_message_get_error(m);
		if (op->p) op_fail(op, x && x->message ? x->message : "unknown error");
		op_end(op);
	} else if (sd_bus_message_read(m, "o", &h) <= 0 || !starts_with(h, REQUESTS "/")) {
		if (op->p) op_fail(op, "it sent no request handle");
		op_end(op);
	} else if (op->failed) op_free(op); // answered already
	else {
		op->handle = xstrdup(h);
		op->sender = xstrdup(sd_bus_message_get_sender(m));
		if (!op->p) op_close(op);
		else op->watch = bus_watch_name(op->b, PORTAL, on_portal, op);
	}
	return 0;
}

#define TRY(x) do { if ((r = (x)) < 0) return r; } while (0)
static int put_path(sd_bus_message* m, const char* key, const char* path) { // bytes with their terminator
	int r;
	TRY(sd_bus_message_open_container(m, 'e', "sv"));
	TRY(sd_bus_message_append(m, "s", key));
	TRY(sd_bus_message_open_container(m, 'v', "ay"));
	TRY(sd_bus_message_append_array(m, 'y', path, strlen(path) + 1));
	TRY(sd_bus_message_close_container(m));
	return sd_bus_message_close_container(m);
}
static int put_filter(sd_bus_message* m, const char* f) { // (sa(us))
	int r, n = 0;
	char *name = filter_name(f), *globs = strchr(f, '(') ? filter_patterns(f) : xstrdup(f), *save;
	r = sd_bus_message_open_container(m, 'r', "sa(us)");
	if (r >= 0) r = sd_bus_message_append(m, "s", name);
	if (r >= 0) r = sd_bus_message_open_container(m, 'a', "(us)");
	for (char* g = strtok_r(globs, " ;,", &save); g && r >= 0 && n < MAX_GLOBS; g = strtok_r(NULL, " ;,", &save), n++)
		r = sd_bus_message_append(m, "(us)", 0, g);
	if (r >= 0) r = sd_bus_message_close_container(m);
	if (r >= 0) r = sd_bus_message_close_container(m);
	free(name);
	free(globs);
	return r;
}
static int put_filters(sd_bus_message* m, QObj* o) {
	JSValueConst list = val_js(&o->v[FD_FILTERS]);
	QObj* f = slot_obj(o, FD_FILTER);
	int r, n = MIN(js_len(list), MAX_FILTERS), at = f ? f->v[FI_INDEX].i : -1;
	if (!n) return 0;
	for (int pass = 0; pass < 2; pass++) {
		if (pass && (at < 0 || at >= n)) break;
		TRY(sd_bus_message_open_container(m, 'e', "sv"));
		TRY(sd_bus_message_append(m, "s", pass ? "current_filter" : "filters"));
		TRY(sd_bus_message_open_container(m, 'v', pass ? "(sa(us))" : "a(sa(us))"));
		if (!pass) TRY(sd_bus_message_open_container(m, 'a', "(sa(us))"));
		for (int i = pass ? at : 0; i < (pass ? at + 1 : n); i++) {
			JSValue v = js_at(list, i);
			char* s = js_cstr(v);
			r = put_filter(m, s);
			free(s);
			JS_FreeValue(js, v);
			if (r < 0) return r;
		}
		if (!pass) TRY(sd_bus_message_close_container(m));
		TRY(sd_bus_message_close_container(m));
		TRY(sd_bus_message_close_container(m));
	}
	return 0;
}
static int request_body(sd_bus_message* m, Picker* p, const char* token) {
	QObj* o = &p->d.o;
	bool folder = obj_isa(o, &t_folder), save = !folder && o->v[FD_MODE].i == SAVE_FILE;
	int r;
	TRY(sd_bus_message_append(m, "ss", "", str_c(o->v[DG_TITLE].s)));
	TRY(sd_bus_message_open_container(m, 'a', "{sv}"));
	TRY(sd_bus_message_append(m, "{sv}{sv}", "handle_token", "s", token, "modal", "b", o->v[DG_MODALITY].i != 0));
	if (str_len(o->v[PK_ACCEPT].s)) TRY(sd_bus_message_append(m, "{sv}", "accept_label", "s", str_c(o->v[PK_ACCEPT].s)));
	if (!save) TRY(sd_bus_message_append(m, "{sv}{sv}", "multiple", "b", !folder && o->v[FD_MODE].i == OPEN_FILES, "directory", "b", folder));
	char *file = p->first ? url_to_path(p->first) : NULL, *dir = url_to_path(str_c(o->v[PK_FOLDER].s));
	r = dir && *dir == '/' ? put_path(m, "current_folder", dir) : 0;
	if (r >= 0 && save && file && *path_base(file)) {
		if (file_exists(file)) r = put_path(m, "current_file", file);
		else r = sd_bus_message_append(m, "{sv}", "current_name", "s", path_base(file));
	}
	free(file);
	free(dir);
	if (r < 0) return r;
	if (!folder) TRY(put_filters(m, o));
	return sd_bus_message_close_container(m);
}
static void picker_show(Dialog* d) {
	Picker* p = (Picker*) d;
	Op* op = p->op = xcalloc(1, sizeof *op);
	op->p = p;
	op->next = ops;
	ops = op;
	uint64_t rnd[2] = {0};
	if (getrandom(rnd, sizeof rnd, GRND_NONBLOCK) != sizeof rnd) rnd[0] = (uint64_t) (now_ms() * 1e3), rnd[1] = (uintptr_t) op;
	snprintf(op->token, sizeof op->token, "qs%016llx%016llx", (unsigned long long) rnd[0], (unsigned long long) rnd[1]);
	sd_bus_message* m = NULL;
	op->b = bus_session();
	int r = op->b ? 0 : -ENOTCONN;
	if (r >= 0) r = sd_bus_add_match_async(op->b, &op->match, "type='signal',sender='" PORTAL "',interface='" REQUEST "',member='Response',path_namespace='" REQUESTS "'", on_response, on_matched, op);
	if (r >= 0) r = sd_bus_message_new_method_call(op->b, &m, PORTAL, "/org/freedesktop/portal/desktop", "org.freedesktop.portal.FileChooser", obj_isa(&d->o, &t_file) && d->o.v[FD_MODE].i == SAVE_FILE ? "SaveFile" : "OpenFile");
	if (r >= 0) r = request_body(m, p, op->token);
	if (r >= 0) r = sd_bus_call_async(op->b, &op->call, m, on_opened, op, 0);
	sd_bus_message_unref(m);
	if (r >= 0) return;
	op_fail(op, strerror(-r));
	op->failed = true;
	loop_defer(op_end, op);
}
static void picker_hide(Dialog* d) {
	Picker* p = (Picker*) d;
	if (p->op) op_abandon(p->op);
}
static void picker_init(QObj* o) {
	Picker* p = (Picker*) o;
	p->d.show = picker_show;
	p->d.hide = picker_hide;
	char cwd[4096];
	char *e = url_encode_path(getcwd(cwd, sizeof cwd) ? cwd : "/"), *u = xasprintf("file://%s", e);
	slot_store(o, PK_FOLDER, (Val) {.s = str_new(u), .t = T_URL});
	free(e);
	free(u);
}
static void picker_destroy(QObj* o) {
	picker_hide((Dialog*) o);
	free(((Picker*) o)->first);
}
static bool set_first(QObj* o, int slot, const Val* v) { // where to start; what was chosen stays
	Picker* p = (Picker*) o;
	free(p->first);
	p->first = xstrdup(str_c(v->s));
	return true;
}
static bool set_folder(QObj* o, int slot, const Val* v) {
	if (str_eq(o->v[slot].s, v->s)) return true;
	slot_store(o, slot, val_dup(*v));
	if (obj_isa(o, &t_folder)) slot_notify(o, slot); // a FileDialog tells only what the user did, as in Qt
	return true;
}
static const PropDef picker_props[] = {
	{PK_FOLDER, "currentFolder", T_URL, .set = set_folder},
	{PK_OPTIONS, "options", T_INT},
	{PK_ACCEPT, "acceptLabel", T_STR},
	{PK_REJECT, "rejectLabel", T_STR},
};
static const EnumDef picker_enums[] = {
	{"ShowDirsOnly", 1}, {"DontResolveSymlinks", 2}, {"DontConfirmOverwrite", 4}, {"DontUseNativeDialog", 8}, {"ReadOnly", 16}, {"HideNameFilterDetails", 32}, {"DontUseCustomDirectoryIcons", 64},
};
static TypeDef t_picker = {
	.name = "NativePicker", .module = "QtQuick.NativeDialogs", .super = &t_dialog, .fl = TF_UNCREATABLE, .size = sizeof(Picker), .nslots = PK_NSLOTS,
	PROPS(picker_props), ENUMS(picker_enums), .init = picker_init, .destroy = picker_destroy
};

static bool set_filters(QObj* o, int slot, const Val* v) {
	JSValueConst in = val_js(v);
	JSValue list = js_array();
	bool many = JS_IsArray(in);
	for (int i = 0, n = many ? MIN(js_len(in), MAX_FILTERS) : 1; i < n; i++) {
		JSValue e = many ? js_at(in, i) : JS_DupValue(js, in);
		char* s = js_cstr(e);
		js_push(list, js_str(s));
		free(s);
		JS_FreeValue(js, e);
	}
	((Picker*) o)->filters_set = true;
	slot_store(o, slot, v_js(list));
	obj_ref(o);
	slot_notify(o, slot);
	QObj* f = obj_alive(o) ? slot_obj(o, FD_FILTER) : NULL;
	if (f && o->fl & OF_COMPLETE) {
		int n = js_len(val_js(&o->v[slot])), at = f->v[FI_INDEX].i;
		if (at < 0 || at >= n) at = 0;
		JSValue e = js_at(val_js(&o->v[slot]), at);
		char* s = JS_IsUndefined(e) ? xstrdup("") : js_cstr(e);
		obj_ref(f);
		set_int(f, FI_INDEX, at);
		if (obj_alive(f)) filter_show(f, s);
		obj_unref(f);
		free(s);
		JS_FreeValue(js, e);
	}
	obj_unref(o);
	return true;
}
static bool set_suffix(QObj* o, int slot, const Val* v) {
	const char* s = str_c(v->s);
	Val w = v_str(str_new(s + (*s == '.')));
	if (val_eq(&o->v[slot], &w)) return val_free(&w), true;
	slot_store(o, slot, w);
	slot_notify(o, slot);
	return true;
}
static void file_init(QObj* o) {
	JSValue all = js_array();
	js_push(all, js_str("All Files (*)"));
	slot_store(o, FD_FILTERS, v_js(all));
	slot_store(o, FD_SELECTED_ALL, v_js(js_array()));
	slot_store(o, FD_CURRENT_ALL, v_js(js_array()));
	slot_store(o, FD_FILTER, v_obj(obj_new(&t_filter, o)));
}
static void file_complete(QObj* o) {
	if (!((Picker*) o)->filters_set) return;
	Val v = val_dup(o->v[FD_FILTERS]);
	set_filters(o, FD_FILTERS, &v);
	val_free(&v);
}
static const PropDef file_props[] = {
	{FD_MODE, "fileMode", T_INT},
	{FD_SELECTED, "selectedFile", T_URL, .set = set_first, .refresh = refresh_file},
	{FD_SELECTED_ALL, "selectedFiles", T_VAR, PF_RO},
	{FD_CURRENT, "currentFile", T_URL, .set = set_first, .refresh = refresh_file},
	{FD_CURRENT_ALL, "currentFiles", T_VAR},
	{FD_FILTERS, "nameFilters", T_VAR, .set = set_filters},
	{FD_FILTER, "selectedNameFilter", T_OBJ, PF_RO},
	{FD_SUFFIX, "defaultSuffix", T_STR, .set = set_suffix},
};
static const EnumDef file_enums[] = {{"OpenFile", OPEN_FILE}, {"OpenFiles", OPEN_FILES}, {"SaveFile", SAVE_FILE}};
static TypeDef t_file = {
	.name = "FileDialog", .module = MODULE, .super = &t_picker, .size = sizeof(Picker), .nslots = FD_NSLOTS,
	PROPS(file_props), ENUMS(file_enums), .init = file_init, .complete = file_complete
};
static const PropDef folder_props[] = {{FO_SELECTED, "selectedFolder", T_URL, .set = set_first}};
static TypeDef t_folder = {.name = "FolderDialog", .module = MODULE, .super = &t_picker, .size = sizeof(Picker), .nslots = FO_NSLOTS, PROPS(folder_props)};

void reg_dialogs(void) {
	type_register(&t_dialog);
	type_register(&t_filter);
	type_register(&t_file);
	type_register(&t_folder);
}
