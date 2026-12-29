// Quickshell.Io: FileView and the base of its adapters. Files are read and written on the main thread; only
// the results are delivered from the event loop, so handlers run after the calling code as in the original.
#include "adapter.h"
#include "engine_int.h"
#include "loop.h"
#include "modules.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#define FILE_MAX ((size_t) 256 << 20)
void reg_qs_file(void);
void reg_qs_json(void); // qs_json.c

enum { FE_SUCCESS, FE_UNKNOWN, FE_NOT_FOUND, FE_PERMISSION, FE_NOT_A_FILE };
static const EnumDef error_enums[] = {{"Success", FE_SUCCESS}, {"Unknown", FE_UNKNOWN}, {"FileNotFound", FE_NOT_FOUND},
    {"PermissionDenied", FE_PERMISSION}, {"NotAFile", FE_NOT_A_FILE}};
static JSValue error_to_string(QObj* o, int argc, JSValueConst* argv) {
	switch (js_int(ARG(0))) {
	case FE_SUCCESS: return js_str("Success");
	case FE_UNKNOWN: return js_str("An unknown error has occurred");
	case FE_NOT_FOUND: return js_str("The specified file does not exist");
	case FE_PERMISSION: return js_str("Permission denied");
	case FE_NOT_A_FILE: return js_str("The specified path was not a file");
	default: return js_str("Invalid error");
	}
}
static const MethodDef error_methods[] = {{"toString", error_to_string, 1}};
static TypeDef t_file_error = {.name = "FileViewError", .module = "Quickshell.Io", .size = sizeof(QObj),
    ENUMS(error_enums), METHODS(error_methods), .fl = TF_SINGLETON};

// ---- File access ----------------------------------------------------------
typedef struct {
	char* path;
	Buf data;
	bool exists;
	bool own; // written from the adapter, whose values may be newer by the time this is delivered
	int error;
} FileState;

static void read_state(FileState* s, bool print) {
	struct stat st;
	s->exists = stat(s->path, &st) == 0;
	const char* why = NULL;
	if (!s->exists) s->error = FE_NOT_FOUND, why = "File does not exist";
	else if (!S_ISREG(st.st_mode)) s->error = FE_NOT_A_FILE, why = "Not a file";
	else if (access(s->path, R_OK) < 0) s->error = FE_PERMISSION, why = "Permission denied";
	if (why) {
		if (print) warn("Read of %s failed: %s.", s->path, why);
		return;
	}
	// Non-blocking and checked again: the path may have become a FIFO or a device since the stat.
	int fd = open(s->path, O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
	if (fd < 0 || fstat(fd, &st) < 0 || !S_ISREG(st.st_mode)) {
		warn("Read of %s failed: %s.", s->path, fd < 0 ? strerror(errno) : "Not a file");
		s->error = fd < 0 ? FE_UNKNOWN : FE_NOT_A_FILE;
		if (fd >= 0) close(fd);
		return;
	}
	Buf b = {0};
	int e = (uint64_t) st.st_size > FILE_MAX ? EFBIG : 0;
	b.cap = e ? 1 : (size_t) st.st_size + 4096; // only a hint: files in /proc report 0
	b.d = xmalloc(b.cap + 1);
	while (!e) {
		if (b.n == b.cap) b.d = xrealloc(b.d, (b.cap *= 2) + 1);
		ssize_t r = read(fd, b.d + b.n, b.cap - b.n);
		if (r == 0) break;
		if (r < 0) {
			if (errno != EINTR) e = errno;
		} else if ((b.n += (size_t) r) > FILE_MAX) e = EFBIG;
	}
	close(fd);
	if (e) {
		warn("Read of %s failed: %s.", s->path, strerror(e));
		s->error = FE_UNKNOWN;
		buf_free(&b);
		return;
	}
	b.d[b.n] = 0;
	s->data = b;
}

// Where a write really goes. Unlike realpath this also follows links to files that don't exist yet.
static char* write_target(const char* path) {
	char* p = realpath(path, NULL);
	if (p) return p;
	p = xstrdup(path);
	char l[4096];
	for (int i = 0; i < 40; i++) {
		ssize_t n = readlink(p, l, sizeof l - 1);
		if (n <= 0) break;
		l[n] = 0;
		char* dir = path_dir(p);
		char* next = l[0] == '/' ? xstrdup(l) : path_join(dir, l);
		free(dir);
		free(p);
		p = next;
	}
	return p;
}
static int put_all(int fd, const char* d, size_t n) {
	while (n) {
		ssize_t r = write(fd, d, n);
		if (r < 0 && errno == EINTR) continue;
		if (r < 0) return errno;
		d += r;
		n -= (size_t) r;
	}
	return 0;
}
static int put_file(const char* dst, const Buf* b, bool atomic, const struct stat* old) {
	int e = 0;
	if (!atomic) {
		int fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_NONBLOCK | O_NOCTTY | O_CLOEXEC, 0666);
		if (fd < 0) return errno;
		e = put_all(fd, b->d, b->n);
		if (close(fd) < 0 && !e) e = errno;
		return e;
	}
	mode_t mode;
	if (old) mode = old->st_mode & 07777;
	else {
		mode_t um = umask(077);
		umask(um);
		mode = 0666 & ~um;
	}
	char* tmp = xasprintf("%s.XXXXXX", dst);
	int fd = mkostemp(tmp, O_CLOEXEC);
	if (fd < 0) e = errno;
	else {
		e = put_all(fd, b->d, b->n);
		if (!e && (fchmod(fd, mode) < 0 || fsync(fd) < 0)) e = errno;
		if (close(fd) < 0 && !e) e = errno;
		if (!e && rename(tmp, dst) < 0) e = errno;
		if (e) unlink(tmp);
	}
	free(tmp);
	return e;
}
// True if the parent directory had to be created.
static bool write_state(FileState* s, bool atomic, bool print) {
	struct stat st;
	bool made_dir = false;
	const char* why = NULL;
	s->exists = stat(s->path, &st) == 0;
	char* dst = write_target(s->path);
	if (!s->exists) {
		char* dir = path_dir(dst);
		if (strchr(dst, '/') && !is_dir(dir)) {
			mkdirs(dir, 0777);
			made_dir = is_dir(dir);
			if (!made_dir) s->error = FE_PERMISSION, why = "Could not create parent directories of file";
		}
		free(dir);
	} else if (!S_ISREG(st.st_mode)) s->error = FE_NOT_A_FILE, why = "Not a file";
	else if (access(s->path, W_OK) < 0) s->error = FE_PERMISSION, why = "Permission denied";
	if (why) {
		if (print) warn("Write of %s failed: %s.", s->path, why);
	} else {
		int e = put_file(dst, &s->data, atomic, s->exists ? &st : NULL);
		if (e) {
			warn("Write of %s failed: %s.", s->path, strerror(e));
			s->error = FE_UNKNOWN;
		}
	}
	free(dst);
	return made_dir;
}

// ---- FileViewAdapter ------------------------------------------------------
static const SigDef adapter_sigs[] = {{"adapterUpdated", NULL}};
TypeDef t_adapter = {.name = "FileViewAdapter", .module = "Quickshell.Io", .size = sizeof(Adapter),
    SIGS(adapter_sigs), .fl = TF_UNCREATABLE};

// ---- FileView -------------------------------------------------------------
// FV_XTEXT and FV_XDATA only carry change notifications for bindings that call text() and data().
enum { FV_PATH, FV_PRELOAD, FV_BLOCK, FV_BLOCK_ALL, FV_PRINT, FV_ATOMIC, FV_BLOCK_WRITES, FV_WATCH, FV_ADAPTER,
	FV_LOADED, FV_XTEXT, FV_XDATA, FV_NSLOTS };
typedef enum { OP_NONE, OP_READ, OP_WRITE } Op;
typedef struct {
	QObj o;
	char* target;    // the path being followed; `cur` may still describe the previous one
	FileState cur;
	bool prepared;   // `cur` is up to date with `target`
	bool blocking;
	Op live;         // its address is also the key of the deferred callback
	FileState next;  // OP_READ: only the path. OP_WRITE: the contents written, not yet in `cur`
	FileWatch* watch;
	QObj* adapter;
} FileView;

static void state_free(FileState* s) {
	free(s->path);
	buf_free(&s->data);
	*s = (FileState) {0};
}
static bool buf_same(const Buf* b, const char* d, size_t n) { return b->n == n && (!n || !memcmp(b->d, d, n)); }

// Bindings of a new object run in any order, so evaluate the ones that decide how to read.
static void settle(QObj* o) {
	Watch* w = cur_watch;
	cur_watch = NULL;
	for (int i = FV_PATH; i <= FV_BLOCK_WRITES; i++) slot_get(o, i);
	cur_watch = w;
}
static bool should_block(const FileView* f) {
	return f->o.v[FV_BLOCK_ALL].b || (f->o.v[FV_BLOCK].b && !f->o.v[FV_LOADED].b);
}

static void load_async(FileView* f);
static void load_sync(FileView* f);
// The adapter counts as a reader, so it starts the load even without `preload`.
static void feed_adapter(FileView* f) {
	if (!obj_alive(f->adapter)) return;
	if (!f->prepared) {
		if (!f->target || !(f->o.fl & OF_COMPLETE)) return;
		if (should_block(f)) load_sync(f);
		else load_async(f);
	} else if (!f->cur.own) {
		QObj* a = obj_ref(f->adapter);
		if (((Adapter*) a)->load) ((Adapter*) a)->load(a, f->cur.data.d, f->cur.data.n);
		obj_unref(a);
	}
}
static void emit_data(FileView* f) {
	QObj* o = obj_ref(&f->o);
	slot_notify(o, FV_XDATA);
	if (obj_alive(o)) slot_notify(o, FV_XTEXT);
	if (obj_alive(o)) feed_adapter(f);
	if (obj_alive(o)) emit_name(o, "dataChanged", 0, NULL);
	if (obj_alive(o)) emit_name(o, "textChanged", 0, NULL);
	obj_unref(o);
}
static void apply(FileView* f, FileState* s) { // takes the contents of `s`
	bool changed = strcmp(s->path ? s->path : "", f->cur.path ? f->cur.path : "") ||
	    !buf_same(&f->cur.data, s->data.d, s->data.n);
	state_free(&f->cur);
	f->cur = *s;
	*s = (FileState) {0};
	f->prepared = true;
	QObj* o = obj_ref(&f->o);
	set_bool(o, FV_LOADED, f->cur.path && f->cur.exists);
	if (obj_alive(o)) {
		f->blocking = should_block(f);
		if (changed) emit_data(f);
	}
	obj_unref(o);
}
static void finish_with(FileView* f, FileState* s, Op op) {
	QObj* o = obj_ref(&f->o);
	int e = s->error;
	apply(f, s);
	if (obj_alive(o)) {
		if (e) {
			JSValue v = JS_NewInt32(js, e);
			emit_name(o, op == OP_READ ? "loadFailed" : "saveFailed", 1, &v);
		} else emit_name(o, op == OP_READ ? "loaded" : "saved", 0, NULL);
	}
	obj_unref(o);
}
static void on_deferred(void* ud);
static FileState take_live(FileView* f) {
	loop_defer_cancel(on_deferred, &f->live);
	f->live = OP_NONE;
	FileState s = f->next;
	f->next = (FileState) {0};
	return s;
}
// Completes the pending operation now. Its state is cleared before handlers run: they may start another.
static bool finish_live(FileView* f) {
	Op op = f->live;
	if (op == OP_NONE) return false;
	FileState s = take_live(f);
	if (op == OP_READ) read_state(&s, f->o.v[FV_PRINT].b);
	finish_with(f, &s, op);
	return true;
}
static void on_deferred(void* ud) { finish_live(container_of(ud, FileView, live)); }
static void drop_live(FileView* f) {
	FileState s = take_live(f);
	state_free(&s);
}
// A pending read is dropped; a write already happened, so its result is delivered.
static void cancel_live(FileView* f) {
	if (f->live == OP_WRITE) finish_live(f);
	else drop_live(f);
}
static void load_async(FileView* f) {
	if (f->live != OP_NONE || !f->target) return; // changing the path cancels, so it is for `target`
	f->live = OP_READ;
	f->next.path = xstrdup(f->target);
	loop_defer(on_deferred, &f->live);
}
static void load_sync(FileView* f) {
	if (finish_live(f) || !f->target) return;
	FileState s = {.path = xstrdup(f->target)};
	read_state(&s, f->o.v[FV_PRINT].b);
	finish_with(f, &s, OP_READ);
}

static void on_watch(void* ud) { emit_name(ud, "fileChanged", 0, NULL); }
static void update_watch(FileView* f) {
	FileWatch* old = f->watch; // dropped last, so that no event is lost in between
	f->watch = f->target && f->o.v[FV_WATCH].b ? watch_file(f->target, true, on_watch, &f->o) : NULL;
	unwatch_file(old);
}
static void update_path(FileView* f) {
	f->prepared = false;
	update_watch(f); // before reading, or a change in between would go unnoticed
	if (!f->target) {
		FileState none = {0};
		apply(f, &none);
	} else if (obj_alive(f->adapter) && f->o.fl & OF_COMPLETE && should_block(f)) load_sync(f);
	else if (f->o.v[FV_PRELOAD].b) load_async(f);
	else emit_data(f);
}

static void view_write(FileView* f, const char* d, size_t n, bool own) {
	QObj* o = &f->o;
	settle(o);
	if (!obj_alive(o)) return;
	if (!f->target) {
		warn("Cannot write file, as no path has been specified.");
		return;
	}
	const FileState* last = f->live == OP_WRITE ? &f->next : &f->cur;
	if (last->path && !strcmp(last->path, f->target) && buf_same(&last->data, d, n)) return;
	FileState s = {.own = own};
	if (n) buf_add(&s.data, d, n); // before handlers can touch the caller's buffer
	obj_ref(o);
	cancel_live(f);
	if (obj_alive(o) && f->target) {
		drop_live(f); // whatever a handler started is older than this write
		s.path = xstrdup(f->target);
		if (write_state(&s, o->v[FV_ATOMIC].b, o->v[FV_PRINT].b)) update_watch(f); // the directory was missing before
		if (o->v[FV_BLOCK_WRITES].b) finish_with(f, &s, OP_WRITE);
		else {
			f->next = s;
			s = (FileState) {0};
			f->live = OP_WRITE;
			loop_defer(on_deferred, &f->live);
		}
	}
	state_free(&s);
	obj_unref(o);
}

static void on_adapter_updated(void* ud, QObj* a, int argc, JSValueConst* argv) {
	emit_name(ud, "adapterUpdated", 0, NULL);
}
static void adapter_drop(FileView* f) {
	if (!f->adapter) return;
	if (obj_alive(f->adapter)) obj_disconnect(f->adapter, -1, on_adapter_updated, f);
	obj_unref(f->adapter);
	f->adapter = NULL;
}
static const char* wanted_path(const FileView* f) {
	const char* p = str_c(f->o.v[FV_PATH].s);
	return starts_with(p, "file://") ? p + 7 : p;
}
static bool path_current(const FileView* f) { return !strcmp(wanted_path(f), f->target ? f->target : ""); }
static void path_changed(FileView* f) {
	QObj* o = &f->o;
	settle(o);
	if (!obj_alive(o) || path_current(f)) return;
	cancel_live(f);
	if (!obj_alive(o) || path_current(f)) return; // a handler changed it again
	drop_live(f); // what a handler started was for the old path
	const char* p = wanted_path(f);
	free(f->target);
	f->target = *p ? xstrdup(p) : NULL;
	update_path(f);
}
static void view_changed(QObj* o, int slot) {
	FileView* f = (FileView*) o;
	obj_ref(o);
	switch (slot) {
	case FV_PATH: path_changed(f); break;
	case FV_PRELOAD:
		if (o->v[FV_PRELOAD].b && !f->prepared) load_async(f);
		// Declared after the path: nobody has asked for the contents yet.
		else if (!(o->fl & OF_COMPLETE) && f->live == OP_READ) drop_live(f);
		break;
	case FV_BLOCK: case FV_BLOCK_ALL: {
		bool was = f->blocking;
		f->blocking = should_block(f);
		if (!was && f->blocking) emit_data(f);
		break;
	}
	case FV_WATCH: update_watch(f); break;
	case FV_ADAPTER: {
		QObj* a = slot_obj(o, FV_ADAPTER);
		if (a && a == f->adapter) break;
		adapter_drop(f);
		if (!a || !obj_isa(a, &t_adapter)) break;
		f->adapter = obj_ref(a);
		obj_connect(a, sig_find(a, "adapterUpdated"), on_adapter_updated, f);
		break;
	}
	}
	obj_unref(o);
}

static bool view_prepare(QObj* o) { // before text() and data()
	FileView* f = (FileView*) o;
	settle(o);
	for (int i = FV_PATH; i <= FV_BLOCK_ALL; i++) slot_get(o, i); // tracked: the result depends on them
	if (obj_alive(o) && !f->prepared) {
		if (should_block(f)) load_sync(f);
		else load_async(f);
	}
	return obj_alive(o);
}
static JSValue view_text(QObj* o, int argc, JSValueConst* argv) {
	if (!view_prepare(o)) return JS_UNDEFINED;
	slot_get(o, FV_XTEXT);
	const Buf* b = &((FileView*) o)->cur.data;
	size_t bom = b->n >= 3 && !memcmp(b->d, "\xef\xbb\xbf", 3) ? 3 : 0;
	return js_strn(b->n ? b->d + bom : "", b->n - bom);
}
static JSValue view_data(QObj* o, int argc, JSValueConst* argv) {
	if (!view_prepare(o)) return JS_UNDEFINED;
	slot_get(o, FV_XDATA);
	const Buf* b = &((FileView*) o)->cur.data;
	return js_bytes(b->d, b->n);
}
static JSValue view_set_text(QObj* o, int argc, JSValueConst* argv) {
	size_t n;
	const char* s = JS_ToCStringLen(js, &n, ARG(0));
	if (!s) return JS_EXCEPTION;
	view_write((FileView*) o, s, n, false);
	JS_FreeCString(js, s);
	return JS_UNDEFINED;
}
static JSValue view_set_data(QObj* o, int argc, JSValueConst* argv) {
	if (JS_IsString(ARG(0))) return view_set_text(o, argc, argv);
	size_t n = 0, off = 0, len = 0;
	JSValue buf = JS_GetTypedArrayBuffer(js, ARG(0), &off, &len, NULL);
	bool typed = !JS_IsException(buf);
	if (!typed) {
		JS_FreeValue(js, JS_GetException(js));
		buf = JS_DupValue(js, ARG(0));
	}
	uint8_t* d = JS_GetArrayBuffer(js, &n, buf);
	if (!d) JS_FreeValue(js, JS_GetException(js)); // not a buffer, or an empty one
	bool ok = d || (JS_IsObject(ARG(0)) && js_prop_num(ARG(0), "byteLength", -1) == 0);
	if (ok) view_write((FileView*) o, d ? (const char*) d + off : "", !d ? 0 : typed ? len : n, false);
	JS_FreeValue(js, buf);
	return ok ? JS_UNDEFINED : js_throw("setData: expected an ArrayBuffer, a typed array or a string");
}
static JSValue view_reload(QObj* o, int argc, JSValueConst* argv) {
	settle(o);
	if (obj_alive(o)) update_path((FileView*) o);
	return JS_UNDEFINED;
}
static JSValue view_wait(QObj* o, int argc, JSValueConst* argv) {
	return JS_NewBool(js, finish_live((FileView*) o));
}
static JSValue view_write_adapter(QObj* o, int argc, JSValueConst* argv) {
	FileView* f = (FileView*) o;
	if (!obj_alive(f->adapter) || !((Adapter*) f->adapter)->save) {
		warn("Cannot call writeAdapter without an adapter.");
		return JS_UNDEFINED;
	}
	Buf b = {0};
	obj_ref(o);
	QObj* a = obj_ref(f->adapter);
	((Adapter*) a)->save(a, &b);
	obj_unref(a);
	if (obj_alive(o)) view_write(f, b.d, b.n, true);
	buf_free(&b);
	obj_unref(o);
	return JS_UNDEFINED;
}
static void view_complete(QObj* o) {
	settle(o);
	if (obj_alive(o)) feed_adapter((FileView*) o);
}
static void view_destroy(QObj* o) {
	FileView* f = (FileView*) o;
	drop_live(f);
	unwatch_file(f->watch);
	f->watch = NULL;
	adapter_drop(f);
	free(f->target);
	f->target = NULL;
	state_free(&f->cur);
}

static const PropDef view_props[] = {
    {FV_PATH, "path", T_STR, .changed = view_changed},
    {FV_PRELOAD, "preload", T_BOOL, .def = 1, .changed = view_changed},
    {FV_BLOCK, "blockLoading", T_BOOL, .changed = view_changed},
    {FV_BLOCK_ALL, "blockAllReads", T_BOOL, .changed = view_changed},
    {FV_PRINT, "printErrors", T_BOOL, .def = 1},
    {FV_ATOMIC, "atomicWrites", T_BOOL, .def = 1},
    {FV_BLOCK_WRITES, "blockWrites", T_BOOL},
    {FV_WATCH, "watchChanges", T_BOOL, .changed = view_changed},
    {FV_ADAPTER, "adapter", T_OBJ, .changed = view_changed},
    {FV_LOADED, "loaded", T_BOOL, PF_RO},
    {FV_XTEXT, "__text", T_BOOL, PF_RO},
    {FV_XDATA, "__data", T_BOOL, PF_RO},
};
static const SigDef view_sigs[] = {{"loaded", NULL}, {"loadFailed", "error"}, {"saved", NULL}, {"saveFailed", "error"},
    {"fileChanged", NULL}, {"adapterUpdated", NULL}, {"textChanged", NULL}, {"dataChanged", NULL}};
static const MethodDef view_methods[] = {{"text", view_text, 0}, {"data", view_data, 0},
    {"setText", view_set_text, 1}, {"setData", view_set_data, 1}, {"reload", view_reload, 0},
    {"waitForJob", view_wait, 0}, {"writeAdapter", view_write_adapter, 0}};
static TypeDef t_view = {.name = "FileView", .module = "Quickshell.Io", .size = sizeof(FileView),
    .nslots = FV_NSLOTS, PROPS(view_props), SIGS(view_sigs), METHODS(view_methods), .default_prop = "adapter",
    .complete = view_complete, .destroy = view_destroy};

void reg_qs_file(void) {
	type_register(&t_file_error);
	type_register(&t_adapter);
	type_register(&t_view);
	reg_qs_json();
}
