// desktop: DesktopEntries. Scans the XDG application directories once, on first use, then follows changes.
#include "engine_int.h"
#include "loop.h"
#include "shared.h"
#include "shell.h"
#include <dirent.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

enum { DE_ID, DE_NAME, DE_GENERIC, DE_CLASS, DE_NODISPLAY, DE_COMMENT, DE_ICON, DE_EXEC, DE_COMMAND, DE_CWD, DE_TERMINAL, DE_CATEGORIES, DE_KEYWORDS, DE_ACTIONS, DE_NSLOTS };
enum { DA_ID, DA_NAME, DA_ICON, DA_EXEC, DA_COMMAND, DA_NSLOTS };
static TypeDef t_entry, t_action;
static QObj *apps, *owner; // the model, and the parent of every entry
static Vec(QObj*) all;     // sorted by id
static int ino = -1;
static FdSrc* ino_src;
static Tmr settle;

// ---- Parsing ------------------------------------------------------------------------------------
static struct { char lang[16], terr[16], mod[32]; } sys;
static void split_locale(const char* s, size_t n, char lang[16], char terr[16], char mod[32]) { // lang[_TERRITORY][.codeset][@modifier]
	lang[0] = terr[0] = mod[0] = 0;
	size_t l = strcspn(s, "_.@");
	l = MIN(l, n);
	snprintf(lang, 16, "%.*s", (int) l, s ? s : "");
	const char *u = memchr(s, '_', n), *at = memchr(s, '@', n);
	if (u) snprintf(terr, 16, "%.*s", (int) MIN(strcspn(u + 1, ".@"), n - (size_t) (u + 1 - s)), u + 1);
	if (at) snprintf(mod, 32, "%.*s", (int) (n - (size_t) (at + 1 - s)), at + 1);
}
static int score(const char* loc, size_t n) { // 0: not ours
	char l[16], t[16], m[32];
	split_locale(loc, n, l, t, m);
	if (strcmp(l, sys.lang) || (*m && strcmp(m, sys.mod)) || (*t && strcmp(t, sys.terr))) return 0;
	return 1 + (*t ? 2 : 0) + (*m ? 1 : 0);
}
static JSValue parse_exec(const char* s) {
	JSValue out = js_array();
	Buf a = {0};
	bool quoted = false, percent = false, any = false; // any: an argument has begun, be it empty
	int esc = 0;
#define FLUSH() do { if (a.n || any) js_push(out, js_strn(a.n ? a.d : "", a.n)), a.n = 0, any = false; } while (0)
	for (; *s; s++) {
		char c = *s;
		if (!esc && c == '\\') esc = 1;
		else if (quoted) {
			if (c == '\\') {
				if (++esc == 4) buf_putc(&a, '\\'), esc = 0;
			} else if (esc == 2) buf_putc(&a, c), esc = 0;
			else if (esc) {
				static const char from[] = "sntr", to[] = " \n\t\r";
				const char* k = strchr(from, c);
				buf_putc(&a, k ? to[k - from] : c);
				esc = 0;
			} else if (c == '"' || c == '\'') quoted = false;
			else buf_putc(&a, c);
		} else if (esc) buf_putc(&a, c), esc = 0;
		else if (percent) { // field codes are dropped
			if (c == '%') buf_putc(&a, c);
			while ((s[1] & 0xc0) == 0x80) s++;
			percent = false;
		} else if (c == '%') percent = true;
		else if (c == '"' || c == '\'') quoted = any = true;
		else if (c == ' ') FLUSH();
		else buf_putc(&a, c);
	}
	FLUSH();
	buf_free(&a);
	return out;
}
static JSValue parse_list(const char* s) {
	JSValue out = js_array();
	while (*s) {
		size_t n = strcspn(s, ";");
		if (n) js_push(out, js_strn(s, n));
		s += n + (s[n] == ';');
	}
	return out;
}
// Files are anybody's: only the keys below are kept, and no more than MAX_ACTIONS groups besides the main one.
static const char* const keys[] = {"Name", "GenericName", "StartupWMClass", "Comment", "Icon", "Exec", "Path", "NoDisplay", "Terminal", "Categories", "Keywords", "Actions", "Type", "Hidden"};
enum { MAX_ACTIONS = 64 };
static int key_index(const char* key) {
	for (int i = 0; i < LEN(keys); i++)
		if (!strcmp(keys[i], key)) return i;
	return -1;
}
typedef struct { const char* name; struct { const char* val; int score; } kv[LEN(keys)]; } Section;
typedef Vec(Section) Groups;
static const char* kv_get(const Section* g, const char* key) { return g->kv[key_index(key)].val; }
static char* trim(char* s) {
	while (*s == ' ' || *s == '\t' || *s == '\r') s++;
	size_t n = strlen(s);
	while (n && strchr(" \t\r", s[n - 1])) s[--n] = 0;
	return s;
}
static void parse(char* text, Groups* out) { // cuts `text` up in place
	Section* g = NULL;
	for (char *next, *line = text; line; line = next) {
		next = strchr(line, '\n');
		if (next) *next++ = 0;
		line = trim(line);
		size_t n = strlen(line);
		if (!n || *line == '#') continue;
		if (*line == '[' && line[n - 1] == ']') {
			line[n - 1] = 0;
			g = NULL;
			if (strcmp(line + 1, "Desktop Entry") && strncmp(line + 1, "Desktop Action ", 15)) continue;
			for (int i = 0; i < out->n && !g; i++)
				if (!strcmp(out->d[i].name, line + 1)) g = &out->d[i];
			if (g || out->n > MAX_ACTIONS) continue;
			vec_push(out, ((Section) {.name = line + 1}));
			g = &out->d[out->n - 1];
			continue;
		}
		char* eq = strchr(line, '=');
		if (!eq || !g) continue;
		*eq = 0;
		int sc = 1; // an unlocalised key beats foreign translations and loses to ours
		char* br = strchr(line, '[');
		if (br && eq[-1] == ']') {
			sc = score(br + 1, (size_t) (eq - 1 - (br + 1)));
			sc = sc ? sc + 1 : 0;
			*br = 0;
		}
		int k = key_index(trim(line)); // blanks around the "=" do not count
		if (k >= 0 && (!g->kv[k].val || sc > g->kv[k].score)) g->kv[k].val = trim(eq + 1), g->kv[k].score = sc;
	}
}
static const Section* group(const Groups* g, const char* prefix, const char* name) {
	size_t n = strlen(prefix);
	for (int i = 0; i < g->n; i++)
		if (!strncmp(g->d[i].name, prefix, n) && !strcmp(g->d[i].name + n, name)) return &g->d[i];
	return NULL;
}

// ---- Objects ------------------------------------------------------------------------------------------
static bool same_list(JSValueConst a, JSValueConst b) { // of strings
	int n = js_len(a);
	bool same = JS_IsArray(a) && n == js_len(b);
	for (int i = 0; i < n && same; i++) {
		JSValue x = js_at(a, i), y = js_at(b, i);
		same = JS_IsStrictEqual(js, x, y);
		JS_FreeValue(js, x);
		JS_FreeValue(js, y);
	}
	return same;
}
static void put_list(QObj* o, int slot, JSValue v) {
	if (obj_alive(o) && !same_list(val_js(&o->v[slot]), v)) set_js(o, slot, v);
	else JS_FreeValue(js, v);
}
static void put_str(QObj* o, int slot, const char* s) {
	if (obj_alive(o)) set_str(o, slot, s ? s : "");
}
static void update(QObj* o, const Groups* g) {
	const Section* e = group(g, "", "Desktop Entry");
	static const struct { int slot; const char* key; } f[] = {{DE_NAME, "Name"}, {DE_GENERIC, "GenericName"}, {DE_CLASS, "StartupWMClass"}, {DE_COMMENT, "Comment"}, {DE_ICON, "Icon"}, {DE_EXEC, "Exec"}, {DE_CWD, "Path"}};
	for (int i = 0; i < LEN(f); i++) put_str(o, f[i].slot, kv_get(e, f[i].key));
	const char *nd = kv_get(e, "NoDisplay"), *term = kv_get(e, "Terminal"), *x;
	if (obj_alive(o)) set_bool(o, DE_NODISPLAY, nd && !strcmp(nd, "true"));
	if (obj_alive(o)) set_bool(o, DE_TERMINAL, term && !strcmp(term, "true"));
	put_list(o, DE_COMMAND, parse_exec((x = kv_get(e, "Exec")) ? x : ""));
	put_list(o, DE_CATEGORIES, parse_list((x = kv_get(e, "Categories")) ? x : ""));
	put_list(o, DE_KEYWORDS, parse_list((x = kv_get(e, "Keywords")) ? x : ""));
	JSValue ids = parse_list((x = kv_get(e, "Actions")) ? x : ""), acts = js_array(), old = JS_DupValue(js, val_js(&o->v[DE_ACTIONS]));
	for (int i = 0; i < js_len(ids) && js_len(acts) < MAX_ACTIONS && i < 4 * MAX_ACTIONS && obj_alive(o); i++) {
		JSValue idv = js_at(ids, i);
		char* id = js_cstr(idv);
		JS_FreeValue(js, idv);
		const Section* a = group(g, "Desktop Action ", id);
		QObj* k = NULL;
		for (int j = 0; a && j < js_len(old) && !k; j++) { // keep the object when the action survived
			JSValue v = js_at(old, j);
			k = js_obj(v);
			if (k && strcmp(str_c(k->v[DA_ID].s), id)) k = NULL;
			JS_FreeValue(js, v);
		}
		if (a && !k) {
			k = obj_new(&t_action, o);
			slot_store(k, DA_ID, v_str(str_new(id)));
		}
		if (k) {
			js_push(acts, obj_js(k));
			put_str(k, DA_NAME, kv_get(a, "Name"));
			put_str(k, DA_ICON, kv_get(a, "Icon"));
			put_str(k, DA_EXEC, kv_get(a, "Exec"));
			put_list(k, DA_COMMAND, parse_exec((x = kv_get(a, "Exec")) ? x : ""));
		}
		free(id);
	}
	if (obj_alive(o)) {
		for (int j = 0; j < js_len(old); j++) {
			JSValue v = js_at(old, j);
			QObj* k = js_obj(v);
			bool kept = false;
			for (int i = 0; i < js_len(acts) && !kept; i++) {
				JSValue w = js_at(acts, i);
				kept = js_obj(w) == k;
				JS_FreeValue(js, w);
			}
			if (k && !kept) obj_delete_later(k);
			JS_FreeValue(js, v);
		}
		slot_store(o, DE_ACTIONS, v_js(acts));
		slot_notify(o, DE_ACTIONS);
	} else JS_FreeValue(js, acts);
	JS_FreeValue(js, ids);
	JS_FreeValue(js, old);
}

// ---- Scanning --------------------------------------------------------------------------------------------------
typedef struct { char *id, *text; Groups g; } Found;
typedef Vec(Found) Founds;
static void found_free(Found* f) {
	vec_free(&f->g);
	free(f->id);
	free(f->text);
}
typedef struct Trail { const struct Trail* up; dev_t dev; ino_t ino; } Trail;
static int dirs_left; // of one scan: links may multiply
typedef struct { int wd; char* name; } Mark; // of a watch: which entry counts, NULL: every one
typedef Vec(Mark) Marks;
static Marks marks;
static void rescan(void* ud);
static void watch(const char* dir, char* name) { // takes name
	int wd = ino < 0 ? -1 : inotify_add_watch(ino, dir, (name ? IN_CREATE | IN_MOVED_TO | IN_MASK_ADD : IN_CLOSE_WRITE | IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO) | IN_ONLYDIR);
	if (wd < 0) return free(name);
	vec_push(&marks, ((Mark) {wd, name}));
}
static void marks_drop(Marks* old) { // watches the last scan no longer asked for
	for (int i = 0; i < old->n; i++) {
		bool used = false;
		for (int k = 0; k < marks.n && !used; k++) used = marks.d[k].wd == old->d[i].wd;
		for (int k = 0; k < i && !used; k++) used = old->d[k].wd == old->d[i].wd; // removed already
		if (!used && ino >= 0) inotify_rm_watch(ino, old->d[i].wd);
		free(old->d[i].name);
	}
	vec_free(old);
}
static void watch_above(const char* dir) { // not there yet: the nearest directory above tells when it comes
	char *p = xstrdup(dir), *name = NULL;
	while (!is_dir(p) && strcmp(p, "/") && strcmp(p, ".")) {
		free(name);
		name = xstrdup(path_base(p));
		char* up = path_dir(p);
		free(p);
		p = up;
	}
	if (name) {
		char* next = path_join(p, name);
		watch(p, name);
		if (is_dir(next)) timer_start(&settle, 100, 0, rescan, NULL); // came in between
		free(next);
	}
	free(p);
}
static void scan_dir(const char* dir, const char* prefix, Founds* out, int depth, const Trail* up) {
	DIR* d = opendir(dir);
	struct stat me;
	if (!d || fstat(dirfd(d), &me)) {
		if (d) closedir(d);
		else if (!depth) watch_above(dir);
		return;
	}
	Trail here = {up, me.st_dev, me.st_ino};
	for (const Trail* t = up; t; t = t->up)
		if (t->dev == me.st_dev && t->ino == me.st_ino) return (void) closedir(d); // a link back up
	if (--dirs_left < 0) return (void) closedir(d);
	watch(dir, NULL);
	for (struct dirent* e; (e = readdir(d));) {
		if (e->d_name[0] == '.' && (!e->d_name[1] || (e->d_name[1] == '.' && !e->d_name[2]))) continue;
		char* p = path_join(dir, e->d_name);
		struct stat st;
		if (stat(p, &st) == 0) {
			if (S_ISDIR(st.st_mode) && depth < 8) {
				char* sub = *prefix ? xasprintf("%s-%s", prefix, e->d_name) : xstrdup(e->d_name);
				scan_dir(p, sub, out, depth + 1, &here);
				free(sub);
			} else if (S_ISREG(st.st_mode) && ends_with(e->d_name, ".desktop")) {
				int base = (int) strlen(e->d_name) - 8;
				Found f = {.text = read_regular(p, 1 << 20, NULL)};
				if (f.text) {
					f.id = *prefix ? xasprintf("%s-%.*s", prefix, base, e->d_name) : xasprintf("%.*s", base, e->d_name);
					parse(f.text, &f.g);
					// The first hit wins: directories come in order of precedence.
					bool dup = false;
					for (int i = 0; i < out->n && !dup; i++) dup = !strcmp(out->d[i].id, f.id);
					if (dup) found_free(&f);
					else vec_push(out, f);
				}
			}
		}
		free(p);
	}
	closedir(d);
}
static int by_id(const void* a, const void* b) { return strcmp(((const Found*) a)->id, ((const Found*) b)->id); }
static void scan(void) {
	Founds f = {0};
	Marks was = marks;
	marks = (Marks) {0};
	dirs_left = 4096;
	char *home = xdg_dir("XDG_DATA_HOME", ".local/share"), *p = xasprintf("%s/applications", home);
	scan_dir(p, "", &f, 0, NULL);
	free(p);
	free(home);
	const char* env = getenv("XDG_DATA_DIRS");
	char *dirs = xstrdup(env && *env ? env : "/usr/local/share:/usr/share"), *save;
	for (char* d = strtok_r(dirs, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
		p = xasprintf("%s/applications", d);
		scan_dir(p, "", &f, 0, NULL);
		free(p);
	}
	free(dirs);
	marks_drop(&was);
	if (f.n) qsort(f.d, (size_t) f.n, sizeof *f.d, by_id);
	Vec(QObj*) old = {0};
	for (int i = 0; i < all.n; i++) vec_push(&old, all.d[i]);
	all.n = 0;
	for (int i = 0; i < f.n; i++) {
		const Section* e = group(&f.d[i].g, "", "Desktop Entry");
		const char *type = e ? kv_get(e, "Type") : NULL, *hidden = e ? kv_get(e, "Hidden") : NULL, *name = e ? kv_get(e, "Name") : NULL;
		if (type && !strcmp(type, "Application") && !(hidden && !strcmp(hidden, "true")) && name && *name) {
			QObj* o = NULL;
			for (int k = 0; k < old.n && !o; k++)
				if (old.d[k] && !strcmp(str_c(old.d[k]->v[DE_ID].s), f.d[i].id)) o = old.d[k], old.d[k] = NULL;
			if (!o) {
				o = obj_new(&t_entry, owner);
				slot_store(o, DE_ID, v_str(str_new(f.d[i].id)));
			}
			vec_push(&all, o);
			update(o, &f.d[i].g);
		}
		found_free(&f.d[i]);
	}
	vec_free(&f);
	for (int k = 0; k < old.n; k++)
		if (old.d[k]) model_remove(apps, old.d[k]), obj_delete_later(old.d[k]);
	vec_free(&old);
	for (int i = 0, at = 0; i < all.n; i++) {
		QObj* o = all.d[i];
		int have = model_index(apps, o);
		if (o->v[DE_NODISPLAY].b) {
			if (have >= 0) model_remove(apps, o);
			continue;
		}
		if (have < 0) model_insert(apps, at, o);
		at++;
	}
}
static void rescan(void* ud) {
	scan();
	emit_name(owner, "applicationsChanged", 0, NULL);
}
static void on_change(void* ud, int fd, uint32_t ev) {
	_Alignas(struct inotify_event) char b[4096];
	bool ours = false;
	for (ssize_t n; (n = read(fd, b, sizeof b)) > 0;)
		for (char* p = b; p < b + n; p += sizeof(struct inotify_event) + ((struct inotify_event*) p)->len) {
			const struct inotify_event* e = (void*) p;
			ours |= e->wd < 0; // some were lost
			for (int i = 0; i < marks.n && !ours; i++) ours = marks.d[i].wd == e->wd && (!marks.d[i].name || (e->len && !strcmp(marks.d[i].name, e->name)));
		}
	if (ours) timer_start(&settle, 100, 0, rescan, NULL); // package managers touch many files in a row
}
static void ready(void) {
	if (apps || !owner) return;
	const char* loc = getenv("LC_ALL");
	if (!loc || !*loc) loc = getenv("LC_MESSAGES");
	if (!loc || !*loc) loc = getenv("LANG");
	if (!loc) loc = "";
	split_locale(loc, strlen(loc), sys.lang, sys.terr, sys.mod);
	apps = model_new(owner);
	ino = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (ino >= 0) ino_src = loop_add_fd(ino, EPOLLIN, on_change, NULL);
	scan();
}

// ---- Lookup and types ---------------------------------------------------------------------------------------------
static QObj* by_name(const char* id) {
	ready();
	for (int i = 0; i < all.n; i++)
		if (!strcmp(str_c(all.d[i]->v[DE_ID].s), id)) return all.d[i];
	for (int i = 0; i < all.n; i++)
		if (!strcasecmp(str_c(all.d[i]->v[DE_ID].s), id)) return all.d[i];
	return NULL;
}
static JSValue m_byid(QObj* o, int argc, JSValueConst* argv) {
	char* id = js_cstr(ARG(0));
	QObj* e = by_name(id);
	free(id);
	return obj_js(e);
}
static JSValue m_heuristic(QObj* o, int argc, JSValueConst* argv) {
	char* n = js_cstr(ARG(0));
	QObj* e = by_name(n);
	for (int pass = 0; pass < 2 && !e; pass++)
		for (int i = 0; i < all.n && !e; i++) {
			const char* c = str_c(all.d[i]->v[DE_CLASS].s);
			if (*c && !(pass ? strcasecmp(c, n) : strcmp(c, n))) e = all.d[i];
		}
	free(n);
	return obj_js(e);
}
static JSValue apps_js(QObj* o, int slot) {
	ready();
	return obj_js(apps);
}
static QObj* desktop_singleton(void);
char* desktop_icon(const char* id) {
	desktop_singleton();
	char* s = xstrdup(id);
	if (ends_with(s, ".desktop")) s[strlen(s) - 8] = 0;
	QObj* e = by_name(s);
	free(s);
	return e && str_len(e->v[DE_ICON].s) ? xstrdup(str_c(e->v[DE_ICON].s)) : NULL;
}
static void execute(JSValueConst cmd, const char* cwd) {
	JSValue c = JS_NewObject(js);
	js_set(c, "command", JS_DupValue(js, cmd));
	js_set(c, "workingDirectory", js_str(cwd));
	proc_detached(c);
	JS_FreeValue(js, c);
}
static JSValue m_execute(QObj* o, int argc, JSValueConst* argv) { return execute(val_js(&o->v[DE_COMMAND]), str_c(o->v[DE_CWD].s)), JS_UNDEFINED; }
static JSValue m_action(QObj* o, int argc, JSValueConst* argv) { return execute(val_js(&o->v[DA_COMMAND]), o->parent ? str_c(o->parent->v[DE_CWD].s) : ""), JS_UNDEFINED; }
static void list_init(QObj* o) {
	for (int i = 0; i < o->shape->slots.n; i++)
		if (slot_type(o, i) == T_VAR) slot_store(o, i, v_js(js_array()));
}
static void ds_init(QObj* o) { owner = o; }
static void ds_destroy(QObj* o) {
	timer_stop(&settle);
	if (ino_src) loop_del_fd(ino_src);
	if (ino >= 0) close(ino);
	ino = -1;
	ino_src = NULL;
	Marks was = marks;
	marks = (Marks) {0};
	marks_drop(&was);
	vec_free(&all);
	apps = owner = NULL;
}
#define RS(s, n) {s, n, T_STR}
#define RB(s, n) {s, n, T_BOOL}
#define RV(s, n) {s, n, T_VAR, PF_RO}
static const PropDef de_props[] = {{DE_ID, "id", T_STR, PF_RO}, RS(DE_NAME, "name"), RS(DE_GENERIC, "genericName"), RS(DE_CLASS, "startupClass"), RB(DE_NODISPLAY, "noDisplay"), RS(DE_COMMENT, "comment"), RS(DE_ICON, "icon"), RS(DE_EXEC, "execString"), {DE_COMMAND, "command", T_VAR}, RS(DE_CWD, "workingDirectory"), RB(DE_TERMINAL, "runInTerminal"), {DE_CATEGORIES, "categories", T_VAR}, {DE_KEYWORDS, "keywords", T_VAR}, RV(DE_ACTIONS, "actions")};
static const PropDef da_props[] = {{DA_ID, "id", T_STR, PF_RO}, RS(DA_NAME, "name"), RS(DA_ICON, "icon"), RS(DA_EXEC, "execString"), {DA_COMMAND, "command", T_VAR}};
static const MethodDef de_methods[] = {{"execute", m_execute, 0}}, da_methods[] = {{"execute", m_action, 0}};
static TypeDef t_entry = {.name = "DesktopEntry", .module = "Quickshell", .size = sizeof(QObj), .nslots = DE_NSLOTS, PROPS(de_props), METHODS(de_methods), .fl = TF_UNCREATABLE, .init = list_init};
static TypeDef t_action = {.name = "DesktopAction", .module = "Quickshell", .size = sizeof(QObj), .nslots = DA_NSLOTS, PROPS(da_props), METHODS(da_methods), .fl = TF_UNCREATABLE, .init = list_init};
static const PropDef ds_props[] = {{0, "applications", T_VAR, PF_RO, .js_get = apps_js}};
static const MethodDef ds_methods[] = {{"byId", m_byid, 1}, {"heuristicLookup", m_heuristic, 1}};
static TypeDef t_entries = {.name = "DesktopEntries", .module = "Quickshell", .size = sizeof(QObj), .nslots = 1, PROPS(ds_props), METHODS(ds_methods), .fl = TF_SINGLETON, .init = ds_init, .destroy = ds_destroy};
static QObj* desktop_singleton(void) { return singleton(&t_entries); }
void reg_desktop(void) {
	TypeDef* t[] = {&t_entry, &t_action, &t_entries};
	for (int i = 0; i < LEN(t); i++) type_register(t[i]);
}
