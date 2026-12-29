// qtcore: Timer, Connections, Binding, LoggingCategory.
#include "engine_int.h"
#include "loop.h"
#include "modules.h"

// ---- Timer ------------------------------------------------------------------
enum { TM_INTERVAL, TM_RUNNING, TM_REPEAT, TM_ONSTART, TM_NSLOTS };
typedef struct { QObj o; Tmr t; } Timer;
static int sig_triggered;
static void timer_fire(void* ud) {
	QObj* o = ud;
	if (!o->v[TM_REPEAT].b) set_bool(o, TM_RUNNING, false);
	if (obj_alive(o)) emit0(o, sig_triggered);
}
static void timer_sync(QObj* o, int slot) {
	Timer* t = (Timer*) o;
	if (!(o->fl & OF_COMPLETE)) return;
	if (!o->v[TM_RUNNING].b) {
		timer_stop(&t->t);
		return;
	}
	if (slot == TM_ONSTART) return;
	double ms = MAX(o->v[TM_INTERVAL].i, 0);
	timer_start(&t->t, ms, o->v[TM_REPEAT].b ? MAX(ms, 1) : 0, timer_fire, o);
	if (slot == TM_RUNNING && o->v[TM_ONSTART].b) emit0(o, sig_triggered);
}
static void timer_complete(QObj* o) {
	sig_triggered = sig_find(o, "triggered");
	timer_sync(o, TM_RUNNING);
}
static void timer_destroy(QObj* o) { timer_stop(&((Timer*) o)->t); }
static JSValue tm_start(QObj* o, int argc, JSValueConst* argv) { return set_bool(o, TM_RUNNING, true), JS_UNDEFINED; }
static JSValue tm_stop(QObj* o, int argc, JSValueConst* argv) { return set_bool(o, TM_RUNNING, false), JS_UNDEFINED; }
static JSValue tm_restart(QObj* o, int argc, JSValueConst* argv) {
	set_bool(o, TM_RUNNING, false);
	if (obj_alive(o)) set_bool(o, TM_RUNNING, true);
	return JS_UNDEFINED;
}
static const PropDef timer_props[] = {{TM_INTERVAL, "interval", T_INT, .def = 1000, .changed = timer_sync}, {TM_RUNNING, "running", T_BOOL, .changed = timer_sync},
    {TM_REPEAT, "repeat", T_BOOL, .changed = timer_sync}, {TM_ONSTART, "triggeredOnStart", T_BOOL}};
static const SigDef timer_sigs[] = {{"triggered", NULL}};
static const MethodDef timer_methods[] = {{"start", tm_start, 0}, {"stop", tm_stop, 0}, {"restart", tm_restart, 0}};
static TypeDef t_timer = {.name = "Timer", .module = "QtQml", .size = sizeof(Timer), .nslots = TM_NSLOTS, PROPS(timer_props), SIGS(timer_sigs), METHODS(timer_methods),
    .complete = timer_complete, .destroy = timer_destroy};

// ---- Connections --------------------------------------------------------------
enum { CN_TARGET, CN_ENABLED, CN_IGNORE, CN_NSLOTS };
typedef struct { QObj o; QObj* cur; bool explicit; Vec(struct { char* name; JSValue fn; bool lit; Ctx* ctx; }) old; } Connections;
void connections_add(QObj* o, const char* name, JSValueConst fn, bool lit, Ctx* ctx) {
	Connections* c = (Connections*) o;
	typeof(*c->old.d) e = {xstrdup(name), JS_DupValue(js, fn), lit, ctx_ref(ctx)};
	vec_push(&c->old, e);
}
static void conn_drop(Connections* c) {
	if (c->cur) obj_disconnect_js(c->cur, -1, JS_UNDEFINED, &c->o);
	obj_unref(c->cur);
	c->cur = NULL;
}
static void conn_sync(QObj* o, int slot) {
	Connections* c = (Connections*) o;
	if (slot == CN_TARGET) c->explicit = true;
	if (!(o->fl & OF_COMPLETE)) return;
	conn_drop(c);
	QObj* t = slot_obj(o, CN_TARGET);
	if (!t || !o->v[CN_ENABLED].b) return;
	c->cur = obj_ref(t);
	for (const Shape* s = o->shape; s && s->doc; s = s->super)
		for (int i = 0; i < s->m.n; i++) {
			const Mem* m = &s->m.d[i];
			const char* n = atom_str(m->name);
			if (m->k != K_FUNC || !starts_with(n, "on")) continue;
			int key = handler_key(t->shape, n);
			if (key >= 0) hand_new(t, key, H_JS, mem_read(o, m), JS_UNDEFINED, o);
			else if (!o->v[CN_IGNORE].b) warn("%s:%d: no signal of %s matches \"%s\"", s->doc->path, m->decl->line, t->type->name, n);
		}
	for (int i = 0; i < c->old.n; i++) {
		int key = handler_key(t->shape, c->old.d[i].name);
		if (key >= 0) hand_new(t, key, c->old.d[i].lit ? H_FUNCLIT : H_EXPR, JS_DupValue(js, c->old.d[i].fn), obj_scope(o, c->old.d[i].ctx), o);
		else if (!o->v[CN_IGNORE].b) warn("Connections: no signal of %s matches \"%s\"", t->type->name, c->old.d[i].name);
	}
}
static void conn_complete(QObj* o) {
	Connections* c = (Connections*) o;
	if (!c->explicit && !slot_has_binding(o, CN_TARGET) && o->parent) set_obj(o, CN_TARGET, o->parent);
	else conn_sync(o, -1);
}
static void conn_destroy(QObj* o) {
	Connections* c = (Connections*) o;
	conn_drop(c);
	for (int i = 0; i < c->old.n; i++) {
		free(c->old.d[i].name);
		JS_FreeValue(js, c->old.d[i].fn);
		ctx_unref(c->old.d[i].ctx);
	}
	vec_free(&c->old);
}
static const PropDef conn_props[] = {{CN_TARGET, "target", T_OBJ, .changed = conn_sync}, {CN_ENABLED, "enabled", T_BOOL, .def = 1, .changed = conn_sync},
    {CN_IGNORE, "ignoreUnknownSignals", T_BOOL}};
TypeDef t_connections = {.name = "Connections", .module = "QtQml", .size = sizeof(Connections), .nslots = CN_NSLOTS, PROPS(conn_props), .complete = conn_complete, .destroy = conn_destroy};

// ---- Binding --------------------------------------------------------------------
enum { BD_TARGET, BD_PROPERTY, BD_VALUE, BD_WHEN, BD_DELAYED, BD_RESTORE, BD_NSLOTS };
typedef struct { QObj o; QObj* tgt; int slot; Binding* saved; Val old; bool active, queued; } BindingEl;
static void bd_release(BindingEl* b) {
	if (!b->active) return;
	b->active = false;
	int mode = b->o.v[BD_RESTORE].i;
	Binding* s = b->saved;
	b->saved = NULL;
	if (obj_alive(b->tgt)) {
		if (s && mode & 1) bind_put(b->tgt, s), s = NULL;
		else if (mode & 2) set_slot(b->tgt, b->slot, val_dup(b->old), SET_QML);
	}
	if (s) bind_drop(s);
	val_free(&b->old);
	obj_unref(b->tgt);
	b->tgt = NULL;
}
static void bd_apply(void* ud) {
	BindingEl* b = ud;
	QObj* o = &b->o;
	b->queued = false;
	QObj* t = slot_obj(o, BD_TARGET);
	int slot = -1;
	if (t) {
		Target g = {.o = t};
		if (target_path(&g, str_c(o->v[BD_PROPERTY].s)) && target_settle(&g) && g.m && g.m->k == K_PROP) t = g.o, slot = g.m->idx;
		else if (str_len(o->v[BD_PROPERTY].s)) warn("Binding: %s has no property \"%s\"", t->type->name, str_c(o->v[BD_PROPERTY].s));
	}
	if (slot < 0 || !o->v[BD_WHEN].b || (b->active && (b->tgt != t || b->slot != slot))) bd_release(b);
	if (slot < 0 || !o->v[BD_WHEN].b) return;
	if (!b->active) {
		b->active = true;
		b->tgt = obj_ref(t);
		b->slot = slot;
		b->saved = bind_take(t, slot);
		b->old = val_dup(t->v[slot]);
	}
	JSValueConst v = val_js(&o->v[BD_VALUE]);
	Val x;
	if (JS_IsUndefined(v)) return;
	if (val_from_js(v, slot_type(t, slot), NULL, &x)) set_slot(t, slot, x, SET_QML);
	else warn("Binding: cannot assign the value to \"%s\"", str_c(o->v[BD_PROPERTY].s));
}
static void bd_changed(QObj* o, int slot) {
	BindingEl* b = (BindingEl*) o;
	if (!(o->fl & OF_COMPLETE)) return;
	if (!o->v[BD_DELAYED].b) bd_apply(b);
	else if (!b->queued) {
		b->queued = true;
		loop_defer(bd_apply, b);
	}
}
static void bd_complete(QObj* o) { bd_apply(o); }
static void bd_destroy(QObj* o) {
	loop_defer_cancel(bd_apply, o);
	bd_release((BindingEl*) o);
}
static void bd_set_target(QObj* o, QObj* t, int slot) {
	set_obj(o, BD_TARGET, t);
	set_str(o, BD_PROPERTY, slot_info(t, slot)->cname);
}
static const PropDef bd_props[] = {{BD_TARGET, "target", T_OBJ, .changed = bd_changed}, {BD_PROPERTY, "property", T_STR, .changed = bd_changed}, {BD_VALUE, "value", T_VAR, .changed = bd_changed},
    {BD_WHEN, "when", T_BOOL, .def = 1, .changed = bd_changed}, {BD_DELAYED, "delayed", T_BOOL}, {BD_RESTORE, "restoreMode", T_INT, .def = 3}};
static const EnumDef bd_enums[] = {{"RestoreNone", 0}, {"RestoreBinding", 1}, {"RestoreValue", 2}, {"RestoreBindingOrValue", 3}};
static TypeDef t_binding = {.name = "Binding", .module = "QtQml", .size = sizeof(BindingEl), .nslots = BD_NSLOTS, PROPS(bd_props), ENUMS(bd_enums), .complete = bd_complete, .destroy = bd_destroy,
    .set_target = bd_set_target};

// ---- Synchronizer ---------------------------------------------------------------
// Keeps two or more properties the same: the one it stands `on`, source, target and every alias declared in it.
enum { SY_SRCOBJ, SY_SRCPROP, SY_TGTOBJ, SY_TGTPROP, SY_NSLOTS };
typedef struct Synchronizer Synchronizer;
typedef struct { QObj* o; int slot; Synchronizer* y; } SyncEnd;
struct Synchronizer { QObj o; SyncEnd on, src, tgt, src_alias, *heard; int nheard; Vec(SyncEnd) alias; bool busy; }; // heard: those connected
static int sig_bounced, sig_ignored;
static void sy_changed(void* ud, QObj* from, int argc, JSValueConst* argv);
static bool sy_find(QObj* t, const char* name, SyncEnd* e) {
	Target g = {.o = t};
	if (!t || !*name || strchr(name, '.') || !target_path(&g, name) || !target_settle(&g) || !g.m || g.m->k != K_PROP) return false;
	*e = (SyncEnd) {g.o, g.m->idx, NULL};
	return true;
}
static void sy_put(SyncEnd* at, SyncEnd e) { // takes the place of what was there
	if (e.o) obj_ref(e.o);
	obj_unref(at->o);
	*at = e;
}
static void sy_unlink(Synchronizer* y) {
	SyncEnd* e = y->heard;
	int n = y->nheard;
	y->heard = NULL;
	y->nheard = 0;
	for (int i = 0; i < n; i++) {
		obj_disconnect(e[i].o, e[i].slot, sy_changed, &e[i]);
		obj_unref(e[i].o);
	}
	free(e);
}
static void sy_link(Synchronizer* y) {
	SyncEnd fix[] = {y->on, y->src, y->tgt, y->src_alias};
	y->heard = xcalloc((size_t) (LEN(fix) + y->alias.n), sizeof *y->heard);
	for (int i = 0; i < LEN(fix) + y->alias.n; i++) {
		SyncEnd e = i < LEN(fix) ? fix[i] : y->alias.d[i - LEN(fix)];
		bool skip = !obj_alive(e.o);
		for (int j = 0; j < y->nheard; j++) skip |= y->heard[j].o == e.o && y->heard[j].slot == e.slot;
		if (skip) continue;
		SyncEnd* h = &y->heard[y->nheard++];
		*h = (SyncEnd) {obj_ref(e.o), e.slot, y};
		obj_connect(e.o, e.slot, sy_changed, h);
	}
}
static void sy_spread(Synchronizer* y, SyncEnd from) {
	QObj* o = &y->o;
	int n = y->nheard;
	SyncEnd* e = xmalloc(sizeof *e * (size_t) (n + 1)); // scripts may change y->heard meanwhile
	if (n) memcpy(e, y->heard, sizeof *e * (size_t) n);
	Val now = val_dup(*slot_get(from.o, from.slot));
	JSValue v = val_to_js(&now);
	val_free(&now);
	obj_ref(o);
	for (int i = 0; i < n; i++) obj_ref(e[i].o);
	y->busy = true;
	for (int i = 0; i < n && obj_alive(o); i++) {
		if (!obj_alive(e[i].o) || (e[i].o == from.o && e[i].slot == from.slot)) continue;
		const SlotInfo* si = slot_info(e[i].o, e[i].slot);
		Val x, old = val_dup(*slot_get(e[i].o, e[i].slot));
		if (!val_from_js(v, si->t, NULL, &x)) {
			if (si->t != T_INT && si->t != T_REAL) {
				val_free(&old);
				continue;
			}
			x = si->t == T_INT ? v_int(0) : v_real(0); // as Qt converts what is no number
		}
		Val want = val_dup(x);
		set_slot(e[i].o, e[i].slot, x, 0); // its binding, if any, stays
		if (obj_alive(e[i].o) && obj_alive(o) && !(want.t == T_VAR && JS_IsObject(val_js(&want)))) {
			const Val* got = slot_get(e[i].o, e[i].slot);
			if (!val_eq(got, &want)) {
				JSValue a[] = {obj_js(e[i].o), js_str(si->cname)};
				emit(o, val_eq(got, &old) ? sig_ignored : sig_bounced, 2, (JSValueConst*) a);
				JS_FreeValue(js, a[0]);
				JS_FreeValue(js, a[1]);
			}
		}
		val_free(&want);
		val_free(&old);
	}
	if (obj_alive(o)) y->busy = false;
	for (int i = 0; i < n; i++) obj_unref(e[i].o);
	obj_unref(o);
	free(e);
	JS_FreeValue(js, v);
}
static void sy_props(QObj* o, int slot) {
	Synchronizer* y = (Synchronizer*) o;
	if (!(o->fl & OF_COMPLETE)) return;
	sy_unlink(y);
	for (int i = 0; i < 2; i++) {
		SyncEnd e = {0}, *at = i ? &y->tgt : &y->src;
		QObj* t = slot_obj(o, i ? SY_TGTOBJ : SY_SRCOBJ);
		const char* name = str_c(o->v[i ? SY_TGTPROP : SY_SRCPROP].s);
		if (!t || sy_find(t, name, &e)) sy_put(at, e); // an unknown name changes nothing, as in Qt
		else if (slot < 0 && *name) warn("Synchronizer: %s has no property \"%s\"", t->type->name, name);
	}
	sy_link(y);
}
static void sy_complete(QObj* o) {
	Synchronizer* y = (Synchronizer*) o;
	sig_bounced = sig_find(o, "valueBounced");
	sig_ignored = sig_find(o, "valueIgnored");
	for (int i = SY_NSLOTS; i < o->shape->slots.n; i++) {
		const SlotInfo* si = slot_info(o, i);
		SyncEnd e = {0};
		if ((int) si->t != T_ALIAS || !sy_find(o, si->cname, &e)) continue;
		obj_ref(e.o);
		if (!strcmp(si->cname, "source")) y->src_alias = e;
		else vec_push(&y->alias, e);
	}
	sy_props(o, -1);
	// Who is right at the start: the alias called source, then sourceObject, then the property it stands on.
	SyncEnd first = y->src_alias.o ? y->src_alias : y->src.o ? y->src : y->on;
	if (first.o && obj_alive(first.o)) sy_spread(y, first);
}
static void sy_changed(void* ud, QObj* from, int argc, JSValueConst* argv) {
	SyncEnd e = *(SyncEnd*) ud;
	if (!e.y->busy && obj_alive(&e.y->o)) sy_spread(e.y, e);
}
static void sy_destroy(QObj* o) {
	Synchronizer* y = (Synchronizer*) o;
	sy_unlink(y);
	SyncEnd* all[] = {&y->on, &y->src, &y->tgt, &y->src_alias};
	for (int i = 0; i < LEN(all); i++) sy_put(all[i], (SyncEnd) {0});
	for (int i = 0; i < y->alias.n; i++) obj_unref(y->alias.d[i].o);
	vec_free(&y->alias);
}
static void sy_on(QObj* o, QObj* t, int slot) { sy_put(&((Synchronizer*) o)->on, (SyncEnd) {t, slot, NULL}); }
static const PropDef sy_defs[] = {{SY_SRCOBJ, "sourceObject", T_OBJ, .changed = sy_props}, {SY_SRCPROP, "sourceProperty", T_STR, .changed = sy_props},
    {SY_TGTOBJ, "targetObject", T_OBJ, .changed = sy_props}, {SY_TGTPROP, "targetProperty", T_STR, .changed = sy_props}};
static const SigDef sy_sigs[] = {{"valueBounced", "object,property"}, {"valueIgnored", "object,property"}};
static TypeDef t_synchronizer = {.name = "Synchronizer", .module = "Qt.labs.synchronizer", .size = sizeof(Synchronizer), .nslots = SY_NSLOTS, PROPS(sy_defs), SIGS(sy_sigs),
    .complete = sy_complete, .destroy = sy_destroy, .set_target = sy_on};

// ---- LoggingCategory --------------------------------------------------------------
static const PropDef lc_props[] = {{0, "name", T_STR}, {1, "defaultLogLevel", T_INT}};
static const EnumDef lc_enums[] = {{"Debug", 0}, {"Info", 4}, {"Warning", 1}, {"Critical", 2}, {"Fatal", 3}};
static TypeDef t_logcat = {.name = "LoggingCategory", .module = "QtQml", .size = sizeof(QObj), .nslots = 2, PROPS(lc_props), ENUMS(lc_enums)};

void reg_qtcore(void) {
	TypeDef* t[] = {&t_timer, &t_connections, &t_binding, &t_synchronizer, &t_logcat};
	for (int i = 0; i < LEN(t); i++) type_register(t[i]);
	extern void reg_net(void) __attribute__((weak)); // absent from most test programs
	if (reg_net) reg_net();
}
