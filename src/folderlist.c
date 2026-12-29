// folderlist: Qt.labs.folderlistmodel. Directories are read in slices from the event loop and followed with inotify.
#include "model.h"
#include "loop.h"
#include "libunicode.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

enum { FL_FOLDER = RM_NSLOTS, FL_ROOT, FL_PARENT, FL_FILTERS, FL_CASE, FL_DIRS, FL_DIRSFIRST, FL_DOTS, FL_FILES, FL_HIDDEN, FL_READABLE, FL_SORT, FL_REVERSED, FL_SORTCASE, FL_STATUS, FL_NSLOTS };
enum { SORT_NONE, SORT_NAME, SORT_TIME, SORT_SIZE, SORT_TYPE };
enum { ST_NULL, ST_READY, ST_LOADING };
enum { MAX_ENTRIES = 50000, SLICE = 512, MAX_DIFF = 256 };

typedef struct { char *name, *key; bool dir; long long size, mtime, atime; } Ent; // key: what names are ordered by
typedef Vec(Ent) Ents;
typedef struct {
	RowModel m;
	char* path;      // clean absolute path, NULL when there is no folder
	Ents ents;       // same order as m.rows
	Ents next;       // being read
	DIR* d;
	int seen;
	double took;     // milliseconds spent in the current or last read
	unsigned gen;    // bumped whenever a pending result stops being wanted
	bool full, dirty, announce; // rebuild all rows; changed while reading; folderChanged is due
	Tmr t;
	int wd;          // inotify watch of the directory, -1: none
	FileWatch* late; // waits for a missing directory
	Vec(uint32_t*) pats; // compiled name filters: length, then code points
} Folder;

static void ent_free(Ent* e) {
	if (e->key != e->name) free(e->key);
	free(e->name);
}
static void ents_free(Ents* v) {
	for (int i = 0; i < v->n; i++) ent_free(&v->d[i]);
	vec_free(v);
}

// ---- Watching --------------------------------------------------------------------------
static struct { int fd; FdSrc* src; Vec(Folder*) f; } ino = {.fd = -1};
static void step(void* ud);
static void touched(Folder* f) { // a burst of changes becomes one read; big directories are read less often
	if (f->d) f->dirty = true;
	else if (!timer_active(&f->t)) timer_start(&f->t, CLAMP(f->took * 10, 50, 2000), 0, step, f);
}
static void on_event(void* ud, int fd, uint32_t ev) {
	_Alignas(struct inotify_event) char buf[16384];
	ssize_t n;
	while ((n = read(fd, buf, sizeof buf)) > 0)
		for (char* p = buf; p < buf + n;) {
			struct inotify_event* e = (void*) p;
			p += sizeof *e + e->len;
			for (int i = ino.f.n - 1; i >= 0; i--) {
				Folder* f = ino.f.d[i];
				if (!(e->mask & IN_Q_OVERFLOW) && f->wd != e->wd) continue;
				if (e->mask & IN_IGNORED) {
					f->wd = -1;
					vec_del(&ino.f, i);
				}
				touched(f);
			}
		}
}
static void ino_idle(void) {
	if (ino.f.n || ino.fd < 0) return;
	loop_del_fd(ino.src);
	close(ino.fd);
	ino.fd = -1;
	ino.src = NULL;
	vec_free(&ino.f);
}
static void unwatch(Folder* f) {
	if (f->late) unwatch_file(f->late);
	f->late = NULL;
	if (f->wd < 0) return;
	bool shared = false; // two models on one directory have the same descriptor
	for (int i = ino.f.n - 1; i >= 0; i--)
		if (ino.f.d[i] == f) vec_del(&ino.f, i);
		else shared |= ino.f.d[i]->wd == f->wd;
	if (!shared) inotify_rm_watch(ino.fd, f->wd);
	f->wd = -1;
}
static void watch(Folder* f) { // the path may lead to another directory than last time
	if (ino.fd < 0) {
		ino.fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
		if (ino.fd < 0) {
			warn("FolderListModel: changes are not followed: %s", strerror(errno));
			return;
		}
		ino.src = loop_add_fd(ino.fd, EPOLLIN, on_event, NULL);
	}
	int wd = inotify_add_watch(ino.fd, f->path, IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE | IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF | IN_ONLYDIR);
	if (wd >= 0 && wd == f->wd && !f->late) return;
	unwatch(f);
	f->wd = wd;
	if (wd >= 0) vec_push(&ino.f, f);
}
static void on_late(void* ud) { touched(ud); }
static void watch_late(Folder* f) { // through the nearest ancestor that exists
	unwatch(f);
	char* p = xstrdup(f->path);
	for (;;) {
		char* up = path_dir(p);
		if (is_dir(up) || !strcmp(up, p)) {
			free(up);
			break;
		}
		free(p);
		p = up;
	}
	f->late = watch_file(p, false, on_late, f);
	free(p);
	if (is_dir(f->path)) touched(f); // came back meanwhile
}

// ---- Names -----------------------------------------------------------------------------
static uint32_t lower(uint32_t c) {
	if (c < 128) return c >= 'A' && c <= 'Z' ? c + 32 : c;
	uint32_t r[LRE_CC_RES_LEN_MAX];
	return lre_case_conv(r, c, 1) == 1 ? r[0] : c;
}
static char* lower_str(const char* s) {
	Buf b = {0};
	buf_add(&b, "", 0);
	for (const char* e = s + strlen(s); s < e;) {
		char t[8];
		buf_add(&b, t, (size_t) utf8_put(t, lower(utf8_next(&s, e))));
	}
	return b.d;
}
static bool utf8_ok(const char* s) {
	for (const char* e = s + strlen(s); s < e;) {
		const char* p = s;
		if (utf8_next(&s, e) == 0xFFFD && memcmp(p, "\xEF\xBF\xBD", (size_t) MIN(e - p, 3))) return false;
	}
	return true;
}
static int name_cmp(const char* x, const char* y) { // UTF-16 order: beyond the BMP sorts before U+E000
	const unsigned char *a = (const void*) x, *b = (const void*) y;
	while (*a && *a == *b) a++, b++;
	if (*a >= 0xF0 && (*b == 0xEE || *b == 0xEF)) return -1;
	if (*b >= 0xF0 && (*a == 0xEE || *a == 0xEF)) return 1;
	return (*a > *b) - (*a < *b);
}
static const char* last_suffix(const char* n) {
	const char* p = strrchr(n, '.');
	return p ? p + 1 : "";
}
static int ent_cmp(const void* x, const void* y, void* ud) {
	const Ent *a = x, *b = y;
	const Val* v = ((QObj*) ud)->v;
	if (v[FL_DIRSFIRST].b && a->dir != b->dir) return a->dir ? -1 : 1;
	int r = 0;
	switch (v[FL_SORT].i) {
	case SORT_TIME: r = (a->mtime < b->mtime) - (a->mtime > b->mtime); break;
	case SORT_SIZE: r = (a->size < b->size) - (a->size > b->size); break;
	case SORT_TYPE: r = name_cmp(last_suffix(a->key), last_suffix(b->key)); break;
	}
	if (!r) r = name_cmp(a->key, b->key);
	if (!r) r = name_cmp(a->name, b->name);
	return v[FL_REVERSED].b ? -r : r;
}
static int decode(const char* s, uint32_t* out, bool ic) {
	int n = 0;
	for (const char* e = s + strlen(s); s < e; n++) {
		uint32_t c = utf8_next(&s, e);
		out[n] = ic ? lower(c) : c;
	}
	return n;
}
static bool in_set(const uint32_t* p, int n, int* i, uint32_t c, bool* hit) { // [abc] [a-z] [!a]; false: no closing bracket
	int k = *i + 1;
	bool neg = k < n && p[k] == '!', in = false;
	if (neg) k++;
	for (int first = k; k < n && (p[k] != ']' || k == first); k++) {
		if (k + 2 < n && p[k + 1] == '-' && p[k + 2] != ']') {
			in |= c >= p[k] && c <= p[k + 2];
			k += 2;
		} else in |= c == p[k];
	}
	if (k >= n) return false;
	*i = k;
	*hit = in != neg;
	return true;
}
static bool wild(const uint32_t* p, int pn, const uint32_t* s, int sn) {
	int i = 0, j = 0, star = -1, from = 0;
	while (j < sn) {
		int k = i;
		bool hit = false;
		if (i < pn && p[i] == '*') {
			star = i++;
			from = j;
			continue;
		}
		if (i < pn && !(p[i] == '[' && in_set(p, pn, &k, s[j], &hit))) hit = p[i] == '?' || p[i] == s[j];
		if (hit) i = k + 1, j++;
		else if (star < 0) return false;
		else i = star + 1, j = ++from;
	}
	while (i < pn && p[i] == '*') i++;
	return i == pn;
}
static void filters_free(Folder* f) {
	for (int i = 0; i < f->pats.n; i++) free(f->pats.d[i]);
	vec_free(&f->pats);
}
static void filters_load(Folder* f) {
	QObj* o = &f->m.o;
	filters_free(f);
	JSValueConst v = val_js(&o->v[FL_FILTERS]);
	for (int i = 0, n = JS_IsArray(v) ? js_len(v) : JS_IsString(v); i < n; i++) {
		JSValue x = JS_IsArray(v) ? js_at(v, i) : JS_DupValue(js, v);
		char* s = js_cstr(x);
		uint32_t* p = xmalloc((strlen(s) + 1) * sizeof *p);
		p[0] = (uint32_t) decode(s, p + 1, !o->v[FL_CASE].b);
		vec_push(&f->pats, p);
		free(s);
		JS_FreeValue(js, x);
	}
}
static bool accepted(Folder* f, const char* name) {
	if (!f->pats.n) return true;
	size_t len = strlen(name); // NAME_MAX is no limit everywhere: FUSE passes on what it is told
	uint32_t few[NAME_MAX + 1], *s = len > NAME_MAX ? xmalloc(len * sizeof *s) : few;
	int n = decode(name, s, !f->m.o.v[FL_CASE].b);
	bool ok = false;
	for (int i = 0; i < f->pats.n && !ok; i++) ok = wild(f->pats.d[i] + 1, (int) f->pats.d[i][0], s, n);
	if (s != few) free(s);
	return ok;
}

// ---- Rows ------------------------------------------------------------------------------
static char* to_url(const char* path) { // as QUrl prints it: spaces and other alphabets stay readable
	Buf b = {0};
	buf_puts(&b, "file://");
	for (const char* s = path; *s; s++) {
		unsigned char c = (unsigned char) *s;
		if (c < 0x20 || c == 0x7f || strchr("%#?[]\"<>\\^`{|}", c)) buf_printf(&b, "%%%02X", c);
		else buf_putc(&b, *s);
	}
	return b.d;
}
static JSValue row_make(Folder* f, const Ent* e) {
	JSValue r = JS_NewObject(js);
	char *p = path_join(f->path, e->name), *u = to_url(p);
	const char* dot = strchr(e->name, '.');
	js_set(r, "fileName", js_str(e->name));
	js_set(r, "filePath", js_str(p));
	js_set(r, "fileUrl", js_str(u));
	js_set(r, "fileURL", js_str(u));
	js_set(r, "fileBaseName", js_strn(e->name, dot ? (size_t) (dot - e->name) : strlen(e->name)));
	js_set(r, "fileSuffix", js_str(dot ? dot + 1 : ""));
	js_set(r, "fileSize", JS_NewInt64(js, e->size));
	js_set(r, "fileModified", JS_NewDate(js, (double) e->mtime));
	js_set(r, "fileAccessed", JS_NewDate(js, (double) e->atime));
	js_set(r, "fileIsDir", JS_NewBool(js, e->dir));
	free(p);
	free(u);
	return r;
}
static const char* const roles[] = {"fileName", "filePath", "fileUrl", "fileURL", "fileBaseName", "fileSuffix", "fileSize", "fileModified", "fileAccessed", "fileIsDir"};
static bool ent_same(const Ent* a, const Ent* b) { return a->dir == b->dir && a->size == b->size && a->mtime == b->mtime && a->atime == b->atime; }
static int next_change(Folder* f, const Ents* to, int i, int j) { // <0: row i is gone, >0: entry j is new, 0: the same file
	return i >= f->ents.n ? 1 : j >= to->n ? -1 : ent_cmp(&f->ents.d[i], &to->d[j], f);
}
// Shows `to` (takes it). False when a handler destroyed the model or sent it elsewhere.
static bool publish(Folder* f, Ents to) {
	unsigned gen = f->gen;
	QObj* o = &f->m.o;
	int ops = 0;
	bool full = f->full || o->v[FL_SORT].i == SORT_NONE; // rows can only be merged when both sides have the same order
	f->full = false;
	for (int i = 0, j = 0; !full && (i < f->ents.n || j < to.n); full = ops > MAX_DIFF) {
		int c = next_change(f, &to, i, j);
		ops += c != 0;
		i += c <= 0;
		j += c >= 0;
	}
	if (full && f->ents.n == to.n) { // unsorted and nothing happened
		bool same = o->v[FL_SORT].i == SORT_NONE && to.n;
		for (int i = 0; i < to.n && same; i++) same = !strcmp(f->ents.d[i].name, to.d[i].name) && ent_same(&f->ents.d[i], &to.d[i]);
		if (same && !f->announce) return ents_free(&to), true;
	}
	if (full) {
		JSValue* v = xmalloc(sizeof(JSValue) * (size_t) (to.n + 1));
		for (int i = 0; i < to.n; i++) v[i] = row_make(f, &to.d[i]);
		ents_free(&f->ents);
		f->ents = to;
		row_reset(&f->m, v, to.n);
		free(v);
		return obj_alive(o) && f->gen == gen;
	}
	int i = 0, j = 0;
	bool ok = true;
	while (ok && (i < f->ents.n || j < to.n)) {
		int c = next_change(f, &to, i, j);
		if (c < 0) {
			ent_free(&f->ents.d[i]);
			vec_del(&f->ents, i);
			row_remove(&f->m, i, 1);
		} else {
			Ent e = to.d[j++];
			if (c > 0) {
				vec_ins(&f->ents, i, e);
				row_insert(&f->m, i++, row_make(f, &e));
			} else {
				bool same = ent_same(&f->ents.d[i], &e);
				ent_free(&f->ents.d[i]);
				f->ents.d[i++] = e;
				if (!same) {
					JSValue old = f->m.rows.d[i - 1];
					f->m.rows.d[i - 1] = row_make(f, &e);
					row_changed(&f->m, i - 1);
					JS_FreeValue(js, old);
				}
			}
		}
		ok = obj_alive(o) && f->gen == gen;
	}
	for (; j < to.n; j++) ent_free(&to.d[j]);
	vec_free(&to);
	if (!ok) f->full = true; // rows and entries may differ now: start over next time
	return ok;
}

// ---- Reading ---------------------------------------------------------------------------
static void cancel(Folder* f) {
	f->gen++;
	timer_stop(&f->t);
	if (f->d) closedir(f->d);
	f->d = NULL;
	f->dirty = false;
	ents_free(&f->next);
}
static void consider(Folder* f, const char* n) {
	const Val* v = f->m.o.v;
	bool dot = !strcmp(n, "."), dots = !strcmp(n, "..");
	if (dot || dots) {
		if (!v[FL_DOTS].b) return;
		char* root = dots ? url_to_path(str_c(v[FL_ROOT].s)) : NULL;
		char* r = root ? path_norm(root) : NULL;
		bool top = r && !strcmp(r, f->path);
		free(root);
		free(r);
		if (top) return;
	} else if (*n == '.' && !v[FL_HIDDEN].b) return;
	struct stat st; // follows links, so dangling ones are skipped like files deleted meanwhile
	if (!utf8_ok(n) || fstatat(dirfd(f->d), n, &st, AT_NO_AUTOMOUNT)) return;
	bool dir = S_ISDIR(st.st_mode);
	if (dir ? !v[FL_DIRS].b : !S_ISREG(st.st_mode) || !v[FL_FILES].b || !accepted(f, n)) return;
	if (v[FL_READABLE].b && faccessat(dirfd(f->d), n, R_OK, AT_EACCESS)) return;
	Ent e = {xstrdup(n), NULL, dir, st.st_size, st.st_mtim.tv_sec * 1000LL + st.st_mtim.tv_nsec / 1000000, st.st_atim.tv_sec * 1000LL + st.st_atim.tv_nsec / 1000000};
	e.key = v[FL_SORTCASE].b ? e.name : lower_str(n);
	vec_push(&f->next, e);
}
static void announce(Folder* f) {
	if (!f->announce) return;
	f->announce = false;
	slot_notify(&f->m.o, FL_FOLDER);
	if (obj_alive(&f->m.o)) slot_notify(&f->m.o, FL_PARENT);
}
static void go_empty(Folder* f) { // no such directory
	QObj* o = obj_ref(&f->m.o);
	f->full = true;
	f->announce = false;
	if (publish(f, (Ents) {0})) set_int(o, FL_STATUS, ST_NULL);
	obj_unref(o);
}
static void finish(Folder* f) {
	closedir(f->d);
	f->d = NULL;
	Ents e = f->next;
	f->next = (Ents) {0};
	if (f->seen >= MAX_ENTRIES) warn("FolderListModel: %s has too many entries, the first %d are considered", f->path, MAX_ENTRIES);
	if (f->m.o.v[FL_SORT].i != SORT_NONE && e.n) qsort_r(e.d, (size_t) e.n, sizeof *e.d, ent_cmp, f);
	bool again = f->dirty;
	f->dirty = false;
	unsigned gen = f->gen;
	QObj* o = obj_ref(&f->m.o);
	bool ok = publish(f, e);
	if (ok) announce(f);
	if (ok && obj_alive(o) && f->gen == gen) set_int(o, FL_STATUS, ST_READY);
	if (again && obj_alive(o) && f->gen == gen) touched(f);
	obj_unref(o);
}
static void step(void* ud) {
	Folder* f = ud;
	double t0 = now_ms();
	if (!f->d) {
		if (!f->path) return;
		watch(f); // before reading, so that nothing is missed in between
		int fd = open(f->path, O_RDONLY | O_DIRECTORY | O_NONBLOCK | O_CLOEXEC);
		f->d = fd < 0 ? NULL : fdopendir(fd);
		if (!f->d) {
			if (fd >= 0) close(fd);
			if (!is_dir(f->path)) {
				watch_late(f);
				if (f->ents.n || f->m.o.v[FL_STATUS].i != ST_NULL) go_empty(f);
				return;
			}
			warn("FolderListModel: cannot read %s: %s", f->path, strerror(errno));
			unsigned gen = f->gen;
			QObj* o = obj_ref(&f->m.o);
			if (publish(f, (Ents) {0})) announce(f);
			if (obj_alive(o) && f->gen == gen) set_int(o, FL_STATUS, ST_READY);
			obj_unref(o);
			return;
		}
		f->seen = 0;
		f->took = 0;
		filters_load(f);
		QObj* o = obj_ref(&f->m.o);
		unsigned gen = f->gen;
		set_int(o, FL_STATUS, ST_LOADING);
		bool ok = obj_alive(o) && f->gen == gen;
		obj_unref(o);
		if (!ok) return;
	}
	struct dirent* e = NULL;
	for (int i = 0; i < SLICE && f->seen < MAX_ENTRIES && (e = readdir(f->d)); i++, f->seen++) consider(f, e->d_name);
	f->took += now_ms() - t0;
	if (!e || f->seen >= MAX_ENTRIES) finish(f);
	else timer_start(&f->t, 0, 0, step, f);
}
static void settings_changed(QObj* o, int slot) {
	Folder* f = (Folder*) o;
	if (!(o->fl & OF_COMPLETE) || !f->path || o->v[FL_STATUS].i == ST_NULL) return;
	cancel(f);
	f->full = true;
	timer_start(&f->t, 0, 0, step, f);
}
static void load(Folder* f) {
	cancel(f);
	unwatch(f);
	ino_idle();
	free(f->path);
	f->path = NULL;
	char* p = url_to_path(str_c(f->m.o.v[FL_FOLDER].s));
	if (p && *p == '/') f->path = path_norm(p);
	free(p);
	f->full = f->announce = true;
	if (f->path && is_dir(f->path)) timer_start(&f->t, 0, 0, step, f);
	else {
		if (f->path) watch_late(f);
		go_empty(f);
	}
}
static bool set_folder(QObj* o, int slot, const Val* v) {
	if (str_eq(o->v[slot].s, v->s)) return true;
	slot_store(o, slot, val_dup(*v)); // folderChanged comes with the contents
	if (o->fl & OF_COMPLETE) load((Folder*) o);
	return true;
}
static void fl_parent(QObj* o, int slot) {
	char *p = url_to_path(str_c(o->v[FL_FOLDER].s)), *n = p && *p == '/' ? path_norm(p) : NULL, *up = n && strcmp(n, "/") ? path_dir(n) : NULL;
	char* u = up && is_dir(n) ? to_url(up) : NULL;
	Val v = v_str(str_new(u ? u : ""));
	v.t = T_URL;
	slot_store(o, slot, v);
	free(p);
	free(n);
	free(up);
	free(u);
}

// ---- Type ------------------------------------------------------------------------------
static JSValue fl_get(QObj* o, int argc, JSValueConst* argv) {
	Folder* f = (Folder*) o;
	int i = js_int(ARG(0));
	JSValue r = JS_UNDEFINED;
	char* k = js_cstr(ARG(1));
	for (int n = 0; n < LEN(roles) && i >= 0 && i < f->m.rows.n; n++)
		if (!strcmp(roles[n], k)) r = js_prop(f->m.rows.d[i], k);
	free(k);
	return r;
}
static JSValue fl_is_folder(QObj* o, int argc, JSValueConst* argv) {
	Folder* f = (Folder*) o;
	int i = js_int(ARG(0));
	return JS_NewBool(js, i >= 0 && i < f->ents.n && f->ents.d[i].dir);
}
static JSValue fl_index_of(QObj* o, int argc, JSValueConst* argv) {
	Folder* f = (Folder*) o;
	char *s = js_cstr(ARG(0)), *p = url_to_path(s), *n = p && *p == '/' ? path_norm(p) : NULL, *d = n ? path_dir(n) : NULL;
	int r = -1;
	for (int i = 0; d && f->path && !strcmp(d, f->path) && i < f->ents.n && r < 0; i++)
		if (!strcmp(f->ents.d[i].name, path_base(n))) r = i;
	free(s);
	free(p);
	free(n);
	free(d);
	return JS_NewInt32(js, r);
}
static void fl_init(QObj* o) {
	Folder* f = (Folder*) o;
	f->wd = -1;
	f->m.roles = true;
	for (int i = 0; i < LEN(roles); i++) row_role(&f->m, roles[i]);
	JSValue a = js_array();
	js_push(a, js_str("*"));
	slot_store(o, FL_FILTERS, v_js(a));
}
static void fl_complete(QObj* o) {
	char *p = url_to_path(str_c(o->v[FL_FOLDER].s)), *cwd = !p || !is_dir(p) ? getcwd(NULL, 0) : NULL;
	if (cwd) { // Qt starts from the working directory rather than from nothing
		char* u = to_url(cwd);
		Val v = v_str(str_new(u));
		v.t = T_URL;
		slot_store(o, FL_FOLDER, v);
		free(u);
	}
	free(cwd);
	free(p);
	load((Folder*) o);
}
static void fl_destroy(QObj* o) {
	Folder* f = (Folder*) o;
	cancel(f);
	unwatch(f);
	ino_idle();
	filters_free(f);
	ents_free(&f->ents);
	free(f->path);
	f->path = NULL;
}
static const PropDef fl_props[] = {{FL_FOLDER, "folder", T_URL, .set = set_folder}, {FL_ROOT, "rootFolder", T_URL, .changed = settings_changed}, {FL_PARENT, "parentFolder", T_URL, PF_RO, .refresh = fl_parent},
    {FL_FILTERS, "nameFilters", T_VAR, .changed = settings_changed}, {FL_CASE, "caseSensitive", T_BOOL, .def = 1, .changed = settings_changed}, {FL_DIRS, "showDirs", T_BOOL, .def = 1, .changed = settings_changed},
    {FL_DIRSFIRST, "showDirsFirst", T_BOOL, .changed = settings_changed}, {FL_DOTS, "showDotAndDotDot", T_BOOL, .changed = settings_changed}, {FL_FILES, "showFiles", T_BOOL, .def = 1, .changed = settings_changed},
    {FL_HIDDEN, "showHidden", T_BOOL, .changed = settings_changed}, {FL_READABLE, "showOnlyReadable", T_BOOL, .changed = settings_changed}, {FL_SORT, "sortField", T_INT, .def = SORT_NAME, .changed = settings_changed},
    {FL_REVERSED, "sortReversed", T_BOOL, .changed = settings_changed}, {FL_SORTCASE, "sortCaseSensitive", T_BOOL, .def = 1, .changed = settings_changed}, {FL_STATUS, "status", T_INT, PF_RO}};
static const MethodDef fl_methods[] = {{"get", fl_get, 2}, {"isFolder", fl_is_folder, 1}, {"indexOf", fl_index_of, 1}};
static const EnumDef fl_enums[] = {{"Unsorted", SORT_NONE}, {"Name", SORT_NAME}, {"Time", SORT_TIME}, {"Size", SORT_SIZE}, {"Type", SORT_TYPE}, {"Null", ST_NULL}, {"Ready", ST_READY}, {"Loading", ST_LOADING}};
static TypeDef t_folder = {.name = "FolderListModel", .module = "Qt.labs.folderlistmodel", .super = &t_rowmodel, .size = sizeof(Folder), .nslots = FL_NSLOTS, PROPS(fl_props), METHODS(fl_methods), ENUMS(fl_enums),
    .init = fl_init, .complete = fl_complete, .destroy = fl_destroy};
void reg_folderlist(void);
void reg_folderlist(void) { type_register(&t_folder); }
