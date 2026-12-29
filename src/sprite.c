// sprite: Sprite, AnimatedSprite, SpriteSequence. One picture holds the frames side by side; they go on in the next row from x = 0.
#include "image.h"
#include "loop.h"
#include "modules.h"
#include "scene.h"
#include <math.h>

typedef struct { Tex* t; int w, h; ImgReq* req; char* url; void (*ready)(void* ud); void* ud; } Sheet; // w, h: size of the picture

static void sheet_got(void* ud, Tex* t, int w, int h, const char* error) {
	Sheet* s = ud;
	s->req = NULL;
	if (t) s->t = tex_ref(t), s->w = w, s->h = h;
	else if (error) warn("Sprite: Cannot open: %s: %s", s->url, error);
	s->ready(s->ud);
}
static void sheet_drop(Sheet* s) {
	if (s->req) img_cancel(s->req);
	tex_unref(s->t);
	free(s->url);
	s->req = NULL, s->t = NULL, s->url = NULL;
}
static void sheet_load(Sheet* s, const char* url, void (*ready)(void* ud), void* ud) {
	sheet_drop(s);
	s->ready = ready, s->ud = ud, s->url = xstrdup(url);
	ImgReq* r = *url ? img_load(url, 0, 0, true, true, sheet_got, s) : NULL;
	if (r) s->req = r; // otherwise it is there already
}

// ---- What Sprite and AnimatedSprite have in common ---------------------------------------
enum { SF_SOURCE, SF_REVERSE, SF_SYNC, SF_COUNT, SF_H, SF_W, SF_X, SF_Y, SF_RATE, SF_DUR, SF_N };
#define FRAMES(base, src, chg) {(base) + SF_SOURCE, "source", T_URL, .changed = src}, {(base) + SF_REVERSE, "reverse", T_BOOL, .changed = chg}, {(base) + SF_SYNC, "frameSync", T_BOOL, .changed = chg}, \
	{(base) + SF_COUNT, "frameCount", T_INT, .def = 1, .changed = chg}, {(base) + SF_H, "frameHeight", T_INT, PF_RESET, .set = size_set}, {(base) + SF_W, "frameWidth", T_INT, PF_RESET, .set = size_set}, \
	{(base) + SF_X, "frameX", T_INT, .changed = chg}, {(base) + SF_Y, "frameY", T_INT, .changed = chg}, {(base) + SF_RATE, "frameRate", T_REAL, PF_RESET, .def = -2, .set = rate_set}, \
	{(base) + SF_DUR, "frameDuration", T_INT, PF_RESET, .def = -2, .set = rate_set}
static void frames_changed(QObj* o);
static bool size_set(QObj* o, int slot, const Val* v) {
	int n = v ? v->i : 0;
	if (o->v[slot].i == n) return true;
	slot_store(o, slot, v_int(n));
	frames_changed(o);
	if (obj_alive(o)) slot_notify(o, slot);
	return true;
}
static bool rate_set(QObj* o, int slot, const Val* v) {
	Val n = v ? *v : slot_type(o, slot) == T_REAL ? v_real(-1) : v_int(-1);
	if (slot_type(o, slot) == T_REAL ? o->v[slot].d == n.d : o->v[slot].i == n.i) return true;
	slot_store(o, slot, n);
	frames_changed(o);
	if (obj_alive(o)) slot_notify(o, slot);
	return true;
}
static double frame_ms(const Val* f, double vary) { // 0: one frame of the screen each
	if (f[SF_SYNC].b) return 0;
	if (f[SF_RATE].d > 0) return MAX(1000 / f[SF_RATE].d + vary, 1);
	if (f[SF_DUR].i > 0) return MAX(f[SF_DUR].i + vary, 1);
	return 1000.0 / MAX(f[SF_COUNT].i, 1);
}
static bool frame_rect(const Sheet* s, const Val* f, int i, RectF* r) {
	int n = MAX(f[SF_COUNT].i, 1), fw = f[SF_W].i > 0 ? f[SF_W].i : s->w / n, fh = f[SF_H].i > 0 ? f[SF_H].i : s->h;
	if (!s->t || fw <= 0 || fh <= 0 || s->w <= 0 || s->h <= 0) return false;
	i = CLAMP(i, 0, n - 1);
	if (f[SF_REVERSE].b) i = n - 1 - i;
	int64_t x = f[SF_X].i, y = f[SF_Y].i, first = MAX((s->w - x) / fw, 0), row = MAX(s->w / fw, 1);
	if (i < first) x += (int64_t) i * fw;
	else x = (i - first) % row * fw, y += ((i - first) / row + 1) * (int64_t) fh;
	if (x < 0 || y < 0 || x + fw > s->w || y + fh > s->h) return false;
	double kx = (double) s->t->w / s->w, ky = (double) s->t->h / s->h;
	*r = (RectF) {(float) ((double) x * kx), (float) ((double) y * ky), (float) (fw * kx), (float) (fh * ky)};
	return true;
}
static void frame_draw(Item* it, Paint* p, const Sheet* s, const Val* f, int i, double alpha) {
	RectF r;
	if (alpha > 0 && frame_rect(s, f, i, &r)) dl_image(p->l, s->t, r, (RectF) {0, 0, (float) item_w(it), (float) item_h(it)}, (float) alpha * p->alpha, it->o.v[IT_SMOOTH].b ? FILTER_LINEAR : FILTER_NEAREST);
}

// ---- AnimatedSprite ------------------------------------------------------------------------
enum { AS_RUNNING = ITEM_NSLOTS, AS_INTERP, AS_LOOPS, AS_PAUSED, AS_FRAME, AS_FINISH, AS_F, AS_NSLOTS = AS_F + SF_N };
typedef struct { Item it; Sheet s; AnimTick tick; Tmr tmr; double t0, gone; int loop; double mix; bool ready; } Anim; // t0: start of this loop; gone: time already spent in it when paused
static TypeDef t_animsprite;
static void as_arm(Anim* a);
static void as_step(void* ud, double now) {
	Anim* a = ud;
	QObj* o = &a->it.o;
	const Val* f = o->v + AS_F;
	int n = MAX(f[SF_COUNT].i, 1), cur = o->v[AS_FRAME].i, loops = o->v[AS_LOOPS].i, at;
	double ms = frame_ms(f, 0);
	if (ms > 0) {
		double t = MAX(now - a->t0, 0), whole = ms * n;
		if (t >= whole) {
			double turns = floor(t / whole);
			a->loop = turns > 1e6 ? 1000000 : MIN(a->loop + (int) turns, 1000000);
			a->t0 += turns * whole, t -= turns * whole;
		}
		at = MIN((int) (t / ms), n - 1);
		a->mix = t / ms - at;
		if (loops > 0 && a->loop == loops - 1 && at == n - 1) a->mix = 0;
	} else {
		at = cur + 1, a->mix = 0;
		if (at >= n) at = 0, a->loop++;
	}
	obj_ref(o);
	item_update(&a->it);
	if (loops > 0 && a->loop >= loops) {
		a->mix = 0;
		at = o->v[AS_FINISH].i ? n - 1 : 0;
		slot_store(o, AS_FRAME, v_int(at));
		set_bool(o, AS_RUNNING, false);
		if (obj_alive(o)) emit_name(o, "finished", 0, NULL);
		if (obj_alive(o) && at != cur) slot_notify(o, AS_FRAME);
	} else {
		if (at != cur) set_int(o, AS_FRAME, at);
		if (obj_alive(o)) as_arm(a);
	}
	obj_unref(o);
}
static void as_timer(void* ud) { as_step(ud, now_ms()); }
static bool as_moves(Anim* a) {
	const Val* v = a->it.o.v;
	return a->ready && a->s.t && v[AS_RUNNING].b && !v[AS_PAUSED].b && item_visible(&a->it);
}
static void as_arm(Anim* a) { // blended frames change all the time, others at their end
	double ms = frame_ms(a->it.o.v + AS_F, 0);
	bool on = as_moves(a), smooth = !ms || (a->it.o.v[AS_INTERP].b && a->it.o.v[AS_F + SF_COUNT].i > 1);
	if (on && smooth) {
		if (!a->tick.on) anim_tick_start(&a->tick);
	} else anim_tick_stop(&a->tick);
	timer_stop(&a->tmr);
	if (on && !smooth) timer_start(&a->tmr, MAX(a->t0 + (a->it.o.v[AS_FRAME].i + 1) * ms - now_ms(), 1), 0, as_timer, a);
}
static void as_ready(void* ud) {
	Anim* a = ud;
	a->t0 = now_ms() - a->it.o.v[AS_FRAME].i * frame_ms(a->it.o.v + AS_F, 0); // the clock starts with the picture
	item_update(&a->it);
	as_arm(a);
}
static void as_source(QObj* o, int slot) {
	Anim* a = (Anim*) o;
	if (a->ready) sheet_load(&a->s, str_c(o->v[AS_F + SF_SOURCE].s), as_ready, a), item_update(&a->it), as_arm(a);
}
static void as_look(QObj* o, int slot) { frames_changed(o); }
static void as_begin(Anim* a) {
	a->t0 = now_ms(), a->loop = 0, a->gone = 0, a->mix = 0;
	set_int(&a->it.o, AS_FRAME, 0);
}
static void as_running(QObj* o, int slot) {
	Anim* a = (Anim*) o;
	if (!a->ready) return;
	a->gone = 0;
	obj_ref(o);
	if (o->v[AS_RUNNING].b) as_begin(a);
	if (obj_alive(o)) as_arm(a);
	obj_unref(o);
}
static void as_paused(QObj* o, int slot) {
	Anim* a = (Anim*) o;
	if (o->v[AS_PAUSED].b) a->gone = now_ms() - a->t0;
	else a->t0 = now_ms() - a->gone;
	if (a->ready) as_arm(a);
}
static void as_visible(Item* it) {
	Anim* a = (Anim*) it;
	if (as_moves(a) && !a->tick.on && !timer_active(&a->tmr)) a->t0 = now_ms() - a->it.o.v[AS_FRAME].i * frame_ms(a->it.o.v + AS_F, 0);
	as_arm(a);
}
static void as_paint(Item* it, Paint* p) {
	Anim* a = (Anim*) it;
	const Val *v = it->o.v, *f = v + AS_F;
	int n = MAX(f[SF_COUNT].i, 1), i = v[AS_FRAME].i;
	frame_draw(it, p, &a->s, f, i, 1);
	if (v[AS_INTERP].b && a->mix > 0 && n > 1) frame_draw(it, p, &a->s, f, (i + 1) % n, a->mix);
}
static const ItemVt as_vt = {.paint = as_paint, .visible = as_visible, .window = as_visible};
static void as_init(QObj* o) {
	Anim* a = (Anim*) o;
	a->it.vt = &as_vt;
	a->tick = (AnimTick) {.fn = as_step, .ud = a};
}
static void as_complete(QObj* o) {
	Anim* a = (Anim*) o;
	a->ready = true;
	as_source(o, 0);
	if (!o->v[AS_RUNNING].b) return;
	obj_ref(o);
	slot_notify(o, AS_FRAME); // both are told at the start, whatever they were
	if (obj_alive(o)) slot_notify(o, AS_RUNNING);
	obj_unref(o);
}
static void as_destroy(QObj* o) {
	Anim* a = (Anim*) o;
	a->ready = false;
	anim_tick_stop(&a->tick);
	timer_stop(&a->tmr);
	sheet_drop(&a->s);
}
static JSValue as_start(QObj* o, int argc, JSValueConst* argv) { return set_bool(o, AS_RUNNING, true), JS_UNDEFINED; }
static JSValue as_stop(QObj* o, int argc, JSValueConst* argv) { return set_bool(o, AS_RUNNING, false), JS_UNDEFINED; }
static JSValue as_restart(QObj* o, int argc, JSValueConst* argv) {
	set_bool(o, AS_RUNNING, false);
	if (obj_alive(o)) set_bool(o, AS_RUNNING, true);
	return JS_UNDEFINED;
}
static JSValue as_pause(QObj* o, int argc, JSValueConst* argv) { return set_bool(o, AS_PAUSED, true), JS_UNDEFINED; }
static JSValue as_resume(QObj* o, int argc, JSValueConst* argv) { return set_bool(o, AS_PAUSED, false), JS_UNDEFINED; }
static JSValue as_advance(QObj* o, int argc, JSValueConst* argv) {
	int32_t by = 1;
	if (argc && !JS_IsUndefined(argv[0]) && JS_ToInt32(js, &by, argv[0])) return JS_EXCEPTION;
	int64_t n = MAX(o->v[AS_F + SF_COUNT].i, 1), at = ((o->v[AS_FRAME].i + (int64_t) by) % n + n) % n;
	set_int(o, AS_FRAME, (int) at);
	if (obj_alive(o)) item_update((Item*) o);
	return JS_UNDEFINED;
}
static const PropDef as_props[] = {{AS_RUNNING, "running", T_BOOL, .def = 1, .changed = as_running}, {AS_INTERP, "interpolate", T_BOOL, .def = 1, .changed = as_look}, {AS_LOOPS, "loops", T_INT, .def = -1, .changed = as_look},
    {AS_PAUSED, "paused", T_BOOL, .changed = as_paused}, {AS_FRAME, "currentFrame", T_INT, .changed = as_look}, {AS_FINISH, "finishBehavior", T_INT}, FRAMES(AS_F, as_source, as_look)};
static const SigDef as_sigs[] = {{"finished", NULL}};
static const MethodDef as_methods[] = {{"start", as_start, 0}, {"stop", as_stop, 0}, {"restart", as_restart, 0}, {"pause", as_pause, 0}, {"resume", as_resume, 0}, {"advance", as_advance, 1}};
static const EnumDef as_enums[] = {{"Infinite", -1}, {"FinishAtInitialFrame", 0}, {"FinishAtFinalFrame", 1}};
static TypeDef t_animsprite = {.name = "AnimatedSprite", .module = "QtQuick", .super = &t_item, .size = sizeof(Anim), .nslots = AS_NSLOTS, PROPS(as_props), SIGS(as_sigs), METHODS(as_methods), ENUMS(as_enums),
    .init = as_init, .complete = as_complete, .destroy = as_destroy};

// ---- Sprite --------------------------------------------------------------------------------
enum { SP_NAME, SP_TO, SP_RATEVAR, SP_DURVAR, SP_F, SP_NSLOTS = SP_F + SF_N };
typedef struct Seq Seq;
typedef struct { QObj o; Sheet s; Seq* seq; bool ready; } Sprite;
static void sprite_ready(void* ud);
static void sp_source(QObj* o, int slot) {
	Sprite* s = (Sprite*) o;
	if (s->ready) sheet_load(&s->s, str_c(o->v[SP_F + SF_SOURCE].s), sprite_ready, s);
}
static void sp_look(QObj* o, int slot) { frames_changed(o); }
static void sp_complete(QObj* o) { ((Sprite*) o)->ready = true, sp_source(o, 0); }
static void sp_destroy(QObj* o);
static const PropDef sp_props[] = {{SP_NAME, "name", T_STR}, {SP_TO, "to", T_VAR}, {SP_RATEVAR, "frameRateVariation", T_REAL}, {SP_DURVAR, "frameDurationVariation", T_INT}, FRAMES(SP_F, sp_source, sp_look)};
static TypeDef t_sprite = {.name = "Sprite", .module = "QtQuick", .size = sizeof(Sprite), .nslots = SP_NSLOTS, PROPS(sp_props), .complete = sp_complete, .destroy = sp_destroy};

// ---- SpriteSequence: a walk over the sprites, weighted by their `to` -----------------------
enum { SQ_RUNNING = ITEM_NSLOTS, SQ_INTERP, SQ_GOAL, SQ_CUR, SQ_SPRITES, SQ_NSLOTS };
struct Seq { Item it; Sprite** d; int n, cap, cur, jump; AnimTick tick; double t0, ms, mix; int frame; bool ready; }; // ms: this time's length of a frame
static int sq_find(const Seq* q, const char* name) {
	for (int i = 0; i < q->n; i++)
		if (!strcmp(str_c(q->d[i]->o.v[SP_NAME].s), name)) return i;
	return -1;
}
static void sq_weights(const Seq* q, int from, double* w) { // w[i]: weight of going from `from` to sprite i
	JSValueConst to = val_js(&q->d[from]->o.v[SP_TO]);
	for (int i = 0; i < q->n; i++) {
		w[i] = 0;
		if (!JS_IsObject(to)) continue;
		JSValue x = JS_GetPropertyStr(js, to, str_c(q->d[i]->o.v[SP_NAME].s));
		double d = 0;
		if (JS_IsException(x) || (!JS_IsUndefined(x) && JS_ToFloat64(js, &d, x))) JS_FreeValue(js, JS_GetException(js)), d = 0;
		JS_FreeValue(js, x);
		w[i] = d > 0 && isfinite(d) ? d : 0;
	}
}
static int sq_next(const Seq* q) {
	int n = q->n, goal = *str_c(q->it.o.v[SQ_GOAL].s) ? sq_find(q, str_c(q->it.o.v[SQ_GOAL].s)) : -1, at = q->cur;
	if (goal == at) return at;
	double *w = xcalloc((size_t) n, sizeof *w), sum = 0;
	if (goal >= 0) { // the steps left from every sprite, found backwards from the goal
		int *left = xmalloc(sizeof(int) * (size_t) n), *todo = xmalloc(sizeof(int) * (size_t) n), head = 0, tail = 0;
		double* all = xmalloc(sizeof(double) * (size_t) n * (size_t) n);
		for (int i = 0; i < n; i++) left[i] = -1, sq_weights(q, i, all + (size_t) i * (size_t) n);
		left[goal] = 0, todo[tail++] = goal;
		while (head < tail) {
			int k = todo[head++];
			for (int i = 0; i < n; i++)
				if (left[i] < 0 && all[(size_t) i * (size_t) n + (size_t) k] > 0) left[i] = left[k] + 1, todo[tail++] = i;
		}
		for (int i = 0; i < n; i++) w[i] = left[at] > 0 && left[i] == left[at] - 1 ? all[(size_t) at * (size_t) n + (size_t) i] : 0;
		free(left), free(todo), free(all);
	}
	for (int i = 0; i < n; i++) sum += w[i];
	if (sum <= 0) { // no goal, or no way to it
		sq_weights(q, at, w);
		for (int i = 0; i < n; i++) sum += w[i];
	}
	double r = (double) random() / ((double) RAND_MAX + 1) * sum;
	int to = at;
	for (int i = 0; i < n && sum > 0; i++)
		if (w[i] > 0) {
			to = i;
			if ((r -= w[i]) < 0) break;
		}
	free(w);
	return to;
}
static void sq_enter(Seq* q, int i, double now) {
	const Val* v = q->d[i]->o.v;
	double r = (double) random() / RAND_MAX * 2 - 1, vary = v[SP_F + SF_RATE].d > 0 ? 0 : r * v[SP_DURVAR].i;
	q->cur = i, q->t0 = now, q->frame = 0, q->mix = 0;
	q->ms = frame_ms(v + SP_F, vary);
	if (v[SP_F + SF_RATE].d > 0 && v[SP_RATEVAR].d) q->ms = 1000 / MAX(v[SP_F + SF_RATE].d + r * v[SP_RATEVAR].d, 0.1);
	set_val(&q->it.o, SQ_CUR, v_str(str_ref(v[SP_NAME].s)));
}
static void sq_arm(Seq* q) {
	bool on = q->ready && q->n && q->it.o.v[SQ_RUNNING].b && item_visible(&q->it);
	for (int i = 0; on && i < q->n; i++) on = q->d[i]->s.t; // all pictures first, as in one large sheet
	if (on == q->tick.on) return;
	if (!on) {
		anim_tick_stop(&q->tick);
		return;
	}
	anim_tick_start(&q->tick);
	if (q->cur < 0 || q->cur >= q->n) sq_enter(q, 0, now_ms());
	else q->t0 = now_ms() - q->frame * q->ms;
}
static void sq_step(void* ud, double now) {
	Seq* q = ud;
	QObj* o = &q->it.o;
	obj_ref(o);
	if (q->jump >= 0 && q->jump < q->n) sq_enter(q, q->jump, now);
	q->jump = -1;
	if (obj_alive(o) && q->cur >= 0 && q->cur < q->n) {
		int n = MAX(q->d[q->cur]->o.v[SP_F + SF_COUNT].i, 1), was = q->frame;
		double at = q->ms > 0 ? (now - q->t0) / q->ms : q->frame + 1, mix = q->mix;
		if (at >= n) {
			sq_enter(q, sq_next(q), now);
			item_update(&q->it);
		} else {
			q->frame = MAX((int) at, 0), q->mix = o->v[SQ_INTERP].b && q->ms > 0 ? at - q->frame : 0;
			if (q->frame != was || q->mix != mix) item_update(&q->it);
		}
	}
	obj_unref(o);
}
static void sq_paint(Item* it, Paint* p) {
	Seq* q = (Seq*) it;
	if (q->cur < 0 || q->cur >= q->n) return;
	const Sprite* s = q->d[q->cur];
	const Val* f = s->o.v + SP_F;
	int n = MAX(f[SF_COUNT].i, 1);
	frame_draw(it, p, &s->s, f, q->frame, 1);
	if (q->mix > 0 && n > 1) frame_draw(it, p, &s->s, f, (q->frame + 1) % n, q->mix);
}
static void sq_visible(Item* it) { sq_arm((Seq*) it); }
static void sq_changed(QObj* o, int slot) { sq_arm((Seq*) o), item_update((Item*) o); }
static void sq_append(QObj* o, int slot, QObj* k) {
	Seq* q = (Seq*) o;
	if (!obj_isa(k, &t_sprite) || ((Sprite*) k)->seq) return;
	if (q->n == q->cap) q->cap = q->cap ? q->cap * 2 : 4, q->d = xrealloc(q->d, sizeof *q->d * (size_t) q->cap);
	q->d[q->n++] = (Sprite*) k;
	((Sprite*) k)->seq = q;
	if (!k->parent) obj_set_parent(k, o);
	sq_arm(q);
}
static void sp_destroy(QObj* o) {
	Sprite* s = (Sprite*) o;
	Seq* q = s->seq;
	for (int i = 0; q && i < q->n; i++)
		if (q->d[i] == s) {
			memmove(q->d + i, q->d + i + 1, sizeof *q->d * (size_t) (q->n - i - 1));
			q->n--, q->jump = -1;
			if (q->cur > i) q->cur--;
			else if (q->cur == i) q->cur = -1;
			break;
		}
	s->seq = NULL, s->ready = false;
	sheet_drop(&s->s);
	if (q) sq_arm(q);
}
static void sprite_ready(void* ud) {
	Seq* q = ((Sprite*) ud)->seq;
	if (q) sq_arm(q), item_update(&q->it);
}
static const ItemVt sq_vt = {.paint = sq_paint, .visible = sq_visible, .window = sq_visible};
static void sq_init(QObj* o) {
	Seq* q = (Seq*) o;
	q->it.vt = &sq_vt;
	q->cur = q->jump = -1;
	q->tick = (AnimTick) {.fn = sq_step, .ud = q};
}
static void sq_complete(QObj* o) { ((Seq*) o)->ready = true, sq_arm((Seq*) o); }
static void sq_destroy(QObj* o) {
	Seq* q = (Seq*) o;
	q->ready = false;
	anim_tick_stop(&q->tick);
	for (int i = 0; i < q->n; i++) q->d[i]->seq = NULL;
	free(q->d);
	q->d = NULL, q->n = q->cap = 0, q->cur = -1;
}
static JSValue sq_jump(QObj* o, int argc, JSValueConst* argv) {
	if (!argc) return JS_UNDEFINED;
	char* s = js_cstr(argv[0]);
	((Seq*) o)->jump = s ? sq_find((Seq*) o, s) : -1;
	free(s);
	return JS_UNDEFINED;
}
static const PropDef sq_props[] = {{SQ_RUNNING, "running", T_BOOL, .def = 1, .changed = sq_changed}, {SQ_INTERP, "interpolate", T_BOOL, .def = 1, .changed = sq_changed}, {SQ_GOAL, "goalSprite", T_STR},
    {SQ_CUR, "currentSprite", T_STR, PF_RO}, {SQ_SPRITES, "sprites", T_LIST, .append = sq_append}};
static const MethodDef sq_methods[] = {{"jumpTo", sq_jump, 1}};
static TypeDef t_spriteseq = {.name = "SpriteSequence", .module = "QtQuick", .super = &t_item, .size = sizeof(Seq), .nslots = SQ_NSLOTS, PROPS(sq_props), METHODS(sq_methods), .default_prop = "sprites",
    .init = sq_init, .complete = sq_complete, .destroy = sq_destroy};

static void frames_changed(QObj* o) { // anything about the frames
	if (!obj_isa(o, &t_animsprite)) {
		Seq* q = obj_isa(o, &t_sprite) ? ((Sprite*) o)->seq : NULL;
		if (q) item_update(&q->it);
		return;
	}
	Anim* a = (Anim*) o;
	item_set_implicit(&a->it, MAX(o->v[AS_F + SF_W].i, 0), MAX(o->v[AS_F + SF_H].i, 0));
	if (!obj_alive(o)) return;
	item_update(&a->it);
	if (a->ready) as_arm(a);
}
void reg_sprite(void) {
	type_register(&t_animsprite);
	type_register(&t_sprite);
	type_register(&t_spriteseq);
}
