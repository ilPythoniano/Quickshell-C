// qs_core: the Quickshell module's non-visual types: the Quickshell singleton, scopes, reload state, clocks,
// retainable objects, ScriptModel, LazyLoader and small helpers.
#include "image.h"
#include "loop.h"
#include "model.h"
#include "modules.h"
#include "shared.h"
#include "shell.h"
#include "wl.h"
#include <errno.h>
#include <math.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>

Shell shell = {.watch_files = true};

// ---- Paths ---------------------------------------------------------------------------------------
static char* own_dir(const char* over, const char* var, const char* rel) {
	char* d;
	if (over) d = xstrdup(over);
	else {
		char* base = xdg_dir(var, rel);
		d = xasprintf("%s/quickshell/by-shell/%s", base, shell.id ? shell.id : "unknown");
		free(base);
	}
	int e = mkdirs(d, 0755);
	if (e < 0) warn("could not create %s: %s", d, strerror(-e));
	return d;
}

// ---- Quickshell singleton ----------------------------------------------------------------------------
enum { QS_PID, QS_INSTANCE, QS_SHELLID, QS_APPID, QS_LAUNCH, QS_SCREENS, QS_SHELLDIR, QS_CONFIGDIR, QS_SHELLROOT, QS_CWD, QS_WATCH, QS_CLIP, QS_DATA, QS_STATE, QS_CACHE, QS_NSLOTS };
static TypeDef t_quickshell;
static QObj* qs_obj; // NULL until something uses the singleton
static bool popup_inhibited, clip_wanted;
static void qs_dir(QObj* o, int slot) { // created on first use only
	if (str_len(o->v[slot].s)) return;
	char* d = slot == QS_DATA ? own_dir(shell.data_dir, "XDG_DATA_HOME", ".local/share") : slot == QS_STATE ? own_dir(shell.state_dir, "XDG_STATE_HOME", ".local/state") : own_dir(shell.cache_dir, "XDG_CACHE_HOME", ".cache");
	slot_store(o, slot, v_str(str_new(d)));
	free(d);
}
static void clip_text(void* ud, const char* text) {
	if (!qs_obj || !strcmp(str_c(qs_obj->v[QS_CLIP].s), text ? text : "")) return;
	slot_store(qs_obj, QS_CLIP, v_str(str_new(text ? text : ""))); // set_str would go through clip_set and offer the text again
	slot_notify(qs_obj, QS_CLIP);
}
static void clip_changed(void) {
	if (qs_obj && clip_wanted) wl_clipboard_get(false, clip_text, NULL);
}
static void clip_refresh(QObj* o, int slot) { // the text arrives asynchronously; bindings then update
	if (clip_wanted) return;
	clip_wanted = true;
	wl_clipboard_get(false, clip_text, NULL);
}
static bool clip_set(QObj* o, int slot, const Val* v) {
	wl_clipboard_set(str_c(v->s), false);
	clip_wanted = true;
	if (!str_eq(o->v[slot].s, v->s)) {
		slot_store(o, slot, v_str(str_ref(v->s)));
		slot_notify(o, slot);
	}
	return true;
}
static JSValue screens_js(QObj* o, int slot) {
	JSValue a = js_array();
	for (int i = 0; i < screen_count(); i++) js_push(a, obj_js(screen_at(i)));
	return a;
}
static void screens_changed(void) {
	if (qs_obj) slot_notify(qs_obj, QS_SCREENS);
}
static bool cwd_set(QObj* o, int slot, const Val* v) {
	if (chdir(str_c(v->s)) < 0) {
		warn("Quickshell.workingDirectory: %s: %s", str_c(v->s), strerror(errno));
		return true;
	}
	char b[4096];
	Str* s = str_new(getcwd(b, sizeof b) ? b : str_c(v->s));
	if (str_eq(s, o->v[slot].s)) str_unref(s);
	else {
		slot_store(o, slot, v_str(s));
		slot_notify(o, slot);
	}
	return true;
}
static void watch_set(QObj* o, int slot) {
	shell.watch_files = o->v[slot].b;
	if (shell.watch_changed) shell.watch_changed();
}
static void qs_init(QObj* o) {
	qs_obj = o;
	char b[4096];
	slot_store(o, QS_PID, v_int(getpid()));
	slot_store(o, QS_INSTANCE, v_str(str_new(shell.instance)));
	slot_store(o, QS_SHELLID, v_str(str_new(shell.id)));
	slot_store(o, QS_APPID, v_str(str_new(shell.app_id)));
	slot_store(o, QS_LAUNCH, v_js(JS_NewDate(js, shell.launched)));
	for (int i = 0; i < 3; i++) slot_store(o, (int[]) {QS_SHELLDIR, QS_CONFIGDIR, QS_SHELLROOT}[i], v_str(str_new(shell.dir)));
	slot_store(o, QS_CWD, v_str(str_new(getcwd(b, sizeof b) ? b : "/")));
	slot_store(o, QS_WATCH, v_bool(shell.watch_files));
	win_screens_changed = screens_changed;
	wl_on_clipboard = clip_changed;
}
static void qs_destroy(QObj* o) {
	qs_obj = NULL;
	clip_wanted = false;
	win_screens_changed = NULL;
	wl_on_clipboard = NULL;
}
static JSValue m_reload(QObj* o, int argc, JSValueConst* argv) {
	if (shell.reload) shell.reload(JS_ToBool(js, ARG(0)) > 0);
	return JS_UNDEFINED;
}
static JSValue m_env(QObj* o, int argc, JSValueConst* argv) {
	char* n = js_cstr(ARG(0));
	const char* v = getenv(n);
	free(n);
	return v ? js_str(v) : JS_NULL;
}
static JSValue m_exec(QObj* o, int argc, JSValueConst* argv) { return proc_detached(ARG(0)), JS_UNDEFINED; }
static bool themed(const char* icon) {
	char* p = *icon ? icon_find(icon, 32, 1) : NULL;
	bool ok = p != NULL;
	free(p);
	return ok;
}
static JSValue m_icon(QObj* o, int argc, JSValueConst* argv) {
	char *icon = js_cstr(ARG(0)), *fb = JS_IsString(ARG(1)) ? js_cstr(ARG(1)) : NULL;
	Buf b = {0};
	if (!JS_IsBool(ARG(1)) || !JS_ToBool(js, ARG(1)) || themed(icon)) {
		buf_printf(&b, "image://icon/%s", icon);
		if (fb && *fb) buf_printf(&b, "?fallback=%s", fb);
	}
	JSValue r = js_str(b.d ? b.d : "");
	buf_free(&b);
	free(icon);
	free(fb);
	return r;
}
static JSValue m_hasicon(QObj* o, int argc, JSValueConst* argv) {
	char* icon = js_cstr(ARG(0));
	bool ok = themed(icon);
	free(icon);
	return JS_NewBool(js, ok);
}
static JSValue sub_path(QObj* o, int slot, JSValueConst arg) {
	char *p = js_cstr(arg), *r = xasprintf("%s/%s", str_c(slot_get(o, slot)->s), p);
	JSValue v = js_str(r);
	free(p);
	free(r);
	return v;
}
static JSValue m_shellpath(QObj* o, int argc, JSValueConst* argv) { return sub_path(o, QS_SHELLDIR, ARG(0)); }
static JSValue m_configpath(QObj* o, int argc, JSValueConst* argv) {
	warn("Quickshell.configPath() is deprecated and may be removed in a future release. Use Quickshell.shellPath().");
	return sub_path(o, QS_SHELLDIR, ARG(0));
}
static JSValue m_datapath(QObj* o, int argc, JSValueConst* argv) { return sub_path(o, QS_DATA, ARG(0)); }
static JSValue m_statepath(QObj* o, int argc, JSValueConst* argv) { return sub_path(o, QS_STATE, ARG(0)); }
static JSValue m_cachepath(QObj* o, int argc, JSValueConst* argv) { return sub_path(o, QS_CACHE, ARG(0)); }
static JSValue m_inhibit(QObj* o, int argc, JSValueConst* argv) { return popup_inhibited = true, JS_UNDEFINED; }
static bool at_least(const char* have, JSValueConst major, JSValueConst minor) {
	int a = 0, b = 0, x = js_int(major), y = js_int(minor);
	sscanf(have, "%d.%d", &a, &b);
	return a > x || (a == x && b >= y);
}
static JSValue m_hasversion(QObj* o, int argc, JSValueConst* argv) { return JS_NewBool(js, at_least(QS_VERSION, ARG(0), ARG(1)) && (argc < 3 || !js_len(argv[2]))); }
static JSValue m_hasqt(QObj* o, int argc, JSValueConst* argv) { return JS_NewBool(js, at_least("6.9", ARG(0), ARG(1))); } // the QtQuick level this runtime follows
bool shell_popup_inhibited(void) {
	bool r = popup_inhibited;
	popup_inhibited = false;
	return r;
}
void shell_signal(const char* name, const char* arg) {
	if (!qs_obj) return;
	JSValue v = js_str(arg ? arg : "");
	emit_name(qs_obj, name, arg ? 1 : 0, &v);
	JS_FreeValue(js, v);
}
#define RS(s, n) {s, n, T_STR, PF_RO}
static const PropDef qs_props[] = {{QS_PID, "processId", T_INT, PF_RO}, RS(QS_INSTANCE, "instanceId"), RS(QS_SHELLID, "shellId"), RS(QS_APPID, "appId"), {QS_LAUNCH, "launchTime", T_VAR, PF_RO}, {QS_SCREENS, "screens", T_VAR, PF_RO, .js_get = screens_js}, RS(QS_SHELLDIR, "shellDir"), RS(QS_CONFIGDIR, "configDir"), RS(QS_SHELLROOT, "shellRoot"),
    {QS_CWD, "workingDirectory", T_STR, .set = cwd_set}, {QS_WATCH, "watchFiles", T_BOOL, .changed = watch_set}, {QS_CLIP, "clipboardText", T_STR, .set = clip_set, .refresh = clip_refresh}, {QS_DATA, "dataDir", T_STR, PF_RO, .refresh = qs_dir}, {QS_STATE, "stateDir", T_STR, PF_RO, .refresh = qs_dir}, {QS_CACHE, "cacheDir", T_STR, PF_RO, .refresh = qs_dir}};
static const SigDef qs_sigs[] = {{"lastWindowClosed", NULL}, {"reloadCompleted", NULL}, {"reloadFailed", "errorString"}};
static const MethodDef qs_methods[] = {{"reload", m_reload, 1}, {"env", m_env, 1}, {"execDetached", m_exec, 1}, {"iconPath", m_icon, 2}, {"hasThemeIcon", m_hasicon, 1}, {"shellPath", m_shellpath, 1}, {"configPath", m_configpath, 1}, {"dataPath", m_datapath, 1}, {"statePath", m_statepath, 1}, {"cachePath", m_cachepath, 1}, {"inhibitReloadPopup", m_inhibit, 0}, {"hasVersion", m_hasversion, 2}, {"hasQtVersion", m_hasqt, 2}};
static TypeDef t_quickshell = {.name = "Quickshell", .module = "Quickshell", .size = sizeof(QObj), .nslots = QS_NSLOTS, PROPS(qs_props), SIGS(qs_sigs), METHODS(qs_methods), .fl = TF_SINGLETON, .init = qs_init, .destroy = qs_destroy};

// ---- Reloadable, Scope, Singleton, ShellRoot ----------------------------------------------------------------
enum { RL_ID, RL_NSLOTS };
static const PropDef rl_props[] = {{RL_ID, "reloadableId", T_STR}};
static TypeDef t_reloadable = {.name = "Reloadable", .module = "Quickshell", .size = sizeof(QObj), .nslots = RL_NSLOTS, PROPS(rl_props), .fl = TF_UNCREATABLE};
enum { SC_CHILDREN = RL_NSLOTS, SC_NSLOTS };
static const PropDef sc_props[] = {{SC_CHILDREN, "children", T_LIST}};
static TypeDef t_scope = {.name = "Scope", .module = "Quickshell", .super = &t_reloadable, .size = sizeof(QObj), .nslots = SC_NSLOTS, PROPS(sc_props), .default_prop = "children"};
static TypeDef t_single = {.name = "Singleton", .module = "Quickshell", .super = &t_scope, .size = sizeof(QObj), .nslots = SC_NSLOTS};
enum { SR_SETTINGS = SC_NSLOTS, SR_NSLOTS };
static JSValue settings_js(QObj* o, int slot) { return obj_js(singleton(&t_quickshell)); } // same two properties
static const PropDef sr_props[] = {{SR_SETTINGS, "settings", T_VAR, PF_RO, .js_get = settings_js}};
static TypeDef t_shellroot = {.name = "ShellRoot", .module = "Quickshell", .super = &t_scope, .size = sizeof(QObj), .nslots = SR_NSLOTS, PROPS(sr_props)};

// ---- PersistentProperties and state handover ----------------------------------------------------------------------
typedef struct { QObj o; bool done; } Persist;
static TypeDef t_persist;
static void persist_late(void* ud) { // created outside of a (re)load
	Persist* p = ud;
	if (p->done || !obj_alive(&p->o)) return;
	p->done = true;
	emit_name(&p->o, "loaded", 0, NULL);
}
static void persist_complete(QObj* o) { loop_defer(persist_late, o); }
static void persist_destroy(QObj* o) { loop_defer_cancel(persist_late, o); }
static void persist_take(Persist* p, QObj* old) {
	QObj* o = &p->o;
	if (p->done) return;
	p->done = true;
	loop_defer_cancel(persist_late, p);
	obj_ref(o);
	if (old)
		for (int i = RL_NSLOTS; i < o->shape->slots.n && obj_alive(o); i++) {
			const SlotInfo* si = slot_info(o, i);
			int from = si->fl & PF_RO ? -1 : slot_find(old, si->cname);
			if (from < RL_NSLOTS) continue;
			JSValue v = obj_get(old, si->cname);
			// Objects of the old generation are about to die.
			if (!js_obj(v)) set_slot_js(o, i, v, true);
			JS_FreeValue(js, v);
		}
	if (obj_alive(o)) emit_name(o, "loaded", 0, NULL);
	if (old && obj_alive(o)) emit_name(o, "reloaded", 0, NULL);
	obj_unref(o);
}
static const SigDef persist_sigs[] = {{"loaded", NULL}, {"reloaded", NULL}};
static TypeDef t_persist = {.name = "PersistentProperties", .module = "Quickshell", .super = &t_reloadable, .size = sizeof(Persist), .nslots = RL_NSLOTS, SIGS(persist_sigs), .complete = persist_complete, .destroy = persist_destroy};

static QObj* by_reload_id(QObj* p, const char* id) { // does not enter other reload scopes
	for (int i = 0; i < p->nkids; i++) {
		QObj* k = p->kids[i];
		if (obj_isa(k, &t_reloadable)) {
			if (!strcmp(str_c(k->v[RL_ID].s), id)) return k;
		} else if ((k = by_reload_id(k, id))) return k;
	}
	return NULL;
}
static void reload_at(QObj* o, QObj* old, QObj* old_root);
static void reload_kids(QObj* o, QObj* old_root) {
	obj_ref(o);
	for (int i = 0; obj_alive(o) && i < o->nkids; i++) reload_at(o->kids[i], NULL, old_root);
	obj_unref(o);
}
static void reload_at(QObj* o, QObj* old, QObj* old_root) { // old: the counterpart, when its position gives it away
	if (!obj_isa(o, &t_reloadable)) {
		static TypeDef* variants;
		if (!variants) variants = type_find("Quickshell", "Variants");
		if (old && variants && obj_isa(o, variants) && obj_isa(old, variants)) { // instances in model order
			obj_ref(o);
			for (int i = 0; obj_alive(o) && i < o->nkids; i++) reload_at(o->kids[i], i < old->nkids ? old->kids[i] : NULL, i < old->nkids ? old->kids[i] : NULL);
			obj_unref(o);
		} else reload_kids(o, old ? old : old_root);
		return;
	}
	const char* id = str_c(o->v[RL_ID].s);
	if (*id && old_root) {
		QObj* k = by_reload_id(old_root, id);
		if (k) old = k;
	}
	if (old && !obj_isa(old, &t_reloadable)) old = NULL;
	if (obj_isa(o, &t_persist)) persist_take((Persist*) o, old && obj_isa(old, &t_persist) ? old : NULL);
	else if (obj_isa(o, &t_scope)) {
		if (old && !obj_isa(old, &t_scope)) old = NULL;
		obj_ref(o);
		for (int i = 0; obj_alive(o) && i < o->nkids; i++) reload_at(o->kids[i], old && i < old->nkids && old->kids[i]->type == o->kids[i]->type ? old->kids[i] : NULL, old);
		obj_unref(o);
	} else reload_kids(o, old);
}
void reload_state(QObj* fresh, QObj* old) { reload_at(fresh, old, old); }

// ---- SystemClock -------------------------------------------------------------------------------------------------------
// All clocks share one timerfd on the wall clock: it follows time changes and fires right after a suspend.
enum { CK_ENABLED, CK_PRECISION, CK_DATE, CK_H, CK_M, CK_S, CK_NSLOTS };
static Vec(QObj*) clocks;
static int clock_fd = -1;
static void clock_show(QObj* o) {
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	struct tm tm;
	localtime_r(&ts.tv_sec, &tm);
	int p = o->v[CK_PRECISION].i;
	if (p < 3) tm.tm_sec = 0;
	if (p < 2) tm.tm_min = 0;
	double ms = (double) mktime(&tm) * 1000, old = NAN;
	JS_ToFloat64(js, &old, val_js(&o->v[CK_DATE]));
	if (ms == old) return;
	slot_store(o, CK_H, v_int(tm.tm_hour));
	slot_store(o, CK_M, v_int(tm.tm_min));
	slot_store(o, CK_S, v_int(tm.tm_sec));
	slot_store(o, CK_DATE, v_js(JS_NewDate(js, ms)));
	obj_ref(o);
	for (int i = CK_DATE; i <= CK_S && obj_alive(o); i++) slot_notify(o, i);
	obj_unref(o);
}
static void clock_arm(void) {
	int best = 0;
	for (int i = 0; i < clocks.n; i++) best = MAX(best, CLAMP(clocks.d[i]->v[CK_PRECISION].i, 1, 3));
	struct itimerspec it = {0};
	if (best) {
		struct timespec now;
		clock_gettime(CLOCK_REALTIME, &now);
		struct tm tm;
		localtime_r(&now.tv_sec, &tm); // zones may be off by half an hour, so count from the local time
		int into = best == 3 ? 0 : best == 2 ? tm.tm_sec : tm.tm_min * 60 + tm.tm_sec, unit = best == 3 ? 1 : best == 2 ? 60 : 3600;
		it.it_value.tv_sec = now.tv_sec - into + unit;
		it.it_value.tv_nsec = 1000000; // just past the boundary
	}
	if (clock_fd >= 0) timerfd_settime(clock_fd, TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET, &it, NULL);
}
static void clock_tick(void* ud, int fd, uint32_t ev) {
	uint64_t n;
	(void) !read(fd, &n, sizeof n); // ECANCELED: the clock was set, which is just as interesting
	for (int i = clocks.n - 1; i >= 0; i--)
		if (i < clocks.n) clock_show(clocks.d[i]);
	clock_arm();
}
static void clock_off(QObj* o) {
	for (int i = 0; i < clocks.n; i++)
		if (clocks.d[i] == o) {
			vec_del(&clocks, i);
			break;
		}
	if (!clocks.n) vec_free(&clocks);
}
static void clock_sync(QObj* o, int slot) {
	if (!(o->fl & OF_COMPLETE)) return;
	clock_off(o);
	if (o->v[CK_ENABLED].b) {
		static FdSrc* src __attribute__((used));
		if (clock_fd < 0) {
			clock_fd = timerfd_create(CLOCK_REALTIME, TFD_NONBLOCK | TFD_CLOEXEC);
			src = loop_add_fd(clock_fd, EPOLLIN, clock_tick, NULL);
		}
		vec_push(&clocks, o);
		clock_show(o);
	}
	clock_arm();
}
static void clock_complete(QObj* o) {
	o->fl |= OF_COMPLETE;
	clock_sync(o, 0);
}
static void clock_destroy(QObj* o) {
	clock_off(o);
	clock_arm();
}
static const PropDef clock_props[] = {{CK_ENABLED, "enabled", T_BOOL, .def = 1, .changed = clock_sync}, {CK_PRECISION, "precision", T_INT, .def = 3, .changed = clock_sync}, {CK_DATE, "date", T_VAR, PF_RO}, {CK_H, "hours", T_INT, PF_RO}, {CK_M, "minutes", T_INT, PF_RO}, {CK_S, "seconds", T_INT, PF_RO}};
static const EnumDef clock_enums[] = {{"Hours", 1}, {"Minutes", 2}, {"Seconds", 3}};
static void clock_init(QObj* o) { slot_store(o, CK_DATE, v_js(JS_NewDate(js, 0))); }
static TypeDef t_clock = {.name = "SystemClock", .module = "Quickshell", .size = sizeof(QObj), .nslots = CK_NSLOTS, PROPS(clock_props), ENUMS(clock_enums), .init = clock_init, .complete = clock_complete, .destroy = clock_destroy};

// ---- ElapsedTimer ------------------------------------------------------------------------------------------------------------
typedef struct { QObj o; struct timespec t0; } Elapsed;
static double elapsed(QObj* o, bool restart) { // ns
	Elapsed* e = (Elapsed*) o;
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	double ns = (double) (t.tv_sec - e->t0.tv_sec) * 1e9 + (double) (t.tv_nsec - e->t0.tv_nsec);
	if (restart) e->t0 = t;
	return ns;
}
static JSValue el_s(QObj* o, int argc, JSValueConst* argv) { return JS_NewFloat64(js, elapsed(o, false) / 1e9); }
static JSValue el_rs(QObj* o, int argc, JSValueConst* argv) { return JS_NewFloat64(js, elapsed(o, true) / 1e9); }
static JSValue el_ms(QObj* o, int argc, JSValueConst* argv) { return JS_NewFloat64(js, floor(elapsed(o, false) / 1e6)); }
static JSValue el_rms(QObj* o, int argc, JSValueConst* argv) { return JS_NewFloat64(js, floor(elapsed(o, true) / 1e6)); }
static JSValue el_ns(QObj* o, int argc, JSValueConst* argv) { return JS_NewFloat64(js, elapsed(o, false)); }
static JSValue el_rns(QObj* o, int argc, JSValueConst* argv) { return JS_NewFloat64(js, elapsed(o, true)); }
static const MethodDef el_methods[] = {{"elapsed", el_s, 0}, {"restart", el_rs, 0}, {"elapsedMs", el_ms, 0}, {"restartMs", el_rms, 0}, {"elapsedNs", el_ns, 0}, {"restartNs", el_rns, 0}};
static void el_init(QObj* o) { elapsed(o, true); }
static TypeDef t_elapsed = {.name = "ElapsedTimer", .module = "Quickshell", .size = sizeof(Elapsed), METHODS(el_methods), .init = el_init};

// ---- Retainable ---------------------------------------------------------------------------------------------------------------
enum { RT_RETAINED, RT_NSLOTS };
typedef struct { QObj o; int refs, locks; bool dropped; } Retain;
static TypeDef t_retainable, t_retain_att;
static void retain_finish(Retain* r) {
	if (!r->dropped || !obj_alive(&r->o)) return;
	r->dropped = false;
	obj_ref(&r->o);
	emit_name(&r->o, "aboutToDestroy", 0, NULL);
	if (obj_alive(&r->o) && r->o.parent) obj_delete_later(r->o.parent);
	obj_unref(&r->o);
}
static void retain_unref(Retain* r) {
	if (--r->refs == 0) retain_finish(r);
}
void retain_destroy(QObj* o) {
	Retain* r = (Retain*) attached_get(o, &t_retainable, false);
	if (!r) {
		obj_delete_later(o);
		return;
	}
	if (r->dropped) return;
	obj_ref(&r->o);
	emit_name(&r->o, "dropped", 0, NULL);
	if (obj_alive(&r->o)) {
		r->dropped = true;
		if (!r->refs) retain_finish(r);
		else set_bool(&r->o, RT_RETAINED, true);
	}
	obj_unref(&r->o);
}
static JSValue rt_lock(QObj* o, int argc, JSValueConst* argv) {
	Retain* r = (Retain*) o;
	r->locks++;
	r->refs++;
	return JS_UNDEFINED;
}
static JSValue rt_unlock(QObj* o, int argc, JSValueConst* argv) {
	Retain* r = (Retain*) o;
	if (r->locks < 1) warn("Retainable object %s unlocked more times than it was locked!", o->parent ? o->parent->type->name : "");
	else r->locks--, retain_unref(r);
	return JS_UNDEFINED;
}
static JSValue rt_force(QObj* o, int argc, JSValueConst* argv) { return retain_finish((Retain*) o), JS_UNDEFINED; }
static const PropDef rt_props[] = {{RT_RETAINED, "retained", T_BOOL, PF_RO}};
static const SigDef rt_sigs[] = {{"dropped", NULL}, {"aboutToDestroy", NULL}};
static const MethodDef rt_methods[] = {{"lock", rt_lock, 0}, {"unlock", rt_unlock, 0}, {"forceUnlock", rt_force, 0}};
static TypeDef t_retain_att = {.name = "RetainableHook", .size = sizeof(Retain), .nslots = RT_NSLOTS, PROPS(rt_props), SIGS(rt_sigs), METHODS(rt_methods), .fl = TF_ATTACHED_ONLY};
static TypeDef t_retainable = {.name = "Retainable", .module = "Quickshell", .size = sizeof(QObj), .fl = TF_UNCREATABLE, .attached = &t_retain_att};

enum { LK_OBJECT, LK_LOCKED, LK_RETAINED, LK_NSLOTS };
typedef struct { QObj o; Retain* r; } RetLock;
static void lk_sig(void* ud, QObj* h, int argc, JSValueConst* argv) {
	QObj* o = ud;
	Retain* r = (Retain*) h;
	set_bool(o, LK_RETAINED, h->v[RT_RETAINED].b && r->dropped);
}
static void lk_dropped(void* ud, QObj* h, int argc, JSValueConst* argv) { emit_name(ud, "dropped", 0, NULL); }
static void lk_about(void* ud, QObj* h, int argc, JSValueConst* argv) { emit_name(ud, "aboutToDestroy", 0, NULL); }
static void lk_release(RetLock* l) {
	Retain* r = l->r;
	l->r = NULL;
	if (!r) return;
	if (obj_alive(&r->o)) {
		obj_disconnect(&r->o, -1, lk_sig, l);
		obj_disconnect(&r->o, -1, lk_dropped, l);
		obj_disconnect(&r->o, -1, lk_about, l);
		if (l->o.v[LK_LOCKED].b) retain_unref(r);
	}
	obj_unref(&r->o);
}
static void lk_object(QObj* o, int slot) {
	RetLock* l = (RetLock*) o;
	lk_release(l);
	if (!obj_alive(o)) return;
	QObj* k = slot_obj(o, slot);
	if (k && (l->r = (Retain*) attached_get(k, &t_retainable, true))) {
		QObj* h = obj_ref(&l->r->o);
		obj_connect(h, RT_RETAINED, lk_sig, l);
		obj_connect(h, sig_find(h, "dropped"), lk_dropped, l);
		obj_connect(h, sig_find(h, "aboutToDestroy"), lk_about, l);
		if (o->v[LK_LOCKED].b) l->r->refs++;
	}
	set_bool(o, LK_RETAINED, l->r && l->r->dropped);
}
static void lk_locked(QObj* o, int slot) {
	RetLock* l = (RetLock*) o;
	if (!l->r || !obj_alive(&l->r->o)) return;
	if (o->v[slot].b) l->r->refs++;
	else retain_unref(l->r);
}
static void lk_destroy(QObj* o) { lk_release((RetLock*) o); }
static const PropDef lk_props[] = {{LK_OBJECT, "object", T_OBJ, .changed = lk_object}, {LK_LOCKED, "locked", T_BOOL, .changed = lk_locked}, {LK_RETAINED, "retained", T_BOOL, PF_RO}};
static const SigDef lk_sigs[] = {{"dropped", NULL}, {"aboutToDestroy", NULL}};
static TypeDef t_retlock = {.name = "RetainableLock", .module = "Quickshell", .size = sizeof(RetLock), .nslots = LK_NSLOTS, PROPS(lk_props), SIGS(lk_sigs), .destroy = lk_destroy};

// ---- ScriptModel ------------------------------------------------------------------------------------------------------------------
enum { SM_VALUES = RM_NSLOTS, SM_PROP, SM_MODE, SM_NSLOTS };
typedef struct { RowModel m; bool busy, again; } ScriptModel;
static void sm_apply(ScriptModel* s) {
	QObj* o = &s->m.o;
	if (s->busy) { // a delegate changed the values while they were being applied
		s->again = true;
		return;
	}
	s->busy = true;
	obj_ref(o);
	do {
		s->again = false;
		JSValue a = JS_DupValue(js, val_js(&o->v[SM_VALUES]));
		int n = js_len(a);
		JSValue* v = xcalloc((size_t) MAX(n, 1), sizeof *v);
		for (int i = 0; i < n; i++) v[i] = js_at(a, i);
		JS_FreeValue(js, a);
		char* key = str_len(o->v[SM_PROP].s) ? xstrdup(str_c(o->v[SM_PROP].s)) : NULL;
		s->m.deep = o->v[SM_MODE].i == 1;
		row_diff(&s->m, v, n, key); // takes the values
		free(key);
		free(v);
	} while (s->again && obj_alive(o));
	if (obj_alive(o)) s->busy = false;
	obj_unref(o);
}
static void sm_changed(QObj* o, int slot) { sm_apply((ScriptModel*) o); }
static bool sm_set(QObj* o, int slot, const Val* v) { // a list, or anything array-like; kept as a copy
	JSValue a = JS_UNDEFINED, src = val_to_js(v);
	if (JS_IsArray(src)) {
		a = js_array();
		for (int i = 0, n = js_len(src); i < n; i++) js_push(a, js_at(src, i));
	} else if (JS_IsNull(src) || JS_IsUndefined(src)) a = js_array();
	else {
		a = js_array();
		js_push(a, JS_DupValue(js, src));
	}
	JS_FreeValue(js, src);
	slot_store(o, slot, v_js(a));
	sm_apply((ScriptModel*) o);
	if (obj_alive(o)) slot_notify(o, slot);
	return true;
}
static void sm_init(QObj* o) { slot_store(o, SM_VALUES, v_js(js_array())); }
static const PropDef sm_props[] = {{SM_VALUES, "values", T_VAR, .set = sm_set}, {SM_PROP, "objectProp", T_STR, .changed = sm_changed}, {SM_MODE, "comparisonMode", T_INT}};
static TypeDef t_scriptmodel = {.name = "ScriptModel", .module = "Quickshell", .super = &t_rowmodel, .size = sizeof(ScriptModel), .nslots = SM_NSLOTS, PROPS(sm_props), .init = sm_init};
static const EnumDef compare_enums[] = {{"Identity", 0}, {"Structure", 1}};

// ---- LazyLoader -----------------------------------------------------------------------------------------------------------------------
enum { LL_ITEM = RL_NSLOTS, LL_LOADING, LL_ACTIVE, LL_ASYNC, LL_COMP, LL_SOURCE, LL_NSLOTS };
typedef struct { QObj o; QObj* item; Tmr tmr; bool ready, making; } Lazy;
static void ll_drop(Lazy* l) {
	timer_stop(&l->tmr);
	QObj* k = l->item;
	l->item = NULL;
	if (!k) return;
	if (obj_alive(k)) obj_delete_later(k);
	obj_unref(k);
}
static void ll_put(QObj* o, int slot, bool v) { // past the setters
	if (!obj_alive(o) || o->v[slot].b == v) return;
	slot_store(o, slot, v_bool(v));
	slot_notify(o, slot);
}
static void ll_make(void* ud) {
	Lazy* l = ud;
	QObj* o = &l->o;
	timer_stop(&l->tmr);
	if (l->item || l->making || !obj_alive(o)) return;
	QObj* c = slot_obj(o, LL_COMP);
	if (!c && str_len(o->v[LL_SOURCE].s)) c = component_from_url(str_c(o->v[LL_SOURCE].s), NULL, o);
	obj_ref(o);
	l->making = true;
	QObj* k = c ? component_create(c, o, NULL, JS_UNDEFINED) : NULL;
	if (!obj_alive(o)) goto end;
	l->making = false;
	ll_put(o, LL_LOADING, false);
	if (!k || !obj_alive(k)) goto end;
	l->item = obj_ref(k);
	slot_store(o, LL_ITEM, v_obj(k));
	ll_put(o, LL_ACTIVE, true);
	ll_put(o, LL_ASYNC, true);
	if (obj_alive(o)) slot_notify(o, LL_ITEM);
end:
	obj_unref(o);
}
static void ll_off(Lazy* l) {
	QObj* o = &l->o;
	bool had = l->item != NULL;
	ll_drop(l);
	slot_store(o, LL_ITEM, v_obj(NULL));
	ll_put(o, LL_LOADING, false);
	ll_put(o, LL_ACTIVE, false);
	ll_put(o, LL_ASYNC, false);
	if (had && obj_alive(o)) slot_notify(o, LL_ITEM);
}
static void ll_later(Lazy* l) { // in the background: once the loop is free
	if (l->item || timer_active(&l->tmr)) return;
	timer_start(&l->tmr, 1, 0, ll_make, l);
	ll_put(&l->o, LL_LOADING, true);
}
static bool ll_set(QObj* o, int slot, const Val* v) {
	Lazy* l = (Lazy*) o;
	if (!l->ready) { // remembered until completion
		o->v[slot].b = v->b;
		return true;
	}
	if (slot == LL_LOADING) {
		if (v->b) ll_later(l);
		else if (!l->item) ll_off(l);
	} else if (!v->b) ll_off(l);
	else if (slot == LL_ACTIVE) ll_make(l);
	else ll_later(l);
	return true;
}
static void ll_item(QObj* o, int slot) { // reading the item finishes a background load
	Lazy* l = (Lazy*) o;
	if (timer_active(&l->tmr)) ll_make(l);
}
static void ll_changed(QObj* o, int slot) {
	Lazy* l = (Lazy*) o;
	if (!l->ready || !o->v[LL_ACTIVE].b) return;
	ll_drop(l);
	slot_store(o, LL_ITEM, v_obj(NULL));
	ll_make(l);
}
static void ll_complete(QObj* o) {
	Lazy* l = (Lazy*) o;
	l->ready = true;
	bool now = o->v[LL_ACTIVE].b, later = o->v[LL_ASYNC].b || o->v[LL_LOADING].b;
	o->v[LL_ACTIVE].b = o->v[LL_ASYNC].b = o->v[LL_LOADING].b = false;
	if (now) ll_make(l);
	else if (later) ll_later(l);
}
static void ll_destroy(QObj* o) {
	Lazy* l = (Lazy*) o;
	timer_stop(&l->tmr);
	if (l->item) obj_unref(l->item);
	l->item = NULL;
}
static const PropDef ll_props[] = {{LL_ITEM, "item", T_OBJ, PF_RO, .refresh = ll_item}, {LL_LOADING, "loading", T_BOOL, .set = ll_set}, {LL_ACTIVE, "active", T_BOOL, .set = ll_set}, {LL_ASYNC, "activeAsync", T_BOOL, .set = ll_set}, {LL_COMP, "component", T_OBJ, PF_COMP, .changed = ll_changed}, {LL_SOURCE, "source", T_URL, .changed = ll_changed}};
static TypeDef t_lazy = {.name = "LazyLoader", .module = "Quickshell", .super = &t_reloadable, .size = sizeof(Lazy), .nslots = LL_NSLOTS, PROPS(ll_props), .default_prop = "component", .complete = ll_complete, .destroy = ll_destroy};

// ---- BoundComponent -------------------------------------------------------------------------------------------------------------------------
enum { BC_ITEM = ITEM_NSLOTS, BC_COMP, BC_SOURCE, BC_BIND, BC_NSLOTS };
typedef struct { Item it; QObj* item; Watch w; bool ready; } Bound;
static void bc_copy(Watch* w, QObj* o, int slot) {
	Bound* b = (Bound*) ((char*) w - offsetof(Bound, w));
	if (!b->item || !obj_alive(b->item) || !b->it.o.v[BC_BIND].b) return;
	JSValue v = val_to_js(slot_get(o, slot));
	obj_set(b->item, slot_info(o, slot)->cname, v);
}
static void bc_fit(void* ud, QObj* k, int argc, JSValueConst* argv) {
	Bound* b = ud;
	item_set_implicit(&b->it, k->v[IT_IW].d, k->v[IT_IH].d);
}
static void bc_make(Bound* b) {
	QObj* o = &b->it.o;
	if (!b->ready || !obj_alive(o)) return;
	watch_clear(&b->w);
	if (b->item) {
		if (obj_alive(b->item)) obj_delete_later(b->item);
		obj_unref(b->item);
		b->item = NULL;
	}
	QObj* c = slot_obj(o, BC_COMP);
	if (!c && str_len(o->v[BC_SOURCE].s)) c = component_from_url(str_c(o->v[BC_SOURCE].s), NULL, o);
	if (!c) return;
	JSValue init = JS_NewObject(js);
	for (int i = BC_NSLOTS; i < o->shape->slots.n; i++) js_set(init, slot_info(o, i)->cname, val_to_js(slot_get(o, i)));
	QObj* k = component_create(c, o, NULL, init);
	JS_FreeValue(js, init);
	if (!k || !obj_alive(k)) return;
	b->item = obj_ref(k);
	for (int i = BC_NSLOTS; i < o->shape->slots.n; i++)
		if (slot_find(k, slot_info(o, i)->cname) >= 0) watch_add(&b->w, o, i);
	Item* it = as_item(k);
	if (it) {
		item_set_parent(it, &b->it, -1);
		obj_connect(k, IT_IW, bc_fit, b);
		obj_connect(k, IT_IH, bc_fit, b);
		bc_fit(b, k, 0, NULL);
		if (b->it.wset || b->it.hset) item_set_size(it, item_w(&b->it), item_h(&b->it));
	}
	slot_store(o, BC_ITEM, v_obj(k));
	slot_notify(o, BC_ITEM);
	if (obj_alive(o)) emit_name(o, "loaded", 0, NULL);
}
static void bc_geom(Item* it, RectF old) {
	Bound* b = (Bound*) it;
	Item* k = b->item && obj_alive(b->item) ? as_item(b->item) : NULL;
	if (k && (it->wset || it->hset)) item_set_size(k, item_w(it), item_h(it));
}
static const ItemVt bc_vt = {.geom = bc_geom};
static void bc_init(QObj* o) {
	((Item*) o)->vt = &bc_vt;
	((Bound*) o)->w.fn = bc_copy;
}
static void bc_changed(QObj* o, int slot) { bc_make((Bound*) o); }
static void bc_complete(QObj* o) {
	((Bound*) o)->ready = true;
	bc_make((Bound*) o);
}
static void bc_destroy(QObj* o) {
	Bound* b = (Bound*) o;
	watch_clear(&b->w);
	if (b->item) obj_unref(b->item);
	b->item = NULL;
}
static const PropDef bc_props[] = {{BC_ITEM, "item", T_OBJ, PF_RO}, {BC_COMP, "sourceComponent", T_OBJ, PF_COMP, .changed = bc_changed}, {BC_SOURCE, "source", T_URL, .changed = bc_changed}, {BC_BIND, "bindValues", T_BOOL, .def = 1}};
static const SigDef bc_sigs[] = {{"loaded", NULL}};
static TypeDef t_bound = {.name = "BoundComponent", .module = "Quickshell", .super = &t_item, .size = sizeof(Bound), .nslots = BC_NSLOTS, PROPS(bc_props), SIGS(bc_sigs), .init = bc_init, .complete = bc_complete, .destroy = bc_destroy};

// ---- EasingCurve -----------------------------------------------------------------------------------------------------------------------------------
enum { EC_TYPE, EC_AMP, EC_OVER, EC_PERIOD, EC_BEZIER, EC_NSLOTS };
static double ec_at(QObj* o, double x) {
	float b[96];
	JSValueConst a = val_js(&o->v[EC_BEZIER]);
	int n = JS_IsArray(a) ? MIN(js_len(a), LEN(b)) : 0;
	for (int i = 0; i < n; i++) {
		JSValue e = js_at(a, i);
		b[i] = (float) js_num(e);
		JS_FreeValue(js, e);
	}
	return easing_apply(o->v[EC_TYPE].i, CLAMP(x, 0, 1), o->v[EC_AMP].d, o->v[EC_OVER].d, o->v[EC_PERIOD].d, b, n);
}
static JSValue ec_value(QObj* o, int argc, JSValueConst* argv) { return JS_NewFloat64(js, ec_at(o, js_num(ARG(0)))); }
static JSValue ec_mix(QObj* o, int argc, JSValueConst* argv) {
	double k = ec_at(o, js_num(ARG(0)));
	if (!JS_IsObject(ARG(1))) return JS_NewFloat64(js, js_num(ARG(1)) + (js_num(ARG(2)) - js_num(ARG(1))) * k);
	static const char* const f[] = {"x", "y", "width", "height"};
	bool rect = js_prop_num(ARG(1), "width", NAN) == js_prop_num(ARG(1), "width", NAN);
	JSValue r = JS_NewObjectProto(js, JS_GetPrototype(js, ARG(1)));
	for (int i = 0; i < (rect ? 4 : 2); i++) {
		double a = js_prop_num(ARG(1), f[i], 0), b = js_prop_num(ARG(2), f[i], 0);
		js_set(r, f[i], JS_NewFloat64(js, a + (b - a) * k));
	}
	return r;
}
static const PropDef ec_props[] = {{EC_TYPE, "curve.type", T_INT}, {EC_AMP, "curve.amplitude", T_REAL, .def = 1}, {EC_OVER, "curve.overshoot", T_REAL, .def = 1.70158}, {EC_PERIOD, "curve.period", T_REAL, .def = 0.3}, {EC_BEZIER, "curve.bezierCurve", T_VAR}};
static const MethodDef ec_methods[] = {{"valueAt", ec_value, 1}, {"interpolate", ec_mix, 3}};
static TypeDef t_easing = {.name = "EasingCurve", .module = "Quickshell", .size = sizeof(QObj), .nslots = EC_NSLOTS, PROPS(ec_props), METHODS(ec_methods)};

// ---- TransformWatcher ---------------------------------------------------------------------------------------------------------------------------------
enum { TW_A, TW_B, TW_COMMON, TW_TRANSFORM, TW_NSLOTS };
typedef struct { QObj o; Watch w; } Transf;
static void tw_link(Transf* t) {
	QObj* o = &t->o;
	watch_clear(&t->w);
	Item *a = as_item(slot_obj(o, TW_A)), *b = as_item(slot_obj(o, TW_B)), *stop = as_item(slot_obj(o, TW_COMMON));
	if (!a || !b) return;
	for (Item* p = a; p && !stop; p = p->par) // nearest common ancestor
		for (Item* q = b; q; q = q->par)
			if (p == q) {
				stop = p;
				break;
			}
	static const int slots[] = {IT_X, IT_Y, IT_W, IT_H, IT_SCALE, IT_ROTATION, IT_ORIGIN, IT_PARENT};
	for (int k = 0; k < 2; k++)
		for (Item* p = k ? b : a; p && p != stop; p = p->par)
			for (int i = 0; i < LEN(slots); i++) watch_add(&t->w, &p->o, slots[i]);
}
static void tw_moved(Watch* w, QObj* i, int slot) {
	Transf* t = (Transf*) ((char*) w - offsetof(Transf, w));
	if (slot == IT_PARENT) tw_link(t);
	t->o.v[TW_TRANSFORM].d++;
	slot_notify(&t->o, TW_TRANSFORM);
}
static void tw_changed(QObj* o, int slot) {
	tw_link((Transf*) o);
	o->v[TW_TRANSFORM].d++;
	slot_notify(o, TW_TRANSFORM);
}
static void tw_init(QObj* o) { ((Transf*) o)->w.fn = tw_moved; }
static void tw_destroy(QObj* o) { watch_clear(&((Transf*) o)->w); }
static const PropDef tw_props[] = {{TW_A, "a", T_OBJ, .changed = tw_changed}, {TW_B, "b", T_OBJ, .changed = tw_changed}, {TW_COMMON, "commonParent", T_OBJ, .changed = tw_changed}, {TW_TRANSFORM, "transform", T_REAL, PF_RO}};
static TypeDef t_transf = {.name = "TransformWatcher", .module = "Quickshell", .size = sizeof(Transf), .nslots = TW_NSLOTS, PROPS(tw_props), .init = tw_init, .destroy = tw_destroy};

// ---- ColorQuantizer --------------------------------------------------------------------------------------------------------------------------------------
enum { CQ_COLORS, CQ_SOURCE, CQ_DEPTH, CQ_RECT, CQ_RESCALE, CQ_NSLOTS };
typedef struct { QObj o; ImgReq* req; bool ready; } Quant;
static int cq_shift;
static int cq_cmp(const void* a, const void* b) { return (int) (*(const uint32_t*) a >> cq_shift & 255) - (int) (*(const uint32_t*) b >> cq_shift & 255); }
static void cq_split(uint32_t* px, size_t n, double left, JSValueConst out) { // median cut
	if (!n) return;
	if (left <= 0) {
		double r = 0, g = 0, b = 0;
		for (size_t i = 0; i < n; i++) r += px[i] >> 16 & 255, g += px[i] >> 8 & 255, b += px[i] & 255;
		js_push(out, js_make_color(0xff000000 | (uint32_t) lround(r / (double) n) << 16 | (uint32_t) lround(g / (double) n) << 8 | (uint32_t) lround(b / (double) n)));
		return;
	}
	int lo[3] = {255, 255, 255}, hi[3] = {0}, best = 0;
	for (size_t i = 0; i < n; i++)
		for (int c = 0; c < 3; c++) {
			int v = (int) (px[i] >> (16 - 8 * c) & 255);
			lo[c] = MIN(lo[c], v), hi[c] = MAX(hi[c], v);
		}
	for (int c = 1; c < 3; c++)
		if (hi[c] - lo[c] > hi[best] - lo[best]) best = c;
	cq_shift = 16 - 8 * best;
	qsort(px, n, sizeof *px, cq_cmp);
	cq_split(px, n / 2, left - 1, out);
	cq_split(px + n / 2, n - n / 2, left - 1, out);
}
static void cq_loaded(void* ud, Tex* t, int iw, int ih, const char* error) {
	Quant* q = ud;
	QObj* o = &q->o;
	q->req = NULL;
	if (!t || t->fmt != TEX_ARGB) {
		warn("ColorQuantizer: Failed to load image from %s", str_c(o->v[CQ_SOURCE].s));
		return;
	}
	Tex* cut = NULL; // imageRect, then rescaleSize
	JSValueConst r = val_js(&o->v[CQ_RECT]);
	int x = 0, y = 0, w = t->w, h = t->h;
	if (JS_IsObject(r)) {
		x = CLAMP((int) js_prop_num(r, "x", 0), 0, t->w), y = CLAMP((int) js_prop_num(r, "y", 0), 0, t->h);
		int ww = (int) js_prop_num(r, "width", 0), hh = (int) js_prop_num(r, "height", 0);
		if (ww > 0 && hh > 0) w = MIN(ww, t->w - x), h = MIN(hh, t->h - y);
	}
	double size = o->v[CQ_RESCALE].d;
	if ((x || y || w != t->w || h != t->h) && w > 0 && h > 0 && (cut = tex_new(w, h, TEX_ARGB)))
		for (int i = 0; i < h; i++) memcpy(cut->px + (size_t) i * (size_t) cut->stride, t->px + (size_t) (y + i) * (size_t) t->stride + (size_t) x * 4, (size_t) w * 4);
	Tex* s = cut ? cut : tex_ref(t);
	if (size > 0 && (s->w > size || s->h > size)) {
		double k = MIN(size / s->w, size / s->h);
		Tex* small = tex_scaled(s, MAX(1, (int) lround(s->w * k)), MAX(1, (int) lround(s->h * k)));
		if (small) tex_unref(s), s = small;
	}
	uint32_t* px = xmalloc((size_t) s->w * (size_t) s->h * 4 + 4);
	size_t n = 0;
	for (int j = 0; j < s->h; j++)
		for (int i = 0; i < s->w; i++) {
			uint32_t c = ((uint32_t*) (void*) (s->px + (size_t) j * (size_t) s->stride))[i], a = c >> 24;
			if (!a) continue;
			if (a < 255) c = 0xff000000 | MIN((c >> 16 & 255) * 255 / a, 255) << 16 | MIN((c >> 8 & 255) * 255 / a, 255) << 8 | MIN((c & 255) * 255 / a, 255);
			px[n++] = c;
		}
	JSValue out = js_array();
	cq_split(px, n, MIN(o->v[CQ_DEPTH].d, 12), out);
	free(px);
	tex_unref(s);
	set_js(o, CQ_COLORS, out);
}
static void cq_start(void* ud) {
	Quant* q = ud;
	QObj* o = &q->o;
	if (q->req) img_cancel(q->req), q->req = NULL;
	if (str_len(o->v[CQ_SOURCE].s)) q->req = img_load(str_c(o->v[CQ_SOURCE].s), 0, 0, true, false, cq_loaded, q);
}
static void cq_changed(QObj* o, int slot) {
	if (!((Quant*) o)->ready) return;
	loop_defer_cancel(cq_start, o);
	loop_defer(cq_start, o);
}
static void cq_complete(QObj* o) {
	((Quant*) o)->ready = true;
	cq_changed(o, 0);
}
static void cq_destroy(QObj* o) {
	loop_defer_cancel(cq_start, o);
	if (((Quant*) o)->req) img_cancel(((Quant*) o)->req);
}
static void cq_init(QObj* o) { slot_store(o, CQ_COLORS, v_js(js_array())); }
static const PropDef cq_props[] = {{CQ_COLORS, "colors", T_VAR, PF_RO}, {CQ_SOURCE, "source", T_URL, .changed = cq_changed}, {CQ_DEPTH, "depth", T_REAL, .changed = cq_changed}, {CQ_RECT, "imageRect", T_VAR, .changed = cq_changed}, {CQ_RESCALE, "rescaleSize", T_REAL, .changed = cq_changed}};
static TypeDef t_quant = {.name = "ColorQuantizer", .module = "Quickshell", .size = sizeof(Quant), .nslots = CQ_NSLOTS, PROPS(cq_props), .init = cq_init, .complete = cq_complete, .destroy = cq_destroy};

// ---- `//@ if` conditions ---------------------------------------------------------------------------------------------------------------------------------------
static JSValue pp_call(JSContext* c, JSValueConst self, int argc, JSValueConst* argv, int magic) {
	JSValueConst u = JS_UNDEFINED, a[3] = {argc > 0 ? argv[0] : u, argc > 1 ? argv[1] : u, argc > 2 ? argv[2] : u};
	if (magic == 0) return m_hasversion(NULL, argc, a);
	if (magic == 1) return m_hasqt(NULL, argc, a);
	JSValue v = m_env(NULL, 1, a);
	if (magic == 2) return JS_IsNull(v) ? js_str("") : v;
	bool set = !JS_IsNull(v);
	JS_FreeValue(js, v);
	return JS_NewBool(js, set);
}
static bool preproc(const char* code, char** error) {
	static const char* const names[] = {"hasVersion", "hasQtVersion", "env", "isEnvSet"};
	char* src = xasprintf("(function($e){with($e){return !!(%s\n)}})", code);
	JSValue f = JS_Eval(js, src, strlen(src), "<if>", JS_EVAL_TYPE_GLOBAL), r = JS_EXCEPTION;
	free(src);
	if (!JS_IsException(f)) {
		JSValue e = JS_NewObject(js);
		for (int i = 0; i < LEN(names); i++) js_set(e, names[i], JS_NewCFunctionMagic(js, pp_call, names[i], 2, JS_CFUNC_generic_magic, i));
		JSValueConst a = e;
		r = JS_Call(js, f, JS_UNDEFINED, 1, &a);
		JS_FreeValue(js, e);
		JS_FreeValue(js, f);
	}
	if (JS_IsException(r)) {
		JSValue x = JS_GetException(js);
		*error = js_cstr(x);
		JS_FreeValue(js, x);
		return false;
	}
	bool yes = JS_ToBool(js, r) > 0;
	JS_FreeValue(js, r);
	return yes;
}

void reg_qs_core(void) {
	hook_preproc = preproc;
	TypeDef* t[] = {&t_quickshell, &t_reloadable, &t_scope, &t_single, &t_shellroot, &t_persist, &t_clock, &t_elapsed, &t_retainable, &t_retlock, &t_scriptmodel, &t_lazy, &t_bound, &t_easing, &t_transf, &t_quant};
	for (int i = 0; i < LEN(t); i++) type_register(t[i]);
	enum_register("Quickshell", "ObjectComparison", compare_enums, LEN(compare_enums));
	reg_desktop();
}
